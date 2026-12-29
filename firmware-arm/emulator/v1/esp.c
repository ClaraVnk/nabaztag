/**
 * @file esp.c
 * @brief The Wi-Fi bridge (an ESP32 on the v1's serial header J3), for the
 *        native firmware built with LINK=esp.
 *
 * The protocol's code is the bridge's own: ../../v1-esp32/main/link.c is
 * compiled in here, so the frames, the CRC, the repeated answer are what
 * the ESP32 runs. What stands for the ESP32's Wi-Fi and sockets is this
 * file: a Wi-Fi that comes up after a while (--esp-wifi-at), one TCP
 * connection to the warren, as the emulator's gateway sends the rabbit's
 * connections there whatever name it asked for (port 80 to --port80).
 *
 * The line is UART1 at 115 200 (board.c): a byte takes ten bit times each
 * way, the PIC's receiver holds two. The faults a wire and a busy PIC can
 * make are options: an answer lost (--esp-lose N), a bit of one flipped
 * (--esp-corrupt N), a command's byte flipped on its way (--esp-garble N),
 * the Wi-Fi gone for a while (--esp-wifi-down AT SECONDS), the bridge slow
 * to answer (--esp-latency MS), the server not answering while the Wi-Fi
 * is up (--esp-server-down AT SECONDS; 0 seconds: for good), the server's
 * bytes stopping for a while under a download (--esp-stall BYTES SECONDS).
 *
 * The bridge's adoption key (../../v1-esp32/main/kx.c) is a schedule here:
 * --esp-kx-at SECONDS STATE COLOURS (up to eight) says what 'S' answers
 * from then on, as the bridge's state (0 none, 1 waiting for its owner, 2
 * confirmed, 3 refused) and five colours of 0-7. --esp-old-s answers 'S'
 * as a bridge of LINK_VERSION 2 did, nine bytes; --esp-s3 as one of
 * version 3, twelve (no telemetry for the poll's bt=). --esp-server NAME is
 * the server set on the bridge's page, which 'N' answers (none without it).
 *
 * --esp-tty PATH puts a real bridge on the line instead (2026-12-20): the
 * ESP32 built with BENCH (../../v1-esp32/build.sh --bench) speaks the line
 * on its USB port, so the PIC here talks to its real Wi-Fi, DNS, sockets
 * and pages before anything is wired in a rabbit. The emulator then runs
 * at the wall clock's pace (--realtime), as the bridge answers in it.
 */
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <termios.h>
#include <poll.h>

#include "board.h"
#include "esp.h"
#include "../../v1-esp32/main/link.h"

static struct {
  struct link link;
  char     warren[64];
  uint16_t port80;
  uint8_t  sn[6];
  double   wifi_at, latency_ms, down_at, down_for;
  double   srv_down_at, srv_down_for;   /* --esp-server-down: no connection can be made then */
  double   ring_at;                     /* --esp-ring-at: the Terrier rings once then; <0 never */
  int      live, rung;                  /* the session up (with --esp-ring-at), rings served */
  struct { double at; int state; uint8_t colors[5]; } kx[8];   /* --esp-kx-at */
  int      nkx, kx_said, old_s;
  char     server[48];                  /* --esp-server: what 'N' answers */
  double   restart_at;                  /* --esp-restart-at: its minutes up start again then */
  char     server2[48]; double server2_at;   /* --esp-server-at: from then on */
  unsigned lose, corrupt, garble;       /* the Nth answer, the Nth command */
  unsigned stall_at; double stall_for, stall_until;   /* --esp-stall: nothing more from the server for a while, that many bytes down */
  unsigned answers, frames_in;
  int      fd, state;                   /* LINK_* of the connection */
  int      setup;
  unsigned opens, bytes_up, bytes_down, lost, corrupted, garbled;
} E = { .fd = -1, .state = LINK_RESET, .wifi_at = 2, .latency_ms = 2, .down_at = -1, .srv_down_at = -1, .server2_at = -1, .restart_at = -1, .ring_at = -1,
        .sn = { 0x00, 0x19, 0xdb, 0x00, 0xbe, 0xef } };

