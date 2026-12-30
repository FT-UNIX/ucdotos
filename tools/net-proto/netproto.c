// SPDX-License-Identifier: GPL-2.0-or-later
// Network study test program (docs/NETWORK-ACCESS.md). It talks to the host through
// private call numbers that only the prototype extension boot/net-proto/net-ext.mjs
// answers. The numbers and the interface are prototypes, not a decided ABI.
//
//   netproto fetch URL [-r FIRST-LAST] [-o FILE] [-v]   URL fetch through the browser's fetch()
//   netproto http HOST PORT PATH [-r A-B] [-v]                  HTTP/1.1 written by hand over a relayed TCP stream
//   netproto tls HOST [PORT]                             a TLS 1.3 ClientHello over a relayed TCP stream;
//                                                        prints what the server's first record says
//
// Every call that has to wait returns -ERESTARTSYS; the libc wrapper parks the program
// with host.block() and calls again, exactly as for the kernel's own blocking calls.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/syscall.h>

// The extension runs only modules that export this name through its own loader.
__attribute__((export_name("ucos_net"))) void ucos_net(void) {}

#define NET_FETCH 600   /* (req, reqlen) -> handle. req = "METHOD URL\nName: value\n..." */
#define NET_STATUS 601  /* (h, buf, cap) -> HTTP status; buf gets "final-url\nname: value\n..." */
#define NET_READ 602    /* (h, buf, len) -> bytes, 0 at the end */
#define NET_CLOSE 603   /* (h) */
#define TCP_CONNECT 610 /* (host, hostlen, port) -> handle; the connection opens in the background */
#define TCP_WAIT 611    /* (h) -> 0 when connected, -errno if it failed */
#define TCP_SEND 612    /* (h, buf, len) -> bytes accepted */
#define TCP_RECV 613    /* (h, buf, len) -> bytes, 0 at the end */
#define TCP_CLOSE 614   /* (h) */

static double now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}
static char buf[1 << 18];

static int do_fetch(int argc, char **argv) {
  const char *url = argv[2], *range = 0, *out = 0;
  int verbose = 0;
  for (int i = 3; i < argc; i++) {
    if (!strcmp(argv[i], "-r") && i + 1 < argc) range = argv[++i];
    else if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
    else if (!strcmp(argv[i], "-v")) verbose = 1;
  }
  static char req[4096];
  int n = snprintf(req, sizeof req, "GET %s\n", url);
  if (range) n += snprintf(req + n, sizeof req - n, "Range: bytes=%s\n", range);
  double t0 = now_ms();
  long h = __syscall2(NET_FETCH, req, n);
  if (h < 0) { printf("fetch: start failed: %ld\n", h); return 1; }
  long st = __syscall3(NET_STATUS, h, buf, sizeof buf - 1);
  double t1 = now_ms();
  if (st < 0) { printf("fetch: %s: failed, error %ld (the browser does not say why: CORS, DNS, TLS and network errors look the same)\n", url, -st); return 1; }
  buf[sizeof buf - 1] = 0;
  printf("fetch: HTTP %ld after %.1f ms\n", st, t1 - t0);
  if (verbose) printf("%s", buf);
  int fd = out ? open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
  long total = 0, r;
  unsigned sum = 0;
  while ((r = __syscall3(NET_READ, h, buf, sizeof buf)) > 0) {
    for (long i = 0; i < r; i++) sum = sum * 31 + (unsigned char)buf[i];
    if (fd >= 0) write(fd, buf, r);
    total += r;
  }
  double t2 = now_ms();
  __syscall1(NET_CLOSE, h);
  if (fd >= 0) close(fd);
  if (r < 0) { printf("fetch: read error %ld after %ld bytes\n", r, total); return 1; }
  double ms = t2 - t0;
  printf("fetch: %ld bytes in %.1f ms (first byte of headers %.1f ms), %.2f MB/s, hash %08x\n", total, ms, t1 - t0, total / 1e3 / (t2 - t1 > 0 ? t2 - t1 : 1), sum);
  return 0;
}

