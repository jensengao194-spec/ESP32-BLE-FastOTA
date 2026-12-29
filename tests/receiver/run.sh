#!/bin/sh
# Native ASan and UBSan. Production GATT state machine, mocked IDF and flash.
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
fw="$here/../../firmware/components/fastota"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/fastota-tests.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
libs=
preerase=
if [ "${TEST_PREERASE_ALL:-0}" = 1 ]; then preerase=-DCONFIG_FASTOTA_PREERASE_ALL; fi
flash_flag=
if [ "${TEST_SUSPEND:-0}" = 1 ]; then flash_flag=-DCONFIG_SPI_FLASH_AUTO_SUSPEND; fi
if [ "${TEST_RV_BULK:-0}" = 1 ]; then
    export TEST_MTU=498
    flash_flag="-DCONFIG_SPI_FLASH_AUTO_SUSPEND -DCONFIG_FASTOTA_RV_BULK"
    "${CC:-cc}" -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
        -I"$fw" "$here/test_bulk.c" -o "$tmp/policy"
    "$tmp/policy"
    "${CC:-cc}" -std=c11 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
        "$here/test_grouped_checksum.c" -o "$tmp/grouped"
    "$tmp/grouped"
fi
if [ "$(uname -s)" != Darwin ]; then libs=-lcrypto; fi
"${CC:-cc}" -std=c11 $preerase -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
    -DFASTOTA_HOST_TEST -I"$here" -I"$fw/include" "$here/test_watchdog.c" $libs -o "$tmp/test_watchdog"
"$tmp/test_watchdog"
"${CC:-cc}" -std=c11 $preerase -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer \
    -DCONFIG_BT_NIMBLE_ATT_PREFERRED_MTU="${TEST_MTU:-247}" \
    -DFASTOTA_HOST_TEST -DCONFIG_FASTOTA_BATCH_ACK $flash_flag -DCONFIG_FASTOTA_XZ -DXZ_DEC_PREALLOC -I"$here" -I"$fw/include" \
    "$fw/fastota.c" "$fw/xz/xz_dec_lzma2.c" "$fw/xz/xz_dec_stream.c" "$fw/xz/xz_crc32.c" \
    "$here/test_ota.c" $libs -lz -o "$tmp/test_ota"
"$tmp/test_ota" 0 240 "${1:-}"
"$tmp/test_ota" 1 16 "${1:-}"
"$tmp/test_ota" 0 1
"$tmp/test_ota" 1 113
TEST_GUARD=1 "$tmp/test_ota" 0 113
TEST_GUARD=1 "$tmp/test_ota" 1 113
TEST_GUARD=1 TEST_REVOKE=1 "$tmp/test_ota" 0 113
TEST_GUARD=1 TEST_REVOKE=1 "$tmp/test_ota" 1 113
for mode in TEST_ZL01 TEST_DP01; do
    env "$mode=1" "$tmp/test_ota" 0 240 "${1:-}"
    env "$mode=1" "$tmp/test_ota" 1 16 "${1:-}"
    env "$mode=1" "$tmp/test_ota" 1 113
    env "$mode=1" "$tmp/test_ota" 0 1
done
TEST_FT01=1 "$tmp/test_ota" 1 113
TEST_ACK_BATCH=1 "$tmp/test_ota" 0 113
if [ "${TEST_MTU:-247}" = 498 ]; then TEST_WIDE_ACK=1 "$tmp/test_ota" 0 113; fi
TEST_MBUF_CHAIN=1 "$tmp/test_ota" 0 240
TEST_NO_MAP=1 TEST_MBUF_CHAIN=1 "$tmp/test_ota" 1 240
TEST_MBUF_CHAIN=1 TEST_FT01=1 "$tmp/test_ota" 0 113
TEST_MBUF_CHAIN=1 TEST_FT01=1 TEST_BURST=1 "$tmp/test_ota" 1 113
TEST_MBUF_CHAIN=1 TEST_FT01=1 TEST_BURST=1 TEST_SMALL_HEAP=1 "$tmp/test_ota" 0 113
TEST_MBUF_CHAIN=1 TEST_ZL01=1 "$tmp/test_ota" 1 113
python3 "$here/vectors.py" "$tmp/test_ota" "$tmp" "${1:-}"

if [ "${TEST_MTU:-247}" = 247 ] && [ "${TEST_SMALL_HEAP:-0}" = 0 ]; then
"${CC:-cc}" -std=c11 $preerase -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer \
    -DCONFIG_BT_NIMBLE_ATT_PREFERRED_MTU="${TEST_MTU:-247}" \
    -DCONFIG_FASTOTA_SIGNED_ENTRY -DCONFIG_FASTOTA_REQUIRE_GUARD -DFASTOTA_HOST_TEST -DCONFIG_FASTOTA_BATCH_ACK $flash_flag -DCONFIG_FASTOTA_XZ -DXZ_DEC_PREALLOC -I"$here" -I"$fw/include" \
    "$here/signed_receiver.c" "$fw/xz/xz_dec_lzma2.c" "$fw/xz/xz_dec_stream.c" "$fw/xz/xz_crc32.c" \
    "$here/test_ota.c" $libs -lz -o "$tmp/signed"
    TEST_MISSING_GUARD=1 "$tmp/signed" 0 113
    for scenario in valid bad-signature wrong-image expired replay reorder timeout disconnect slot guard-entry guard-install guard-reset late-drop stale \
                    cancel-header slow-guard revoke-entry revoke-grant; do
        SG_CASE="$scenario" "$tmp/signed" 0 113
    done
fi