static int tty = -1;                    /* --esp-tty: a real bridge */

/* With a real bridge the PIC's log goes to it, between the frames, and
 * shows on its page. A second reader of the same protocol, with no hands
 * (it opens nothing, answers nothing), gives the log back here as well, so
 * the run's log reads as with the model (2026-12-20: the first tty proof
 * found 6 polls in the bridge's log and none in the emulator's). */
static struct link shadow;
static int  s_wifi(void) { return WIFI_UP; }
static void s_serial(uint8_t sn[6]) { memset(sn, 0, 6); }
static int  s_rssi(void) { return 0; }
static void s_open(int tls, uint16_t port, const char *host) { (void)tls; (void)port; (void)host; }
static int  s_write(const uint8_t *p, unsigned n) { (void)p; (void)n; return 0; }
static int  s_read(uint8_t *p, unsigned max, unsigned *n) { (void)p; (void)max; *n = 0; return LINK_OPEN; }
static void s_none(void) {}
static void s_tx(const uint8_t *p, unsigned n) { (void)p; (void)n; }
static void s_log(uint8_t c) { board_uart_line(c); }
static const struct link_host shadow_host = { s_wifi, s_serial, s_rssi, s_open, s_write, s_read, s_none, s_none, s_tx, s_log, NULL, NULL, NULL, NULL, NULL };

static double now_s(void) { return (double)B.pic.cycles / CYCLES_HZ; }

static int h_wifi(void)
{
  double t = now_s();
  if(E.setup) return WIFI_SETUP;
  if(t < E.wifi_at) return WIFI_JOINING;
  if(E.down_at >= 0 && t >= E.down_at && (E.down_for == 0 || t < E.down_at + E.down_for)) return WIFI_JOINING;
  return WIFI_UP;
}
static void h_serial(uint8_t sn[6]) { memcpy(sn, E.sn, 6); }
static int h_rssi(void) { return -55; }

static void h_close(void)
{
  if(E.fd >= 0) { close(E.fd); E.fd = -1; }
  E.state = LINK_RESET;
}

static void h_open(int tls, uint16_t port, const char *host)
{
  struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *ai = NULL;
  char p[8];
  h_close();
  E.opens++;
  snprintf(p, sizeof(p), "%u", port == 80 && E.port80 ? E.port80 : port);
  board_log("esp: open %s:%u%s -> %s:%s", host, port, tls ? " (TLS asked: not modelled, plain)" : "", E.warren, p);
  if(h_wifi() != WIFI_UP) { E.state = LINK_NO_WIFI; return; }
  if(E.srv_down_at >= 0 && now_s() >= E.srv_down_at && (E.srv_down_for == 0 || now_s() < E.srv_down_at + E.srv_down_for)) {
    board_log("esp: the server does not answer (--esp-server-down)");
    E.state = LINK_FAILED;
    return;
  }
  if(getaddrinfo(E.warren, p, &hints, &ai) || !ai) { E.state = LINK_FAILED; return; }
  E.fd = socket(AF_INET, SOCK_STREAM, 0);
  if(E.fd < 0 || connect(E.fd, ai->ai_addr, ai->ai_addrlen)) {
    board_log("esp: connect: %s", strerror(errno));
    if(E.fd >= 0) close(E.fd);
    E.fd = -1; E.state = LINK_FAILED;
  } else {
    fcntl(E.fd, F_SETFL, fcntl(E.fd, F_GETFL) | O_NONBLOCK);
    E.state = LINK_OPEN;
  }
  freeaddrinfo(ai);
}

