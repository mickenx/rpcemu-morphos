/* Lets the Unix style networking code use bsdsocket.library */

#ifndef NET_MORPHOS_H
#define NET_MORPHOS_H

#include <stdint.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/filio.h>
#include <netinet/in.h>

/* The startup code of the C library opens bsdsocket.library as SocketBase, for
   the main task. The emulation thread needs one of its own. */
#define SocketBase	NetSocketBase
#include <proto/socket.h>
extern struct Library *NetSocketBase;	/* In case it was already included */

#ifndef INADDR_LOOPBACK
#define INADDR_LOOPBACK	0x7f000001
#endif

typedef LONG socklen_t;

#define ioctlsocket(s, request, arg)	IoctlSocket((s), (request), (char *) (arg))
#define closesocket(s)			CloseSocket(s)
#undef select
#define select(n, r, w, e, timeout)	WaitSelect((n), (r), (w), (e), (timeout), NULL)

/* In network-morphos.c */
#undef inet_ntoa
#undef inet_aton
#define inet_ntoa	net_inet_ntoa
#define inet_aton	net_inet_aton
extern char *net_inet_ntoa(struct in_addr addr);
extern int net_inet_aton(const char *cp, struct in_addr *ia);

#endif /* NET_MORPHOS_H */
