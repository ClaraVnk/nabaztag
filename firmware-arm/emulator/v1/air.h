/**
 * @file air.h
 * @brief The card's ad hoc cell as 802.11 frames on a UDP socket (air.c).
 */
#ifndef _AIR_H_
#define _AIR_H_

#include <stdint.h>

int  air_open(unsigned listen_port, unsigned peer_port);
int  air_on(void);
void air_poll(void);
void air_from_card(const uint8_t *buf, unsigned len);

#endif /* _AIR_H_ */
