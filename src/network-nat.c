#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <unistd.h>
#include <sys/stat.h>
#include <sys/time.h>

#include "rpcemu.h"
#include "mem.h"
#include "network.h"
#include "network-nat.h"
#include "podules.h"
#include "jit-ppc.h"

#include "slirp/libslirp.h"

#define HEADERLEN	14

#define MAX_PACKET	2048
#define NUM_PACKETS	16	///< Received packets that can wait for the emulated machine

// Offsets of the fields in a RISC OS mbuf that are used here. The structs in
// network.h can't be used, as the emulated machine is little endian.
#define MBUF_NEXT	0
#define MBUF_OFF	8
#define MBUF_LEN	12
#define MBUF_INIOFF	16
#define MBUF_INILEN	20

// Offsets of the fields in the header of a received packet
#define RXHDR_SRC_ADDR		8
#define RXHDR_DST_ADDR		16
#define RXHDR_FRAME_TYPE	24
#define RXHDR_SIZE		36

static struct {
	Slirp		*slirp;

	uint32_t	irq_status;	///< Address of a word in RAM, used as the IRQ status register

	uint8_t		tx_buffer[MAX_PACKET];

	// Queue of received packets
	uint8_t		rx_buffer[NUM_PACKETS][MAX_PACKET];
	uint32_t	rx_len[NUM_PACKETS];
	unsigned	rx_first;	///< The oldest packet
	unsigned	rx_count;	///< Number of packets

	uint32_t	rx_time[NUM_PACKETS];	///< When the packets were received, in ms

	FILE		*capture;	///< Handle for debug capture file, or NULL if not in use
} nat;

#define STATS_MS	5000	///< How often to print the statistics

// Statistics, to find out what makes the network slow. All times are in ms
static struct {
	uint32_t	start;
	uint32_t	last_poll;
	uint32_t	rx_bytes, tx_bytes;
	unsigned	rx_packets, tx_packets;
	uint32_t	max_host;	///< Longest time spent in the network of the host
	uint32_t	max_gap;	///< Longest time without looking for data from the host
	uint32_t	max_wait;	///< Longest time a packet waited for the emulated machine
} stats;

extern uint32_t os_get_time_ms(void);

static void
stats_max(uint32_t *max, uint32_t value)
{
	if (value > *max) {
		*max = value;
	}
}

/**
 * Print the statistics now and then, with the option jitstats and only if there
 * has been any traffic.
 *
 * @param now Current time in ms
 */
static void
stats_print(uint32_t now)
{
	if (now - stats.start < STATS_MS) {
		return;
	}
	if (jit_stats && stats.rx_packets + stats.tx_packets > 0) {
		printf("Network: in %u bytes/%u packets, out %u/%u, longest: host %u ms, gap %u ms, wait %u ms\n",
		       (unsigned) stats.rx_bytes, stats.rx_packets,
		       (unsigned) stats.tx_bytes, stats.tx_packets,
		       (unsigned) stats.max_host, (unsigned) stats.max_gap,
		       (unsigned) stats.max_wait);
	}
	memset(&stats, 0, sizeof(stats));
	stats.start = now;
	stats.last_poll = now;
}

static void
write16(FILE *f, uint16_t x)
{
	(void) fwrite(&x, sizeof(uint16_t), 1, f);
}

static void
write32(FILE *f, uint32_t x)
{
	(void) fwrite(&x, sizeof(uint32_t), 1, f);
}

/**
 */
static void
write_global_header(FILE *f)
{
	// The magic number is adaptive-endian.
	// It's written in the host's native order, and the reader is
	// expected to interpret all data fields accordingly.
	write32(f, 0xa1b2c3d4); // magic number

	write16(f, 2); // version_major
	write16(f, 4); // version_minor
	write32(f, 0); // thiszone
	write32(f, 0); // sigfigs
	write32(f, 65535); // snaplen
	write32(f, 1); // data link type - 1 for Ethernet
	(void) fflush(f);
}

/**
 * Write a packet to the capture file.
 *
 * @param f
 * @param data
 * @param data_len
 */
static void
write_packet(FILE *f, const void *data, size_t data_len)
{
	struct timeval tv;

	// Check that the File was opened successfully
	if (f == NULL) {
		return;
	}

	if (gettimeofday(&tv, NULL) != 0) {
		return;
	}

	write32(f, (uint32_t) tv.tv_sec); // timestamp seconds
	write32(f, (uint32_t) tv.tv_usec); // timestamp microseconds
	write32(f, (uint32_t) data_len); // number of octets of packet saved in file
	write32(f, (uint32_t) data_len); // actual length of packet
	(void) fwrite(data, 1, data_len, f); // packet data
	(void) fflush(f);
}

