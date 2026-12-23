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
idf_component_register(SRCS "main.c" "link.c" "${NET}" "settings.c" "conn.c" "portal.c" "ota.c" "sig.c" "kx.c" "psk.c" "push.c" "mdns.c" "upd.c"
                            "../../upstream/tweetnacl/tweetnacl.c"
                            "../../vendor/mldsa-native/mldsa_native.c"
                            "../../vendor/mlkem-native/mlkem_native.c"
                       INCLUDE_DIRS "." "../../upstream/tweetnacl" "../../vendor/mldsa-native"
                                    "../../vendor/mlkem-native" "${CMAKE_CURRENT_BINARY_DIR}"
                       # conn.c's proxy tunnel: a handshake on a socket already open
                       PRIV_INCLUDE_DIRS "$ENV{IDF_PATH}/components/esp-tls/private_include")
# The page's style sheets are Naboot's own (../pages), taken at build time.
set(PAGES "${CMAKE_CURRENT_LIST_DIR}/../../pages")
execute_process(COMMAND python3 "${CMAKE_CURRENT_LIST_DIR}/../tools/mkstyle.py" "${PAGES}"
                        "${CMAKE_CURRENT_BINARY_DIR}/naboot_style.h" RESULT_VARIABLE STYLE_RC)
if(STYLE_RC)
  message(FATAL_ERROR "tools/mkstyle.py failed")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PAGES}/page_a.html" "${PAGES}/page_u.html"
             "${PAGES}/page_done.html" "${PAGES}/page_error.html" "${CMAKE_CURRENT_LIST_DIR}/../tools/mkstyle.py")
if(NOT BRIDGE_PUBKEY_H)
  set(BRIDGE_PUBKEY_H "${CMAKE_CURRENT_LIST_DIR}/../../keys/bridge_pubkey.h")
endif()
target_compile_definitions(${COMPONENT_LIB} PRIVATE BRIDGE_PUBKEY_H="${BRIDGE_PUBKEY_H}")
# The PIC's images have keys of their own (sig.c). Without them the bridge
# is built to refuse every PIC image.
if(NOT REBORN_PUBKEY_H AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../keys/reborn_pubkey.h")
  set(REBORN_PUBKEY_H "${CMAKE_CURRENT_LIST_DIR}/../../keys/reborn_pubkey.h")
endif()
if(REBORN_PUBKEY_H)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE REBORN_PUBKEY_H="${REBORN_PUBKEY_H}")
endif()
# TweetNaCl's 2014 C, as it is
set_source_files_properties("../../upstream/tweetnacl/tweetnacl.c" PROPERTIES COMPILE_OPTIONS "-Wno-error;-w")
