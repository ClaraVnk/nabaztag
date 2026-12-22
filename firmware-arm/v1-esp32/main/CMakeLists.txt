# The hybrid signature's code (sig.c): TweetNaCl as the v2's firmware has
# it, mldsa-native as the Karotz client's (verification only, ML-DSA-65).
# The adoption key (kx.c): X25519 from the same TweetNaCl, ML-KEM-768 from
# mlkem-native as the Karotz client's and Naboot's.
# KX_PROOF: QEMU's Ethernet in place of the Wi-Fi (proof_net.c).
if(KX_PROOF)
  set(NET "proof_net.c")
else()
  set(NET "wifi.c")
endif()
idf_component_register(SRCS "main.c" "link.c" "${NET}" "conn.c" "portal.c" "ota.c" "sig.c" "kx.c" "psk.c" "push.c"
                            "../../upstream/tweetnacl/tweetnacl.c"
                            "../../vendor/mldsa-native/mldsa_native.c"
                            "../../vendor/mlkem-native/mlkem_native.c"
                       INCLUDE_DIRS "." "../../upstream/tweetnacl" "../../vendor/mldsa-native"
                                    "../../vendor/mlkem-native")
if(NOT BRIDGE_PUBKEY_H)
  set(BRIDGE_PUBKEY_H "${CMAKE_CURRENT_LIST_DIR}/../../keys/bridge_pubkey.h")
endif()
target_compile_definitions(${COMPONENT_LIB} PRIVATE BRIDGE_PUBKEY_H="${BRIDGE_PUBKEY_H}")
# TweetNaCl's 2014 C, as it is
set_source_files_properties("../../upstream/tweetnacl/tweetnacl.c" PROPERTIES COMPILE_OPTIONS "-Wno-error;-w")