static long tcp_open(const char *host, int port) {
  long h = __syscall3(TCP_CONNECT, host, strlen(host), port);
  if (h < 0) return h;
  long r = __syscall1(TCP_WAIT, h);
  return r < 0 ? r : h;
}
static int send_all(long h, const void *p, long n) {
  const char *c = p;
  while (n > 0) { long w = __syscall3(TCP_SEND, h, c, n); if (w <= 0) return -1; c += w; n -= w; }
  return 0;
}

static int do_http(int argc, char **argv) {
  if (argc < 5) { printf("usage: netproto http HOST PORT PATH\n"); return 2; }
  const char *host = argv[2], *path = argv[4];
  int port = atoi(argv[3]), verbose = 0;
  const char *range = 0;
  for (int i = 5; i < argc; i++) {
    if (!strcmp(argv[i], "-v")) verbose = 1;
    else if (!strcmp(argv[i], "-r") && i + 1 < argc) range = argv[++i];
  }
  double t0 = now_ms();
  long h = tcp_open(host, port);
  double t1 = now_ms();
  if (h < 0) { printf("http: connect %s:%d failed: %ld\n", host, port, h); return 1; }
  printf("http: connected to %s:%d through the relay in %.1f ms\n", host, port, t1 - t0);
  static char req[1024];
  int n = snprintf(req, sizeof req, "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: generic-test-client/1.0\r\nConnection: close\r\n", path, host);
  if (range) n += snprintf(req + n, sizeof req - n, "Range: bytes=%s\r\n", range);
  n += snprintf(req + n, sizeof req - n, "\r\n");
  if (send_all(h, req, n)) { printf("http: send failed\n"); return 1; }
  long total = 0, r, hdr = -1;
  double tfirst = 0;
  unsigned sum = 0;
  static char head[2048];
  long headlen = 0;
  while ((r = __syscall3(TCP_RECV, h, buf, sizeof buf)) > 0) {
    if (!total) tfirst = now_ms();
    for (long i = 0; i < r; i++) {
      if (hdr < 0) {
        if (headlen < (long)sizeof head - 1) head[headlen++] = buf[i];
        if (headlen >= 4 && !memcmp(head + headlen - 4, "\r\n\r\n", 4)) hdr = total + i + 1;
      } else sum = sum * 31 + (unsigned char)buf[i];
    }
    total += r;
  }
  double t2 = now_ms();
  __syscall1(TCP_CLOSE, h);
  head[headlen] = 0;
  char *eol = strstr(head, "\r\n");
  if (eol && !verbose) *eol = 0;
  printf("http: response: %s\n", head);
  printf("http: %ld bytes (%ld body) in %.1f ms after connect, first byte %.1f ms, %.2f MB/s, body hash %08x\n",
         total, hdr >= 0 ? total - hdr : 0, t2 - t1, tfirst ? tfirst - t1 : 0, total / 1e3 / (t2 - t1 > 0 ? t2 - t1 : 1), sum);
  return r < 0;
}

// A TLS 1.3 ClientHello built by hand: x25519 only, the three TLS 1.3 suites, SNI.
static int client_hello(unsigned char *p, const char *host) {
  unsigned char *s = p;
  int hl = strlen(host);
  unsigned char rnd[64];
  __syscall3(SYS_getrandom, rnd, sizeof rnd, 0);
#define B(x) (*p++ = (unsigned char)(x))
#define W(x) (B((x) >> 8), B(x))
  B(0x16); W(0x0301); unsigned char *reclen = p; p += 2;
  B(0x01); unsigned char *hslen = p; p += 3;
  W(0x0303);
  memcpy(p, rnd, 32); p += 32;          // random
  B(32); memcpy(p, rnd + 32, 32); p += 32; // legacy session id
  W(6); W(0x1301); W(0x1302); W(0x1303);
  B(1); B(0);
  unsigned char *extlen = p; p += 2;
  W(0x0000); W(hl + 5); W(hl + 3); B(0); W(hl); memcpy(p, host, hl); p += hl;   // server_name
  W(0x000a); W(4); W(2); W(0x001d);                                            // supported_groups: x25519
  W(0x000d); W(18); W(16); W(0x0403); W(0x0804); W(0x0401); W(0x0503); W(0x0805); W(0x0501); W(0x0806); W(0x0601); // signature_algorithms
  W(0x002b); W(3); B(2); W(0x0304);                                            // supported_versions: TLS 1.3
  W(0x002d); W(2); B(1); B(1);                                                 // psk_key_exchange_modes
  W(0x0033); W(38); W(36); W(0x001d); W(32);                                   // key_share: x25519
  __syscall3(SYS_getrandom, p, 32, 0); p += 32;
  int e = p - extlen - 2; extlen[0] = e >> 8; extlen[1] = e;
  int h = p - hslen - 3; hslen[0] = h >> 16; hslen[1] = h >> 8; hslen[2] = h;
  int r = p - reclen - 2; reclen[0] = r >> 8; reclen[1] = r;
  return p - s;
}

