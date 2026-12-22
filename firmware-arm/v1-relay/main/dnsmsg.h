/* The DNS the rabbit's cell gets: one question read, one answer written.
 * Pure C, tested on the host (test/guard_test.c). The relay answers a name
 * the guard allows with the addresses it resolved on the house side, and
 * any other name with NXDOMAIN: nothing else is ever looked up for the
 * cell, so a station on it learns no other address through the relay. */
#ifndef DNSMSG_H
#define DNSMSG_H

#include <stddef.h>
#include <stdint.h>

/* The query's name (lower case, dotted) and its type; 0 when the message
 * is not one plain question (QR=0, QDCOUNT=1, no compression in it). */
int dns_question(const uint8_t *msg, size_t len, char *name, size_t name_len,
                 uint16_t *qtype, size_t *question_end);

/* The answer to that query, in `out`: n_addrs A records (network order) or,
 * with n_addrs == 0, NXDOMAIN (rcode 3); with n_addrs < 0, no record and
 * no error (an allowed name asked for another type). Returns its length, 0 if it does
 * not fit. */
size_t dns_answer(const uint8_t *query, size_t question_end, const uint32_t *addrs,
                  int n_addrs, uint8_t *out, size_t out_len);

#endif
