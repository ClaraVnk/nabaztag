/*
 * pty-bridge.c -- the bridge's own protocol file (../../v1-esp32/main/link.c)
 * on a serial device, with this machine's sockets for its Wi-Fi: what the
 * ESP32's bench image does on its USB port, without an ESP32. It is the
 * witness of v1-esp32-tty-proof.sh: the emulator's --esp-tty path proven
 * before a real bridge is plugged in (2026-12-20).
 *
 *   pty-bridge DEVICE HOST PORT      every connection to HOST:PORT
 */
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include "../../v1-esp32/main/link.h"

static int dev = -1, fd = -1, st = LINK_RESET;
static const char *host, *port;
static unsigned opens;

static int  h_wifi(void) { return WIFI_UP; }
static void h_serial(uint8_t sn[6]) { static const uint8_t s[6] = { 0x00, 0x19, 0xdb, 0xde, 0xad, 0xbe }; memcpy(sn, s, 6); }
static int  h_rssi(void) { return -50; }
static void h_close(void) { if(fd >= 0) close(fd); fd = -1; st = LINK_RESET; }
static void h_open(int tls, uint16_t p, const char *asked)
{
  struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *ai = NULL;
  (void)tls; (void)p;
  h_close(); opens++;
  fprintf(stderr, "pty-bridge: open %s -> %s:%s\n", asked, host, port);
  if(getaddrinfo(host, port, &hints, &ai) || !ai) { st = LINK_FAILED; return; }
  fd = socket(AF_INET, SOCK_STREAM, 0);
  if(fd < 0 || connect(fd, ai->ai_addr, ai->ai_addrlen)) { if(fd >= 0) close(fd); fd = -1; st = LINK_FAILED; }
  else { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK); st = LINK_OPEN; }
  freeaddrinfo(ai);
}
static int h_write(const uint8_t *p, unsigned n) { if(fd < 0) return st; return send(fd, p, n, 0) == (ssize_t)n ? 0 : LINK_RESET; }
static int h_read(uint8_t *p, unsigned max, unsigned *n)
{
  ssize_t r;
  *n = 0;
  if(fd < 0) return st;
  r = recv(fd, p, max, 0);
  if(r > 0) { *n = (unsigned)r; return LINK_OPEN; }
  if(r == 0) { close(fd); fd = -1; st = LINK_RESET; return LINK_EOF; }
  if(errno == EAGAIN || errno == EWOULDBLOCK) return LINK_OPEN;
  h_close(); return LINK_RESET;
}
static void h_setup(void) {}
static void h_tx(const uint8_t *p, unsigned n) { while(n) { ssize_t w = write(dev, p, n); if(w > 0) { p += w; n -= (unsigned)w; } } }
static void h_log(uint8_t c) { fputc(c, stderr); }

static const struct link_host hostfns = { h_wifi, h_serial, h_rssi, h_open, h_write, h_read, h_close, h_setup, h_tx, h_log, NULL, NULL, NULL, NULL, NULL };

int main(int argc, char **argv)
{
  struct link l;
  struct termios t;
  uint8_t b[256];
  if(argc != 4) { fprintf(stderr, "usage: %s DEVICE HOST PORT\n", argv[0]); return 2; }
  host = argv[2]; port = argv[3];
  dev = open(argv[1], O_RDWR | O_NOCTTY);
  if(dev < 0) { perror(argv[1]); return 1; }
  if(tcgetattr(dev, &t) == 0) { cfmakeraw(&t); tcsetattr(dev, TCSANOW, &t); }
  link_init(&l, &hostfns);
  for(;;) {
    ssize_t r = read(dev, b, sizeof(b));
    struct timespec now;
    if(r <= 0) { if(r < 0 && errno != EINTR && errno != EAGAIN) break; continue; }
    clock_gettime(CLOCK_MONOTONIC, &now);
    link_rx(&l, b, (unsigned)r, (uint32_t)(now.tv_sec * 1000 + now.tv_nsec / 1000000));
  }
  fprintf(stderr, "pty-bridge: %u frames, %u bad CRC, %u repeats, %u connections\n", l.frames, l.bad_crc, l.repeats, opens);
  return 0;
}