static int do_tls(int argc, char **argv) {
  const char *host = argv[2];
  int port = argc > 3 ? atoi(argv[3]) : 443;
  double t0 = now_ms();
  long h = tcp_open(host, port);
  if (h < 0) { printf("tls: connect failed: %ld\n", h); return 1; }
  double t1 = now_ms();
  static unsigned char hello[512];
  int n = client_hello(hello, host);
  if (send_all(h, hello, n)) { printf("tls: send failed\n"); return 1; }
  long got = 0, r;
  unsigned char *b = (unsigned char *)buf;
  // read until the first record is complete (5-byte header + length), or the end
  while (got < (long)sizeof buf) {
    r = __syscall3(TCP_RECV, h, b + got, sizeof buf - got);
    if (r <= 0) break;
    got += r;
    if (got >= 5 && got >= 5 + ((b[3] << 8) | b[4])) break;
  }
  double t2 = now_ms();
  __syscall1(TCP_CLOSE, h);
  printf("tls: connected in %.1f ms, sent a %d-byte ClientHello, got %ld bytes in %.1f ms\n", t1 - t0, n, got, t2 - t1);
  if (got < 5 + 4) { printf("tls: no handshake record\n"); return 1; }
  if (b[0] == 0x15) { printf("tls: server sent an alert: level %d description %d\n", b[5], b[6]); return 1; }
  if (b[0] != 0x16 || b[5] != 0x02) { printf("tls: first record type %d, handshake type %d: not a ServerHello\n", b[0], b[5]); return 1; }
  unsigned char *q = b + 9 + 2 + 32;         // after the handshake header, version and random
  q += 1 + q[0];                             // session id echo
  int suite = (q[0] << 8) | q[1];
  q += 3;                                    // suite, compression
  int elen = (q[0] << 8) | q[1], ver = 0, group = 0;
  unsigned char *ep = q + 2, *end = q + 2 + elen;
  while (ep + 4 <= end && ep + 4 <= b + got) {
    int type = (ep[0] << 8) | ep[1], len = (ep[2] << 8) | ep[3];
    if (type == 0x002b && len == 2) ver = (ep[4] << 8) | ep[5];
    if (type == 0x0033 && len >= 2) group = (ep[4] << 8) | ep[5];
    ep += 4 + len;
  }
  printf("tls: ServerHello from %s: cipher suite 0x%04x, selected version 0x%04x%s, key share group 0x%04x\n",
         host, suite, ver, ver == 0x0304 ? " (TLS 1.3)" : "", group);
  printf("tls: the bytes passed the relay untouched: the server parsed our ClientHello and answered it\n");
  return 0;
}

int main(int argc, char **argv) {
  if (argc >= 3 && !strcmp(argv[1], "fetch")) return do_fetch(argc, argv);
  if (argc >= 3 && !strcmp(argv[1], "http")) return do_http(argc, argv);
  if (argc >= 3 && !strcmp(argv[1], "tls")) return do_tls(argc, argv);
  printf("usage: netproto fetch URL [-r A-B] [-o FILE] [-v] | http HOST PORT PATH [-r A-B] [-v] | tls HOST [PORT]\n");
  return 2;
}