static int h_write(const uint8_t *p, unsigned n)
{
  if(E.fd < 0) return E.state;
  if(send(E.fd, p, n, MSG_NOSIGNAL) != (ssize_t)n) { h_close(); return LINK_RESET; }
  E.bytes_up += n;
  return 0;
}

static int h_read(uint8_t *p, unsigned max, unsigned *n)
{
  ssize_t r;
  *n = 0;
  if(E.fd < 0) return E.state;
  /* --esp-stall BYTES SECONDS: the server's bytes stop there for a while
   * (the emulator's seconds, not the warren's: a run goes five times
   * faster than the clock). A sound played while it arrives runs dry. */
  if(E.stall_at && E.bytes_down >= E.stall_at) {
    if(E.stall_until == 0) { E.stall_until = now_s() + E.stall_for; board_log("esp: the server stalls for %.1f s, %u bytes down", E.stall_for, E.bytes_down); }
    if(now_s() < E.stall_until) return LINK_OPEN;
    E.stall_at = 0;
  }
  if(E.stall_at && E.bytes_down + max > E.stall_at) max = E.stall_at - E.bytes_down;
  r = recv(E.fd, p, max, 0);
  if(r > 0) { *n = (unsigned)r; E.bytes_down += (unsigned)r; return LINK_OPEN; }
  if(r == 0) { close(E.fd); E.fd = -1; E.state = LINK_RESET; return LINK_EOF; }
  if(errno == EAGAIN || errno == EWOULDBLOCK) return LINK_OPEN;
  h_close();
  return LINK_RESET;
}

static void h_setup(void) { E.setup = 1; board_log("esp: the set-up access point is asked for"); }

static void h_tx(const uint8_t *p, unsigned n)
{
  uint8_t copy[5 + LINK_PAYLOAD + 2];
  E.answers++;
  if(E.lose && E.answers == E.lose) { E.lost++; board_log("esp: answer %u lost on the wire (--esp-lose)", E.answers); return; }
  memcpy(copy, p, n);
  /* --esp-old-s: the 'S' answer of a bridge of LINK_VERSION 2, its first
   * nine bytes under a CRC of their own. */
  if(E.old_s && E.link.cmd == 'S' && n == 6 + 12 + LINK_TEL) {
    uint16_t crc = 0xFFFF;
    unsigned k = (unsigned)E.old_s;     /* 9: LINK_VERSION 2; 12: 3 */
    copy[3] = (uint8_t)k; copy[4 + 6] = k == 9 ? 2 : 3;
    for(unsigned i = 1; i < 4 + k; i++) crc = link_crc(crc, copy[i]);
    copy[4 + k] = (uint8_t)(crc >> 8); copy[5 + k] = (uint8_t)crc;
    n = 6 + k;
  }
  if(E.corrupt && E.answers == E.corrupt) {
    copy[n / 2] ^= 0x10; E.corrupted++;
    board_log("esp: answer %u with a bit flipped (--esp-corrupt)", E.answers);
  }
  board_uart_to_pic(copy, n, E.latency_ms);
}

static void h_log(uint8_t c) { board_uart_line(c); }

/* The bridge's MQTT session (v1-esp32/main/push.c), modelled: up with the
 * Wi-Fi when a ring is planned, and one ring at --esp-ring-at. */
static int h_ring(void)
{
  int f = 0;
  if(E.ring_at < 0 || h_wifi() != WIFI_UP) return 0;
  if(!E.live) { E.live = 1; board_log("esp: the Terrier's session is up"); }
  f = LINK_LIVE;
  if(!E.rung && now_s() >= E.ring_at) { E.rung = 1; f |= LINK_RUNG; board_log("esp: the Terrier rings (%.1f s)", now_s()); }
  return f;
}

