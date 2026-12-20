/*
 * rate_tables (apply-mods.py, 2026-12-15): ieee80211.c's rate conversions
 * as tables, against the switch statements they replace.
 *
 * The four functions are static in a file that cannot be compiled off the
 * rabbit, so the Makefile cuts them out of the vendored ieee80211.c before
 * the step (old.inc) and after it (new.inc), and this file includes both
 * under different names. Every input there is: 65 536 masks, 256 rates.
 * What the radio is handed must not change by one bit.
 */
#include <stdint.h>
#include <stdio.h>

#include "defs.h"

#define EOL "\n"
static unsigned unknown_old, unknown_new, *unknown;
#define DBG_WIFI(s) ((void)(s), (*unknown)++)

#define ieee80211_rate_to_mask       old_rate_to_mask
#define ieee80211_mask_to_rate       old_mask_to_rate
#define ieee80211_mask_to_rt2501rate old_mask_to_rt2501rate
#define ieee80211_mask_to_rt2501mask old_mask_to_rt2501mask
#include "old.inc"
#undef ieee80211_rate_to_mask
#undef ieee80211_mask_to_rate
#undef ieee80211_mask_to_rt2501rate
#undef ieee80211_mask_to_rt2501mask

#define ieee80211_rate_to_mask       new_rate_to_mask
#define ieee80211_mask_to_rate       new_mask_to_rate
#define ieee80211_mask_to_rt2501rate new_mask_to_rt2501rate
#define ieee80211_mask_to_rt2501mask new_mask_to_rt2501mask
#include "new.inc"

int main(void)
{
  unsigned m, r, bad = 0, known = 0, fixed = 0;

  for (m = 0; m < 65536; m++) {
    uint8_t a, b;
    unknown = &unknown_old; a = old_mask_to_rate((uint16_t)m);
    unknown = &unknown_new; b = new_mask_to_rate((uint16_t)m);
    if (a != b) bad++;
    if (a) known++;
#ifdef RATE_12_18
    /* rate_12_18: those two masks get their own rate, all else as before. */
    if (m == IEEE80211_RATEMASK_12 || m == IEEE80211_RATEMASK_18) {
      uint8_t want = m == IEEE80211_RATEMASK_12 ? RT2501_RATE_12 : RT2501_RATE_18;
      if (old_mask_to_rt2501rate((uint16_t)m) != RT2501_RATE_1) bad++;   /* the bug, witnessed */
      if (new_mask_to_rt2501rate((uint16_t)m) != want) bad++;
      fixed++;
    } else
#endif
    if (old_mask_to_rt2501rate((uint16_t)m) != new_mask_to_rt2501rate((uint16_t)m)) bad++;
    if (old_mask_to_rt2501mask((uint16_t)m) != new_mask_to_rt2501mask((uint16_t)m)) bad++;
  }
  for (r = 0; r < 256; r++)
    if (old_rate_to_mask((uint8_t)r) != new_rate_to_mask((uint8_t)r)) bad++;
  if (unknown_old != unknown_new) bad++;
  /* The comparison is not two empty functions: twelve masks have a rate,
     and the 54 Mb/s mask is the driver's own constant. */
  if (known != 12 || new_mask_to_rate(IEEE80211_RATEMASK_54) != 108 ||
      new_mask_to_rt2501rate(IEEE80211_RATEMASK_11) != RT2501_RATE_11 ||
      new_mask_to_rt2501mask(IEEE80211_RATEMASK_11) != RT2501_RATEMASK_11) bad++;

#ifdef RATE_12_18
  if (fixed != 2) bad++;
#endif
  (void)fixed;
  if (bad) { printf("  FAIL  %u differences\n", bad); return 1; }
#ifdef RATE_12_18
  printf("  ok    12 and 18 Mb/s now RT2501_RATE_12/18 (were RATE_1); 65534 other masks, 256 rates, %u unknown-mask reports alike\n", unknown_new);
#else
  printf("  ok    65536 masks x 3 functions, 256 rates, %u unknown-mask reports: old and new alike\n", unknown_new);
#endif
  return 0;
}
