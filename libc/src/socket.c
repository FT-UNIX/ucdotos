// SPDX-License-Identifier: GPL-2.0-or-later
/* Socket calls: thin wrappers over Linux's numbers (abi/abi.h, kernel/sock.c). */
#include <sys/socket.h>
#include <errno.h>
int socket(int d, int t, int p) { return __sysret(__syscall3(SYS_socket, d, t, p)); }
int bind(int fd, const struct sockaddr *a, socklen_t l) { return __sysret(__syscall3(SYS_bind, fd, a, l)); }
int listen(int fd, int n) { return __sysret(__syscall2(SYS_listen, fd, n)); }
int accept(int fd, struct sockaddr *a, socklen_t *l) {
  if (l) *l = 0; /* AF_UNIX stream peers have no address here */
  (void)a;
  return __sysret(__syscall1(SYS_accept, fd));
}
int connect(int fd, const struct sockaddr *a, socklen_t l) { return __sysret(__syscall3(SYS_connect, fd, a, l)); }
ssize_t sendto(int fd, const void *b, size_t n, int fl, const struct sockaddr *a, socklen_t al) { return __sysret(__syscall6(SYS_sendto, fd, (long)b, (long)n, fl, (long)a, (long)al)); }
ssize_t recvfrom(int fd, void *b, size_t n, int fl, struct sockaddr *a, socklen_t *al) {
  if (al) *al = 0;
  return __sysret(__syscall6(SYS_recvfrom, fd, (long)b, (long)n, fl, (long)a, (long)al));
}
ssize_t send(int fd, const void *b, size_t n, int fl) { return sendto(fd, b, n, fl, 0, 0); }
ssize_t recv(int fd, void *b, size_t n, int fl) { return recvfrom(fd, b, n, fl, 0, 0); }
ssize_t sendmsg(int fd, const struct msghdr *m, int fl) { return __sysret(__syscall3(SYS_sendmsg, fd, m, fl)); }
ssize_t recvmsg(int fd, struct msghdr *m, int fl) { return __sysret(__syscall3(SYS_recvmsg, fd, m, fl)); }
