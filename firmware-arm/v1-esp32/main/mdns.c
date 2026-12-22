/*
 * mdns.c -- the bridge's name on the house's network, as Naboot's
 * "naboot.local" (../boot-mods/mdns.mtl): "nabaztag-xxxx.local", the xxxx
 * of its access point's name, for its page to be found without looking for
 * its address on the router.
 *
 * As Naboot: an unsolicited A answer to 224.0.0.251:5353 when the network
 * comes up and every minute (cache-flush, TTL 120). More than Naboot: a
 * question for the name is answered too (to the group, or straight to a
 * resolver that asked from another port: RFC 6762 6.7), so a resolver that
 * keeps no unsolicited answers finds it as well. A records only; no
 * service, no probing (the name carries the serial number's end).
 *
 * The other way -- the rabbit's server named "something.local", a Home
 * Assistant add-on's -- is lwIP's own (CONFIG_LWIP_DNS_SUPPORT_MDNS_QUERIES,
 * sdkconfig.defaults): getaddrinfo() asks the group for a name that ends in
 * ".local" and for no other, so the Terrier's name is never asked there,
 * and the session on the adoption key is checked by the key whatever
 * answered. A ".local" server is the house's: whoever is on the house's
 * network can answer for it, as for any name its router serves.
 *
 * Not a component of the IDF's: since v5 its mdns is fetched from the
 * component registry at build time, one more thing to fetch and to trust
 * for forty bytes of answer.
 */
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "bridge.h"

#define MDNS_PORT   5353
#ifdef KX_PROOF
/* QEMU's user network carries nothing to a group: the machine it runs on
 * stands for it (../CMakeLists.txt, v1-bridge-mdns-proof.sh). */
#define MDNS_GROUP  "10.0.2.2"
#else
#define MDNS_GROUP  "224.0.0.251"
#endif
#define ANNOUNCE_S  60
static const char *TAG = "mdns";
static char label[16];                  /* "nabaztag-xxxx" */

/* An answer for our name: to the group (id 0, cache-flush, TTL 120) or to
 * one resolver (its id and question back, TTL 10). */
static int answer(uint8_t *m, uint16_t id, int legacy, uint32_t ip)
{
  int n = 0, i, ln = (int)strlen(label);
  uint8_t name[32];
  int nl = 0;
  name[nl++] = (uint8_t)ln; memcpy(name + nl, label, (size_t)ln); nl += ln;
  name[nl++] = 5; memcpy(name + nl, "local", 5); nl += 5;
  name[nl++] = 0;
  m[n++] = (uint8_t)(id >> 8); m[n++] = (uint8_t)id;
  m[n++] = 0x84; m[n++] = 0x00;                         /* an answer, authoritative */
  m[n++] = 0; m[n++] = (uint8_t)(legacy ? 1 : 0);       /* questions */
  m[n++] = 0; m[n++] = 1;                               /* answers */
  for(i = 0; i < 4; i++) m[n++] = 0;
  if(legacy) { memcpy(m + n, name, (size_t)nl); n += nl; m[n++] = 0; m[n++] = 1; m[n++] = 0; m[n++] = 1; }
  memcpy(m + n, name, (size_t)nl); n += nl;
  m[n++] = 0; m[n++] = 1;                               /* A */
  m[n++] = (uint8_t)(legacy ? 0x00 : 0x80); m[n++] = 1; /* IN, cache-flush to the group */
  m[n++] = 0; m[n++] = 0; m[n++] = 0; m[n++] = (uint8_t)(legacy ? 10 : 120);
  m[n++] = 0; m[n++] = 4;
  memcpy(m + n, &ip, 4); n += 4;                        /* network order already */
  return n;
}

/* Does this message ask for our name's address? */
static bool asks_us(const uint8_t *m, int len)
{
  int qd, at = 12, ln = (int)strlen(label);
  if(len < 12 || (m[2] & 0x80)) return false;           /* an answer */
  qd = m[4] << 8 | m[5];
  while(qd-- > 0 && at < len) {
    int start = at, type;
    while(at < len && m[at]) {
      if(m[at] & 0xC0) return false;                    /* a pointer in a question: not ours to follow */
      at += m[at] + 1;
    }
    at++;
    if(at + 4 > len) return false;
    type = m[at] << 8 | m[at + 1];
    at += 4;
    if((type == 1 || type == 255) && at - 4 - start == ln + 8 && m[start] == ln
       && !strncasecmp((const char *)m + start + 1, label, (size_t)ln)
       && m[start + 1 + ln] == 5 && !strncasecmp((const char *)m + start + 2 + ln, "local", 5)) return true;
  }
  return false;
}

static void mdns_task(void *arg)
{
  static uint8_t in[512], out[96];
  (void)arg;
  for(;;) {
    char a[16];
    struct sockaddr_in me = { .sin_family = AF_INET, .sin_port = htons(MDNS_PORT) }, group = me, from;
    struct ip_mreq mr;
    struct timeval tv = { .tv_sec = 1 };
    uint32_t ip;
    int s, one = 1, ttl = 255, since = ANNOUNCE_S;
    wifi_addr(a);
    if(!a[0] || !(ip = inet_addr(a)) || (s = socket(AF_INET, SOCK_DGRAM, 0)) < 0) { vTaskDelay(pdMS_TO_TICKS(2000)); continue; }
    group.sin_addr.s_addr = inet_addr(MDNS_GROUP);
    mr.imr_multiaddr = group.sin_addr; mr.imr_interface.s_addr = ip;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, &mr.imr_interface, sizeof(mr.imr_interface));
    if(bind(s, (struct sockaddr *)&me, sizeof(me)) < 0) { close(s); vTaskDelay(pdMS_TO_TICKS(5000)); continue; }
    setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof(mr));
    ESP_LOGI(TAG, "%s.local is %s", label, a);
    for(;;) {
      socklen_t fl = sizeof(from);
      int n;
      if(since >= ANNOUNCE_S) {
        /* the address may have changed, or the network gone: start again */
        char now[16];
        wifi_addr(now);
        if(strcmp(now, a)) break;
        sendto(s, out, (size_t)answer(out, 0, 0, ip), 0, (struct sockaddr *)&group, sizeof(group));
        since = 0;
      }
      n = recvfrom(s, in, sizeof(in), 0, (struct sockaddr *)&from, &fl);
      if(n < 0) { since++; continue; }                  /* a second with nothing */
      if(!asks_us(in, n)) continue;
      if(ntohs(from.sin_port) == MDNS_PORT)
        sendto(s, out, (size_t)answer(out, 0, 0, ip), 0, (struct sockaddr *)&group, sizeof(group));
      else
        sendto(s, out, (size_t)answer(out, (uint16_t)(in[0] << 8 | in[1]), 1, ip), 0, (struct sockaddr *)&from, fl);
    }
    close(s);
  }
}

void mdns_start(void)
{
  snprintf(label, sizeof(label), "nabaztag-%02x%02x", settings.sn[4], settings.sn[5]);
  xTaskCreate(mdns_task, "mdns", 3072, NULL, 3, NULL);
}
