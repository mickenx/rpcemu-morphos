/* MorphOS specific parts of the networking

   bsdsocket.library has to be opened by the task that uses it. That is the
   emulation thread, which everything in here is called by. */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <exec/ports.h>
#include <rexx/errors.h>
#include <rexx/storage.h>
#include <net/socketbasetags.h>
#include <proto/exec.h>
#define __NOLIBBASE__
#include <proto/rexxsyslib.h>
#undef __NOLIBBASE__

#include "net-morphos.h"
#include "network-morphos.h"

#define DNS_REFRESH_MS	30000	/**< How long to use a DNS server before asking again */
#define DNS_RETRY_MS	2000	/**< How long to wait after failing to find one */

struct Library *SocketBase = NULL; /* Is really NetSocketBase, see net-morphos.h */

extern uint32_t os_get_time_ms(void);
extern int os_socket(int domain, int type, int protocol);
extern int get_dns_addr(struct in_addr *pdns_addr);

/**
 * Open the network of the host. Without it the emulated machine still has its
 * network card, but can't reach anything.
 *
 * thread: emulation
 */
void
network_morphos_open(void)
{
	struct TagItem setup_tags[] = {
		{ SBTM_SETVAL(SBTC_ERRNOLONGPTR), (ULONG) &errno }, /* Of this thread */
		{ SBTM_SETVAL(SBTC_BREAKMASK), 0 },
		{ TAG_DONE, 0 }
	};
	struct TagItem size_tags[] = {
		{ SBTM_SETVAL(SBTC_DTABLESIZE), FD_SETSIZE },
		{ TAG_DONE, 0 }
	};

	SocketBase = OpenLibrary((CONST_STRPTR) "bsdsocket.library", 4);
	if (SocketBase == NULL) {
		printf("Network: couldn't open bsdsocket.library, there will be no network\n");
		return;
	}
	if (SocketBaseTagList(setup_tags) != 0) {
		printf("Network: couldn't set up bsdsocket.library, there will be no network\n");
		CloseLibrary(SocketBase);
		SocketBase = NULL;
		return;
	}
	/* The default is only 64. It doesn't matter much if this fails */
	SocketBaseTagList(size_tags);
}

/**
 * Close the network of the host, and with it any open connections.
 *
 * thread: emulation
 */
void
network_morphos_close(void)
{
	if (SocketBase != NULL) {
		CloseLibrary(SocketBase);
		SocketBase = NULL;
	}
}

/**
 * All sockets are created here, except those returned by accept().
 */
int
os_socket(int domain, int type, int protocol)
{
	int s;

	if (SocketBase == NULL) {
		errno = ENETUNREACH;
		return -1;
	}
	s = socket(domain, type, protocol);
	if (s >= FD_SETSIZE) {
		/* Would write outside of the fd_sets */
		CloseSocket(s);
		errno = EMFILE;
		return -1;
	}
	return s;
}

/**
 * @return Milliseconds since some point in time. Doesn't jump if the clock is changed.
 */
uint32_t
os_get_time_ms(void)
{
	static struct timeval last;
	static int64_t us = 0;
	static int started = 0;
	struct timeval now;

	gettimeofday(&now, NULL);
	if (started) {
		int64_t diff = ((int64_t) now.tv_sec - (int64_t) last.tv_sec) * 1000000
		             + ((int64_t) now.tv_usec - (int64_t) last.tv_usec);

		if (diff > 0) {
			us += (diff > 60000000) ? 60000000 : diff;
		}
	}
	started = 1;
	last = now;
	return (uint32_t) (us / 1000);
}

char *
net_inet_ntoa(struct in_addr addr)
{
	static char buf[16];
	const uint32_t a = ntohl(addr.s_addr);

	snprintf(buf, sizeof(buf), "%u.%u.%u.%u", (unsigned) (a >> 24),
	         (unsigned) (a >> 16) & 0xff, (unsigned) (a >> 8) & 0xff, (unsigned) a & 0xff);
	return buf;
}

/**
 * Parse an IPv4 address. It must be complete, but may be followed by other text.
 *
 * @return 1 if valid, 0 if not
 */
