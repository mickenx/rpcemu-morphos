CFLAGS=-noixemul  -g -O3 -D_RPCEMU_BIG_ENDIAN 
LDFLAGS=-noixemul -lpthread   -debug -lauto
CC=ppc-morphos-gcc-9
OBJS=mem.o arm.o cdrom-iso.o cmos.o arm_common.o podulerom.o cp15.o \
iomd.o podules.o fpa.o rpc-linux.o ide.o keyboard.o keyboard_x.o \
hostfs.o hostfs-unix.o superio.o fdc.o i8042.o vidc20.o romload.o \
muimain.o codegen_null.o jit-ppc.o icside.o sound.o sound-ahi.o \
network.o network-nat.o network-morphos.o monitor-file.o \
disc.o disc-blank.o disc_adf.o disc_hfe.o disc_mfm_common.o $(SLIRP_OBJS)
SLIRP_OBJS=slirp/bootp.o slirp/cksum.o slirp/cutils.o slirp/if.o slirp/ip_icmp.o \
slirp/ip_input.o slirp/ip_output.o slirp/mbuf.o slirp/misc.o slirp/sbuf.o \
slirp/slirp.o slirp/socket.o slirp/tcp_input.o slirp/tcp_output.o \
slirp/tcp_subr.o slirp/tcp_timer.o slirp/udp.o

all: $(OBJS) ../build/RPCEmu.info
	$(CC) -o ../build/RPCEmu $(OBJS) $(LDFLAGS)

# Remove everything that make has created, and nothing else
clean:
	rm -f $(OBJS) ../build/RPCEmu ../build/RPCEmu.info

.PHONY: all clean

# The icon, only the tooltype QUIET is switched on
../build/RPCEmu.info: RPCEmu.info
	cp RPCEmu.info ../build/RPCEmu.info

# Rebuild everything when a header changes
$(OBJS): $(wildcard *.h)
$(SLIRP_OBJS): $(wildcard slirp/*.h)
# The RISC OS network driver is built into the program
network.o: netroms/EtherRPCEm,ffa
# And the one for the scroll wheel
podulerom.o: riscos-progs/ScrollWheel/scrollwheel,ffa

network-nat.o: override CFLAGS += -DCONFIG_SLIRP
$(SLIRP_OBJS): override CFLAGS += -DCONFIG_SLIRP -DHOST_WORDS_BIGENDIAN -fno-strict-aliasing \
	-Wno-pointer-sign
