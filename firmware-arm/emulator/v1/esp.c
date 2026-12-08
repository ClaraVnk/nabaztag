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
 * to answer (--esp-latency MS).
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

#include "board.h"
#include "esp.h"
#include "../../v1-esp32/main/link.h"

static struct {
  struct link link;
  char     warren[64];
  uint16_t port80;
  uint8_t  sn[6];
  double   wifi_at, latency_ms, down_at, down_for;
  unsigned lose, corrupt, garble;       /* the Nth answer, the Nth command */
  unsigned answers, frames_in;
  int      fd, state;                   /* LINK_* of the connection */
  int      setup;
  unsigned opens, bytes_up, bytes_down, lost, corrupted, garbled;
} E = { .fd = -1, .state = LINK_RESET, .wifi_at = 2, .latency_ms = 2, .down_at = -1,
        .sn = { 0x00, 0x19, 0xdb, 0x00, 0xbe, 0xef } };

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
  if(E.corrupt && E.answers == E.corrupt) {
    copy[n / 2] ^= 0x10; E.corrupted++;
    board_log("esp: answer %u with a bit flipped (--esp-corrupt)", E.answers);
  }
  board_uart_to_pic(copy, n, E.latency_ms);
}

static void h_log(uint8_t c) { board_uart_line(c); }

static const struct link_host host = {
  h_wifi, h_serial, h_rssi, h_open, h_write, h_read, h_close, h_setup, h_tx, h_log
};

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
  else if(!strcmp(what, "down-at")) E.down_at = v;
  else if(!strcmp(what, "down-for")) E.down_for = v;
}

void esp_from_pic(uint8_t c)
{
  /* --esp-garble N: a bit flipped in the payload of the Nth frame the PIC sends */
  if(c == 0x01 && E.link.state == 0) E.frames_in++;
  if(E.garble && E.frames_in == E.garble && E.link.state == 2) { c ^= 0x04; E.garbled++; E.garble = 0; board_log("esp: a bit of the PIC's frame flipped on the wire (--esp-garble)"); }
  link_rx(&E.link, &c, 1, (uint32_t)(now_s() * 1000));
}

void esp_report(void)
{
  if(!B.esp) return;
  board_log("esp: %u frames from the PIC, %u with a wrong CRC, %u abandoned, %u repeated and answered from memory",
            E.link.frames, E.link.bad_crc, E.link.aborted, E.link.repeats);
  board_log("esp: %u connections, %u bytes up, %u down; answers lost %u, corrupted %u; receive overruns on the PIC %u",
            E.opens, E.bytes_up, E.bytes_down, E.lost, E.corrupted, B.rx_overruns);
}