int
net_inet_aton(const char *cp, struct in_addr *ia)
{
	uint32_t addr = 0;
	int i;

	for (i = 0; i < 4; i++) {
		unsigned val = 0;
		int digits = 0;

		if (i > 0 && *cp++ != '.') {
			return 0;
		}
		while (*cp >= '0' && *cp <= '9' && digits < 3) {
			val = val * 10 + (unsigned) (*cp++ - '0');
			digits++;
		}
		if (digits == 0 || val > 255) {
			return 0;
		}
		addr = (addr << 8) | val;
	}
	if ((*cp >= '0' && *cp <= '9') || *cp == '.' || *cp == ':') {
		return 0;
	}
	ia->s_addr = htonl(addr);
	return 1;
}

/**
 * Ask the MorphOS network stack for something, using its ARexx port.
 *
 * @param command Command to send
 * @param result  Buffer for the answer
 * @param size    Size of the buffer
 * @return 1 if there was an answer, 0 if not
 */
static int
netstack_query(const char *command, char *result, size_t size)
{
	static const char port_name[] = "NETSTACK";
	struct Library *RexxSysBase;
	struct MsgPort *reply_port;
	int ok = 0;

	RexxSysBase = OpenLibrary((CONST_STRPTR) "rexxsyslib.library", 36);
	if (RexxSysBase == NULL) {
		return 0;
	}
	reply_port = CreateMsgPort();
	if (reply_port != NULL) {
		struct RexxMsg *msg = CreateRexxMsg(reply_port, NULL, (CONST_STRPTR) port_name);

		if (msg != NULL) {
			UBYTE *arg = CreateArgstring((CONST_STRPTR) command, strlen(command));

			if (arg != NULL) {
				struct MsgPort *port;

				msg->rm_Action = RXCOMM | RXFF_RESULT;
				msg->rm_Args[0] = (APTR) arg;

				Forbid();
				port = FindPort((CONST_STRPTR) port_name);
				if (port != NULL) {
					PutMsg(port, (struct Message *) msg);
				}
				Permit();

				if (port != NULL) {
					WaitPort(reply_port);
					GetMsg(reply_port);

					if (msg->rm_Result1 == RC_OK && msg->rm_Result2 != 0) {
						snprintf(result, size, "%s", (const char *) msg->rm_Result2);
						DeleteArgstring((STRPTR) msg->rm_Result2);
						ok = 1;
					}
				}
				DeleteArgstring((STRPTR) arg);
			}
			DeleteRexxMsg(msg);
		}
		DeleteMsgPort(reply_port);
	}
	CloseLibrary(RexxSysBase);
	return ok;
}

/**
 * Find the first usable IPv4 address in an answer like "[192.168.1.1|10.0.0.1]"
 */
static int
parse_nameservers(const char *list, struct in_addr *addr)
{
	while (*list != '\0') {
		list += strspn(list, "[]| \t\r\n");
		if (net_inet_aton(list, addr) && addr->s_addr != 0) {
			return 1;
		}
		list += strcspn(list, "[]| \t\r\n");
	}
	return 0;
}

static int
find_nameserver(struct in_addr *addr)
{
	char buf[512];
	int found = 0;
	FILE *f;

	if (netstack_query("QUERY NAMESERVERS", buf, sizeof(buf)) &&
	    parse_nameservers(buf, addr))
	{
		return 1;
	}

	/* Only has them if the network is configured manually */
	f = fopen("ENV:sys/net/resolv.conf", "r");
	if (f != NULL) {
		while (!found && fgets(buf, sizeof(buf), f) != NULL) {
			if (strncmp(buf, "nameserver", 10) == 0) {
				found = parse_nameservers(buf + 10, addr);
			}
		}
		fclose(f);
	}
	return found;
}

/**
 * Get the address of the DNS server used by the host
 *
 * @return 0 if successful, -1 if not
 */
int
get_dns_addr(struct in_addr *pdns_addr)
{
	static struct in_addr dns_addr;
	static int found = 0, asked = 0;
	static uint32_t asked_time;
	const uint32_t now = os_get_time_ms();

	if (!asked || now - asked_time >= (uint32_t) (found ? DNS_REFRESH_MS : DNS_RETRY_MS)) {
		struct in_addr addr;

		if (find_nameserver(&addr)) {
			if (!found || addr.s_addr != dns_addr.s_addr) {
				printf("Network: using DNS server %s\n", net_inet_ntoa(addr));
			}
			dns_addr = addr;
			found = 1;
		} else if (!asked) {
			printf("Network: couldn't find the address of a DNS server\n");
		}
		asked = 1;
		asked_time = now;
	}
	if (!found) {
		return -1;
	}
	*pdns_addr = dns_addr;
	return 0;
}
