/*
 * nab_zero32 for the Wi-Fi-only target.
 *
 * apply-mods.py's shared_zero32 (2026-12-15) has ieee80211_sae_release read
 * its zeros from nab_tls.c's table. ./rabbit links ieee80211.c without
 * nab_tls.c, so the name needs a home there; weak, so that ./rabbit-vm,
 * which has nab_tls.c, keeps the real one. A tree without the step never
 * references it.
 */
#include <stdint.h>

__attribute__((weak)) const uint8_t nab_zero32[32] = {0};