/* The adoption key as the schedule has it now (--esp-kx-at). */
static int h_key(uint8_t colors[5])
{
  double t = now_s();
  int i, at = -1;
  for(i = 0; i < E.nkx; i++) if(t >= E.kx[i].at) at = i;
  if(at < 0) return LINK_KEY_NONE;
  memcpy(colors, E.kx[at].colors, 5);
  if(E.kx_said != at + 1) {
    E.kx_said = at + 1;
    board_log("esp: the key is %s, colours %d%d%d%d%d (%.1f s)",
              E.kx[at].state == LINK_KEY_PENDING ? "pending" : E.kx[at].state == LINK_KEY_CONFIRMED ? "confirmed"
              : E.kx[at].state == LINK_KEY_REFUSED ? "refused" : "none",
              colors[0], colors[1], colors[2], colors[3], colors[4], t);
  }
  return E.kx[at].state;
}

/* What a bridge says of itself (LINK_TEL): its version 1.2.3, channel 11,
 * the Wi-Fi lost as many times as --esp-wifi-down made it, the minutes
 * since the start, a power-on, the line's own counters. */
static void h_tel(uint8_t out[LINK_TEL])
{
  double t = now_s();
  unsigned min = (unsigned)((E.restart_at >= 0 && t >= E.restart_at ? t - E.restart_at : t) / 60);
  out[0] = LINK_TEL_FORMAT; out[1] = 1; out[2] = 2; out[3] = 3;
  out[4] = 11;
  out[5] = (uint8_t)(E.down_at >= 0 && t >= E.down_at);
  out[6] = (uint8_t)(min >> 8); out[7] = (uint8_t)min;
  out[8] = 1;
  out[9] = (uint8_t)E.link.bad_crc; out[10] = (uint8_t)E.link.repeats; out[11] = 0;
}

/* 'N': the server set on the bridge's page (--esp-server). */
static unsigned h_server(char *name, unsigned max)
{
  const char *s = E.server2_at >= 0 && now_s() >= E.server2_at ? E.server2 : E.server;
  unsigned n = (unsigned)strlen(s);
  if(n > max) return 0;
  memcpy(name, s, n);
  if(n) board_log("esp: the page's server is %s", s);
  return n;
}

/* 'K': the PIC's image key, for the Terrier (../../v1-esp32/main/upd.c).
 * Said here by its CRC only (link_crc over the 32 bytes), which the proof
 * compares with the key it built the image with. */
static void h_pickey(uint8_t board, const uint8_t key[32])
{
  uint16_t crc = 0xFFFF;
  for(int i = 0; i < 32; i++) crc = link_crc(crc, key[i]);
  board_log("esp: the PIC (board %02x) gave its image key, CRC %04x", board, crc);
}

static const struct link_host host = {
  h_wifi, h_serial, h_rssi, h_open, h_write, h_read, h_close, h_setup, h_tx, h_log, h_ring, h_key, h_tel, h_server, h_pickey
};

void esp_server(const char *name) { snprintf(E.server, sizeof(E.server), "%s", name); }
void esp_server_at(double at, const char *name) { E.server2_at = at; snprintf(E.server2, sizeof(E.server2), "%s", name); }

void esp_kx_at(double at, int state, const char *colors)
{
  int i;
  if(E.nkx == 8) return;
  E.kx[E.nkx].at = at; E.kx[E.nkx].state = state;
  for(i = 0; i < 5 && colors[i]; i++) E.kx[E.nkx].colors[i] = (uint8_t)((colors[i] - '0') & 7);
  E.nkx++;
}

void esp_attach(const char *warren_host, uint16_t port80)
{
  snprintf(E.warren, sizeof(E.warren), "%s", warren_host ? warren_host : "127.0.0.1");
  E.port80 = port80;
  link_init(&E.link, &host);
  B.esp = 1;
  board_log("esp: a Wi-Fi bridge on UART1 (J3), 115200 baud; the PCMCIA card is not there");
}

void esp_set_serial(const uint8_t sn[6]) { memcpy(E.sn, sn, 6); }

