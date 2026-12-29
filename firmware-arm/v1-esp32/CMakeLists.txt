# The v1's Wi-Fi bridge (README.md). Built in the container:
#   ./build.sh
#   ./build.sh --bench HOST:PORT   the bench image (README.md, "On the bench")
cmake_minimum_required(VERSION 3.16)
# BENCH: the line on the USB port instead of GPIO6/7, every connection to
# HOST:PORT (the bench's warren), the console off (it shares the port).
if(BENCH_HOST)
  set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;sdkconfig.bench")
  add_compile_definitions(BENCH=1 BENCH_HOST="${BENCH_HOST}" BENCH_PORT=${BENCH_PORT})
endif()
# OTA_PROOF: the proof's build (tools/bridge-sign-proof.sh): no Wi-Fi, an
# image taken from UART1 through ota.c, the console on UART0 for QEMU.
if(OTA_PROOF)
  set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;sdkconfig.proof")
  add_compile_definitions(OTA_PROOF=1 PROOF_TAG="${PROOF_TAG}")
endif()
# KX_PROOF: the adoption key's proof (../emulator/tools/v1-reborn-kx-proof.sh):
# QEMU's Ethernet for the Wi-Fi, the console on UART0, the proof's warren
# on ports of its own.
if(KX_PROOF)
  set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;sdkconfig.proof;sdkconfig.kxproof")
  add_compile_definitions(KX_PROOF=1 PROOF_HTTP_PORT=${PROOF_HTTP_PORT} PROOF_PSK_PORT=${PROOF_PSK_PORT})
  # the update's proof (v1-bridge-update-proof.sh): the same code under another version
  if(PROOF_VERSION)
    add_compile_definitions(BRIDGE_VERSION="${PROOF_VERSION}")
  endif()
  # QEMU's user network carries nothing to a multicast group: in this build
  # the mDNS group is the machine QEMU runs on, for lwIP's question for a
  # .local name (here) and for the bridge's own name (main/mdns.c).
  add_compile_definitions("DNS_MQUERY_IPV4_GROUP_INIT=IPADDR4_INIT_BYTES(10,0,2,2)")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(v1-bridge)
