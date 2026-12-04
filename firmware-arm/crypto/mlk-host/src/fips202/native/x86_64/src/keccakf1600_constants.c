/* Empty on purpose. nab_mlkem.c hands mlkem-native its own Keccak through
 * the FIPS 202 backend hook; on an x86-64 host (tests/Makefile kx-pq, the
 * emulator) mlkem_native.c then includes this x86 file, which the vendored
 * tree leaves out. Builds for the rabbit never look here. */
