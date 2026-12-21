# The hybrid signature's code (sig.c): TweetNaCl as the v2's firmware has
# it, mldsa-native as the Karotz client's (verification only, ML-DSA-65).
idf_component_register(SRCS "main.c" "link.c" "wifi.c" "conn.c" "portal.c" "ota.c" "sig.c" "push.c"
                            "../../upstream/tweetnacl/tweetnacl.c"
                            "../../vendor/mldsa-native/mldsa_native.c"
                       INCLUDE_DIRS "." "../../upstream/tweetnacl" "../../vendor/mldsa-native")
if(NOT BRIDGE_PUBKEY_H)
  set(BRIDGE_PUBKEY_H "${CMAKE_CURRENT_LIST_DIR}/../../keys/bridge_pubkey.h")
endif()
target_compile_definitions(${COMPONENT_LIB} PRIVATE BRIDGE_PUBKEY_H="${BRIDGE_PUBKEY_H}")
# TweetNaCl's 2014 C, as it is
set_source_files_properties("../../upstream/tweetnacl/tweetnacl.c" PROPERTIES COMPILE_OPTIONS "-Wno-error;-w")
