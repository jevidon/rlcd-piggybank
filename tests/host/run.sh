#!/bin/sh
# Host tests: builds the firmware's own config, source, btc, mempool and sync code on this computer, with small
# stand-ins for the ESP-IDF parts (tests/host/stub, host_stubs.c), and runs it against a stand-in mempool server.
# Nothing here talks to a real device or a real server.
#
#   tests/host/run.sh               build and run every test
#   tests/host/run.sh render DIR    also draw the faces into DIR (BMP and PNG files), check every drawing's layout
#                                   (no text off the screen or over anything else), and make contact sheets
#                                   of the price and battery choices in DIR/sheets (and of the states after a
#                                   start, DIR/sheets/starting.png)
#   SAN=1 tests/host/run.sh         the same, with address and undefined-behaviour checks
#   (tests/liquid/run.sh, the Liquid core's own tests, also runs on its own)
#   tests/host/run.sh emulator [PORT [SETTINGS.json]]
#                                   no tests: run the firmware's web server, settings, sync and faces here
#                                   (dashboard at http://127.0.0.1:PORT, default 18780), against the stand-in
#                                   mempool, optionally starting from stored settings such as fixtures/old-config.json
#
# Needs: a C compiler, libcurl (part of macOS), python3, and ESP-IDF in $IDF_PATH or ~/esp/esp-idf (for its
# cJSON and mbedtls sources). Builds into build/host.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
T=$ROOT/tests/host
IDF=${IDF_PATH:-$HOME/esp/esp-idf}
MBED=$IDF/components/mbedtls/mbedtls
CJSON=$IDF/components/json/cJSON
QR=$ROOT/managed_components/espressif__qrcode
OUT=$ROOT/build/host
mkdir -p "$OUT/mbed"

