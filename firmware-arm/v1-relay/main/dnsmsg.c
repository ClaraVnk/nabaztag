#include "dnsmsg.h"

#include <ctype.h>
#include <string.h>

int dns_question(const uint8_t *msg, size_t len, char *name, size_t name_len,
                 uint16_t *qtype, size_t *question_end)
{
    if (len < 12 || name_len < 2)
        return 0;
    if (msg[2] & 0x80)                          /* QR: an answer, not a query */
        return 0;
    if (((msg[2] >> 3) & 0x0F) != 0)            /* OPCODE: a standard query only */
        return 0;
    if (msg[4] != 0 || msg[5] != 1)             /* one question */
        return 0;
    size_t p = 12, o = 0;
    for (;;) {
        if (p >= len)
            return 0;
        uint8_t l = msg[p++];
        if (l == 0)
            break;
        if (l & 0xC0)                           /* no compression in a question */
            return 0;
        if (p + l > len || o + l + 2 > name_len)
            return 0;
        if (o)
            name[o++] = '.';
        for (uint8_t i = 0; i < l; i++) {
            char c = (char)msg[p + i];
            if (!c || c == '.')                 /* a dot or a NUL inside a label */
                return 0;
            name[o++] = (char)tolower((unsigned char)c);
        }
        p += l;
    }
    if (p + 4 > len)
        return 0;
    name[o] = 0;
    *qtype = (uint16_t)(msg[p] << 8 | msg[p + 1]);
    *question_end = p + 4;
    return 1;
}

size_t dns_answer(const uint8_t *query, size_t question_end, const uint32_t *addrs,
                  int n_addrs, uint8_t *out, size_t out_len)
{
    size_t need = question_end + (size_t)(n_addrs > 0 ? n_addrs : 0) * 16;
    if (need > out_len || question_end < 12)
        return 0;
    memcpy(out, query, question_end);
    out[2] = (uint8_t)(0x80 | (query[2] & 0x01));      /* QR, RD copied */
    out[3] = (uint8_t)(0x80 | (n_addrs == 0 ? 3 : 0)); /* RA, NXDOMAIN or NOERROR */
    out[6] = 0;
    out[7] = (uint8_t)(n_addrs > 0 ? n_addrs : 0);     /* ANCOUNT */
    out[8] = out[9] = out[10] = out[11] = 0;           /* no authority, no additional */
    size_t p = question_end;
    for (int i = 0; i < n_addrs; i++) {
        static const uint8_t rr[] = { 0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4 };
        memcpy(out + p, rr, sizeof rr);                 /* the name, A, IN, 60 s */
        memcpy(out + p + sizeof rr, &addrs[i], 4);
        p += 16;
    }
    return p;
}