/**
 * Tell the emulated machine that there are packets waiting.
 */
static void
network_nat_raise_irq(void)
{
	mem_write8(nat.irq_status, 1);
	network_poduleinfo->irq = 1;
	rethinkpoduleints();
}

/**
 */
void
slirp_output(void *opaque, const uint8_t *pkt, int pkt_len)
{
	unsigned i;

	NOT_USED(opaque);

	// Write to capture file for debug
	write_packet(nat.capture, pkt, pkt_len);

	if (nat.irq_status == 0 || network_poduleinfo == NULL) {
		// Not set-up to generate IRQ
		return;
	}

	if (nat.rx_count >= NUM_PACKETS || pkt_len <= HEADERLEN || pkt_len > MAX_PACKET) {
		// As on a real network, it will be sent again if it matters
		return;
	}

	i = (nat.rx_first + nat.rx_count) % NUM_PACKETS;
	memcpy(nat.rx_buffer[i], pkt, pkt_len);
	nat.rx_len[i] = pkt_len;
	nat.rx_time[i] = os_get_time_ms();
	nat.rx_count++;
	stats.rx_packets++;
	stats.rx_bytes += pkt_len;

	network_nat_raise_irq();
}

/**
 */
int
slirp_can_output(void *opaque)
{
	NOT_USED(opaque);

	return (nat.rx_count < NUM_PACKETS);
}

/**
 */
static void
network_nat_init_mac_address(void)
{
	if (config.macaddress != NULL) {
		// Parse supplied MAC address
		if (network_macaddress_parse(config.macaddress, network_hwaddr)) {
			return;
		}
		rpclog("Unable to parse '%s' as a MAC address\n", config.macaddress);
	}

	// Generate MAC address
	network_hwaddr[0] = 0x06;
	network_hwaddr[1] = 0x02;
	network_hwaddr[2] = 0x03;
	network_hwaddr[3] = 0x04;
	network_hwaddr[4] = 0x05;
	network_hwaddr[5] = 0x06;
}

/**
 */
static void
network_nat_open(void)
{
	struct in_addr host;
	struct in_addr mask;
	struct in_addr net_addr;
	struct in_addr dns;
	struct in_addr dhcp;
	const int restricted = 0;
	const char *vhostname = NULL;
	const char *bootfile = NULL;

	host.s_addr = htonl(0x0a0a0a02); // 10.10.10.2
	mask.s_addr = htonl(0xffffff00); // 255.255.255.0
	net_addr.s_addr = htonl(0x0a0a0a00); // 10.10.10.0
	dns.s_addr = htonl(0x0a0a0a03); // 10.10.10.3
	dhcp.s_addr = htonl(0x0a0a0a0a); // 10.10.10.10

	// Initialise, but only once
	if (nat.slirp == NULL) {
		nat.slirp = slirp_init(restricted,
		    net_addr, mask, host, vhostname, "", bootfile, dhcp, dns, NULL);

		// TODO log NAT details
	}
}

int
network_nat_init(void)
{
	// MAC address
	network_nat_init_mac_address();

	network_nat_open();

	// Open capture file if requested
	if (config.network_capture != NULL) {
		if ((nat.capture = fopen(config.network_capture, "wb")) != NULL) {
			// Write header
			write_global_header(nat.capture);

			rpclog("Networking: capturing to \"%s\"\n", config.network_capture);
		}
	}

	return 1;
}

void
network_nat_reset(void)
{
	nat.irq_status = 0;
	nat.rx_first = 0;
	nat.rx_count = 0;
}

/**
 * Move data between the host network and the emulated one. Never waits.
 *
 * Called regularly by the emulation thread
 */
void
network_nat_poll(void)
{
	fd_set rfds, wfds, efds;
	int fd_max = -1, ret = 0;
	uint32_t started, now;

	if (nat.slirp == NULL) {
		return;
	}

	started = os_get_time_ms();
	if (stats.last_poll == 0) {
		// The first time
		stats.start = started;
		stats.last_poll = started;
	}
	stats_max(&stats.max_gap, started - stats.last_poll);

	FD_ZERO(&rfds);
	FD_ZERO(&wfds);
	FD_ZERO(&efds);

	slirp_select_fill(nat.slirp, &fd_max, &rfds, &wfds, &efds);
	if (fd_max != -1) {
		struct timeval tv;

		tv.tv_sec = 0;
		tv.tv_usec = 0;
		ret = select(fd_max + 1, &rfds, &wfds, &efds, &tv);
	}

	// Has to be called also when no socket is ready, for the timeouts and
	// for packets there was no room for before
	slirp_select_poll(nat.slirp, &rfds, &wfds, &efds, ret <= 0);

	now = os_get_time_ms();
	stats_max(&stats.max_host, now - started);
	stats.last_poll = now;
	stats_print(now);

	if (nat.rx_count > 0 && nat.irq_status != 0 && network_poduleinfo != NULL &&
	    !network_poduleinfo->irq)
	{
		// The driver left some packets, perhaps it was out of mbufs
		network_nat_raise_irq();
	}
}

