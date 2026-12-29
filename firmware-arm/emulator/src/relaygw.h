/**
 * @file relaygw.h
 * @brief The v1 relay's guard and DNS in the gateway's place (relaygw.c).
 */
#ifndef _RELAYGW_H_
#define _RELAYGW_H_

/* terrier_name: the one name the relay resolves; v2: the cell's option
 * (WPA2, a Nabaztag:tag's: XMPP ports open); relay_ip: the gateway's. */
void relaygw_init(const char *terrier_name, int v2, const char *relay_ip);
void relaygw_report(void);

#endif