if [ ! -f "$OUT/libmbed.a" ]; then
    echo "building mbedtls for the host (once)"
    n=0
    for f in "$MBED"/library/*.c; do
        cc -O1 -w -I"$MBED/include" -I"$MBED/library" -c "$f" -o "$OUT/mbed/$(basename "$f" .c).o" &
        n=$((n + 1))
        if [ $((n % 8)) -eq 0 ]; then wait; fi
    done
    wait
    ar rcs "$OUT/libmbed.a" "$OUT"/mbed/*.o
fi

# secp256k1-zkp for the Liquid core (main/liquid.c), with the same modules and tables as the firmware
ZKP=$ROOT/components/secp256k1-zkp/upstream
ZDEF="-DENABLE_MODULE_ECDH=1 -DENABLE_MODULE_GENERATOR=1 -DENABLE_MODULE_RANGEPROOF=1 -DECMULT_WINDOW_SIZE=8 -DCOMB_BLOCKS=11 -DCOMB_TEETH=6"
if [ ! -f "$OUT/libzkp.a" ]; then
    for f in secp256k1 precomputed_ecmult precomputed_ecmult_gen; do cc -O2 -w $ZDEF -c "$ZKP/src/$f.c" -o "$OUT/zkp_$f.o"; done
    ar rcs "$OUT/libzkp.a" "$OUT"/zkp_*.o
fi

CFLAGS="-g -O0 -Wall -Wno-unused-function -Wno-unused-but-set-variable -I$T/stub -I$ROOT/main -I$CJSON -I$MBED/include -I$ZKP/include"
# SAN=1 adds AddressSanitizer and UndefinedBehaviorSanitizer
if [ -n "$SAN" ]; then CFLAGS="$CFLAGS -fsanitize=address,undefined -fno-omit-frame-pointer"; fi
FIRMWARE="$ROOT/main/util.c $ROOT/main/source.c $ROOT/main/btc.c $ROOT/main/liquid.c $ROOT/main/elements.c $ROOT/main/lsync.c $ROOT/main/config.c $ROOT/main/sync.c $ROOT/main/mempool.c $ROOT/main/power_policy.c $ROOT/main/power_json.c $CJSON/cJSON.c $T/host_stubs.c"
LIBS="$OUT/libzkp.a $OUT/libmbed.a -lcurl -lpthread"
# the panel: faces, drawing, QR codes, and the files the firmware embeds (fonts, dashboard)
python3 "$T/embed_files.py" "$OUT/embed.c" "$ROOT/main/fonts/bc-bold.ttf" "$ROOT/main/fonts/bc-semi.ttf" "$ROOT/main/fonts/mono-semi.ttf" \
    "$ROOT/main/www/index.html" "$ROOT/main/www/zones.json"
PANEL="$ROOT/main/faces.c $ROOT/main/gfx.c $QR/qrcodegen.c $QR/esp_qrcode_main.c $QR/esp_qrcode_wrapper.c $OUT/embed.c"

# the Liquid wallet the tests scan: real transactions blinded to a public test wallet
cc $CFLAGS -o "$OUT/make_liquid_fixture" "$T/make_liquid_fixture.c" $FIRMWARE $LIBS
"$OUT/make_liquid_fixture" "$OUT/liquid_fixture.json"

PORT=${MOCK_PORT:-18766}
EPORT=${ELEMENTS_PORT:-18767}
python3 "$T/mock_mempool.py" "$PORT" > "$OUT/mock_mempool.log" 2>&1 &
MOCK=$!
python3 "$T/mock_elements.py" "$OUT/liquid_fixture.json" "$EPORT" > "$OUT/mock_elements.log" 2>&1 &
EMOCK=$!
trap 'kill $MOCK $EMOCK 2>/dev/null' EXIT
sleep 0.8

if [ "$1" = "emulator" ]; then
    # The firmware's web server, settings, sync and faces on this computer, against the stand-in mempool.
    cc $CFLAGS -I"$QR/include" -I"$QR" -o "$OUT/emulator" "$T/emulator.c" "$ROOT/main/web.c" "$T/power_host.c" $PANEL $FIRMWARE $LIBS
    "$OUT/emulator" "${2:-18780}" "http://127.0.0.1:$PORT" $3   # Liquid node stand-in: http://127.0.0.1:$EPORT (user piggy, password liquid-secret)
    exit 0
fi

for t in test_detect test_config test_sync; do
    cc $CFLAGS -o "$OUT/$t" "$T/$t.c" $FIRMWARE $LIBS
done
fail=0
"$OUT/test_detect" || fail=1
"$OUT/test_config" "$T/fixtures" || fail=1
"$OUT/test_sync" "http://127.0.0.1:$PORT" || fail=1
# 0.5.0: the decisions about sleeping on battery, and what comes through a sleep (a reboot into a fresh process)
cc $CFLAGS -o "$OUT/test_power" "$T/test_power.c" "$ROOT/main/power_policy.c" -lm
"$OUT/test_power" || fail=1
cc $CFLAGS -I"$QR/include" -I"$QR" -o "$OUT/test_sleep" "$T/test_sleep.c" $PANEL $FIRMWARE $LIBS
mkdir -p "$OUT/sleep"
"$OUT/test_sleep" "http://127.0.0.1:$PORT" "$OUT/sleep" || fail=1
# 0.5.1: a refresh wake with one Liquid wallet whose node takes 3 s: not done until its result is in, and a wake
# cut short shows the wallet as not updated (SYNC_TEST_HOOKS: a call in the middle of reading the settings)
cc $CFLAGS -DSYNC_TEST_HOOKS -DGFX_RECORD -DHAVE_CYCLE_INFO -I"$QR/include" -I"$QR" -o "$OUT/test_refresh" "$T/test_refresh.c" $PANEL $FIRMWARE $LIBS
mkdir -p "$OUT/refresh"
"$OUT/test_refresh" "http://127.0.0.1:$PORT" "http://127.0.0.1:$EPORT" "$OUT/liquid_fixture.json" "$OUT/refresh" || fail=1
# shorter waits for "another scan is running on the node" than the device's 10 s / 5 min
cc $CFLAGS -DLSYNC_BUSY_POLL_MS=200 -DLSYNC_BUSY_WAIT_MS=3000 -o "$OUT/test_liquid_sync" "$T/test_liquid_sync.c" $FIRMWARE $LIBS
"$OUT/test_liquid_sync" "http://127.0.0.1:$PORT" "http://127.0.0.1:$EPORT" "$OUT/liquid_fixture.json" || fail=1
# the Liquid core's own tests (published vectors, real Liquid transactions, blinding round trip)
sh "$ROOT/tests/liquid/run.sh" > "$OUT/liquid_core.log" 2>&1 || { fail=1; tail -20 "$OUT/liquid_core.log"; }
grep -E "checks passed" "$OUT/liquid_core.log" | sed 's/^/liquid core: /'
if command -v node > /dev/null; then node "$ROOT/tests/page/detect.mjs" "$ROOT/main/www/index.html" || fail=1; else echo "node not found: skipping the dashboard's detection check"; fi

if [ "$1" = "render" ]; then
    DIR=${2:-$OUT/faces}
    mkdir -p "$DIR"
    # GFX_RECORD: the drawing code also lists what it drew, for the layout checks (host only)
    cc $CFLAGS -DGFX_RECORD -I"$QR/include" -I"$QR" -o "$OUT/render_faces" "$T/render_faces.c" $PANEL $FIRMWARE $LIBS
    "$OUT/render_faces" "$DIR" || fail=1
    for b in "$DIR"/*.bmp "$DIR"/sheets/*.bmp "$DIR"/v040/*.bmp "$DIR"/v052/*.bmp; do sips -s format png "$b" --out "${b%.bmp}.png" > /dev/null 2>&1 || true; done
    echo "faces drawn into $DIR"
fi

if [ $fail -ne 0 ]; then echo "SOME HOST TESTS FAILED"; exit 1; fi
echo "all host tests passed"