/**
 * Transmit data to the network
 *
 * @param errbuf    Address of buffer to return error string
 * @param mbufs     Address of mbuf chain containing data to send
 * @param dest      Address of destination MAC address
 * @param src       Address of source MAC address, or 0 to use default
 * @param frametype EtherType of frame
 *
 * @return errbuf on error, else zero
 */
uint32_t
network_nat_tx(uint32_t errbuf, uint32_t mbufs, uint32_t dest, uint32_t src, uint32_t frametype)
{
	uint8_t *buf = nat.tx_buffer;
	uint32_t packet_length, started;

	if (nat.slirp == NULL) {
		return 0;
	}

	memcpytohost(buf, dest, 6);
	buf += 6;

	if (src != 0) {
		memcpytohost(buf, src, 6);
	} else {
		memcpy(buf, network_hwaddr, 6);
	}
	buf += 6;

	*buf++ = (uint8_t) (frametype >> 8);
	*buf++ = (uint8_t) frametype;

	packet_length = HEADERLEN;
	while (mbufs != 0) {
		const uint32_t len = mem_read32(mbufs + MBUF_LEN);

		if (len > sizeof(nat.tx_buffer) - packet_length) {
			strcpyfromhost(errbuf, "RPCEmu: Packet too large to send");
			return errbuf;
		}
		packet_length += len;
		memcpytohost(buf, mbufs + mem_read32(mbufs + MBUF_OFF), len);
		buf += len;
		mbufs = mem_read32(mbufs + MBUF_NEXT);
	}

	// Write to capture file for debug
	write_packet(nat.capture, nat.tx_buffer, packet_length);

	started = os_get_time_ms();
	slirp_input(nat.slirp, nat.tx_buffer, packet_length);
	stats_max(&stats.max_host, os_get_time_ms() - started);
	stats.tx_packets++;
	stats.tx_bytes += packet_length;

	return 0;
}

/**
 * Receive data from the network
 *
 * @param errbuf
 * @param mbuf
 * @param rxhdr
 * @param data_avail
 *
 * @return
 */
uint32_t
network_nat_rx(uint32_t errbuf, uint32_t mbuf, uint32_t rxhdr, uint32_t *data_avail)
{
	const uint8_t *packet;
	uint32_t offset, length;
	unsigned i;

	*data_avail = 0;

	if (nat.rx_count == 0 || mbuf == 0) {
		return 0;
	}

	// Take the oldest packet from the queue
	packet = nat.rx_buffer[nat.rx_first];
	length = nat.rx_len[nat.rx_first] - HEADERLEN;
	stats_max(&stats.max_wait, os_get_time_ms() - nat.rx_time[nat.rx_first]);
	nat.rx_first = (nat.rx_first + 1) % NUM_PACKETS;
	nat.rx_count--;

	if (length > mem_read32(mbuf + MBUF_INILEN)) {
		strcpyfromhost(errbuf, "RPCEmu: Mbuf too small for received packet");
		return errbuf;
	}

	// Fill in received header structure
	for (i = 0; i < RXHDR_SIZE; i += 4) {
		mem_write32(rxhdr + i, 0);
	}
	memcpyfromhost(rxhdr + RXHDR_DST_ADDR, packet + 0, 6);
	memcpyfromhost(rxhdr + RXHDR_SRC_ADDR, packet + 6, 6);
	mem_write32(rxhdr + RXHDR_FRAME_TYPE, (packet[12] << 8) | packet[13]);

	// Copy payload in to the mbuf
	offset = mem_read32(mbuf + MBUF_INIOFF);
	memcpyfromhost(mbuf + offset, packet + HEADERLEN, length);
	mem_write32(mbuf + MBUF_OFF, offset);
	mem_write32(mbuf + MBUF_LEN, length);

	*data_avail = 1;

	return 0;
}

/**
 * @param address
 */
void
network_nat_setirqstatus(uint32_t address)
{
	nat.irq_status = address;
}

/**
 * The network driver has dealt with the interrupt.
 *
 * The driver leaves the status word set. RISC OS looks at that to find out which
 * driver an interrupt is for, so it would think that the interrupts of all other
 * podules (the scroll wheel) are for the network as well, and never get further.
 */
void
network_nat_clear_irqstatus(void)
{
	if (nat.irq_status != 0) {
		mem_write8(nat.irq_status, 0);
	}
}
