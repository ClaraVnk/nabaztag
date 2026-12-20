/* Host check of crypto/nab_slh.c against OpenSSL 3.5's SLH-DSA-SHAKE-128s:
 *   test_slh_verify <pk 32 B> <msg> <sig 7856 B>   -> exit 0 if valid
 * tests/slh-verify.sh makes the keys and signatures with openssl and runs
 * it on good and tampered inputs. The Keccak permutation is the
 * firmware's own, lifted out of crypto/nab_mlkem.c by that script. */
#include <stdio.h>
#include <stdlib.h>
#include "nab_slh.h"

static unsigned char *slurp(const char *path, size_t *len)
{
  FILE *f = fopen(path, "rb");
  if (!f) { perror(path); exit(2); }
  fseek(f, 0, SEEK_END); *len = (size_t)ftell(f); rewind(f);
  unsigned char *b = malloc(*len ? *len : 1);
  if (fread(b, 1, *len, f) != *len) { perror(path); exit(2); }
  fclose(f);
  return b;
}

void nab_verify_tick(void) {}

int main(int argc, char **argv)
{
  size_t pl, ml, sl;
  if (argc != 4) { fprintf(stderr, "usage: %s pk msg sig\n", argv[0]); return 2; }
  unsigned char *pk = slurp(argv[1], &pl), *m = slurp(argv[2], &ml), *s = slurp(argv[3], &sl);
  if (pl != NAB_SLH_PK_LEN || sl != NAB_SLH_SIG_LEN) { fprintf(stderr, "bad sizes %zu %zu\n", pl, sl); return 2; }
  int ok = nab_slh_verify(m, ml, s, pk);
  printf("%s\n", ok ? "valid" : "invalid");
  return ok ? 0 : 1;
}
