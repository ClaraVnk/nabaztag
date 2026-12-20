/* Given to lwIP as ESP_IDF_LWIP_HOOK_FILENAME (CMakeLists.txt): every IPv4
 * packet passes relay_ip4_input before lwIP routes it, so what the guard
 * refuses is never forwarded, NAT or not. */
#ifndef RELAY_HOOKS_H
#define RELAY_HOOKS_H

struct pbuf;
struct netif;

int relay_ip4_input(struct pbuf *p, struct netif *inp);

#define LWIP_HOOK_IP4_INPUT(p, inp) relay_ip4_input((p), (inp))

#endif