void esp_set(const char *what, double v)
{
  if(!strcmp(what, "wifi-at")) E.wifi_at = v;
  else if(!strcmp(what, "latency")) E.latency_ms = v;
  else if(!strcmp(what, "lose")) E.lose = (unsigned)v;
  else if(!strcmp(what, "corrupt")) E.corrupt = (unsigned)v;
  else if(!strcmp(what, "garble")) E.garble = (unsigned)v;
  else if(!strcmp(what, "stall-at")) E.stall_at = (unsigned)v;
  else if(!strcmp(what, "stall-for")) E.stall_for = v;
  else if(!strcmp(what, "down-at")) E.down_at = v;
  else if(!strcmp(what, "down-for")) E.down_for = v;
  else if(!strcmp(what, "ring-at")) E.ring_at = v;
  else if(!strcmp(what, "srv-down-at")) E.srv_down_at = v;
  else if(!strcmp(what, "restart-at")) E.restart_at = v;
  else if(!strcmp(what, "srv-down-for")) E.srv_down_for = v;
  else if(!strcmp(what, "old-s")) E.old_s = (int)v;
}

void esp_attach_tty(const char *path)
{
  struct termios t;
  tty = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
  if(tty < 0) { board_log("esp: %s: %s", path, strerror(errno)); return; }
  if(tcgetattr(tty, &t) == 0) {
    cfmakeraw(&t); cfsetispeed(&t, B115200); cfsetospeed(&t, B115200);
    t.c_cflag |= CLOCAL | CREAD; t.c_cflag &= ~(tcflag_t)CRTSCTS;
    tcsetattr(tty, TCSANOW, &t);
  }
  tcflush(tty, TCIOFLUSH);
  link_init(&shadow, &shadow_host);
  B.esp = 1;
  board_log("esp: a real bridge on UART1, through %s", path);
}

/* What the real bridge said since the last look, into the PIC's line. */
void esp_tty_poll(void)
{
  uint8_t b[256];
  ssize_t r;
  if(tty < 0) return;
  while((r = read(tty, b, sizeof(b))) > 0) { E.answers++; board_uart_to_pic(b, (unsigned)r, 0); }
}

void esp_from_pic(uint8_t c)
{
  if(tty >= 0) {
    E.frames_in += (c == 0x01);
    link_rx(&shadow, &c, 1, (uint32_t)(now_s() * 1000));
    /* A bridge that stops draining (reset, stall) must not hang the run:
     * 100 ms, then the byte is lost, as on a wire nobody listens to. */
    while(write(tty, &c, 1) < 0) {
      struct pollfd w = { tty, POLLOUT, 0 };
      if(errno != EAGAIN || poll(&w, 1, 100) <= 0) { E.lost++; break; }
    }
    return;
  }
  /* --esp-garble N: a bit flipped in the payload of the Nth frame the PIC sends */
  if(c == 0x01 && E.link.state == 0) E.frames_in++;
  if(E.garble && E.frames_in == E.garble && E.link.state == 2) { c ^= 0x04; E.garbled++; E.garble = 0; board_log("esp: a bit of the PIC's frame flipped on the wire (--esp-garble)"); }
  link_rx(&E.link, &c, 1, (uint32_t)(now_s() * 1000));
}

void esp_report(void)
{
  if(!B.esp) return;
  if(tty >= 0) {
    board_log("esp: real bridge: %u reads from it, %u bytes it did not take; receive overruns on the PIC %u", E.answers, E.lost, B.rx_overruns);
    return;
  }
  board_log("esp: %u frames from the PIC, %u with a wrong CRC, %u abandoned, %u repeated and answered from memory",
            E.link.frames, E.link.bad_crc, E.link.aborted, E.link.repeats);
  board_log("esp: %u connections, %u bytes up, %u down; answers lost %u, corrupted %u; receive overruns on the PIC %u",
            E.opens, E.bytes_up, E.bytes_down, E.lost, E.corrupted, B.rx_overruns);
}
