#!/bin/sh
# Host tests for main/liquid.c: tests/liquid/run.sh (from any directory).
# Builds mbedTLS from the copy inside ESP-IDF (once), secp256k1-zkp from components/, and the test twice:
# with AddressSanitizer + UndefinedBehaviorSanitizer for the checks, and plain -O2 for time and stack.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
OUT=$ROOT/build/liquid   # build output stays out of the source tree
IDF=${IDF_PATH:-$HOME/esp/esp-idf}
MBED=$IDF/components/mbedtls/mbedtls
ZKP=$ROOT/components/secp256k1-zkp/upstream
CC=${CC:-cc}
ZDEF="-DENABLE_MODULE_ECDH=1 -DENABLE_MODULE_GENERATOR=1 -DENABLE_MODULE_RANGEPROOF=1 -DECMULT_WINDOW_SIZE=8 -DCOMB_BLOCKS=11 -DCOMB_TEETH=6"
SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"
mkdir -p "$OUT/mbedtls"

if [ ! -f "$OUT/libmbedcrypto.a" ]; then
    echo "building mbedTLS for the host (once)..."
    export CC MBED OUT
    ls "$MBED"/library/*.c | xargs -n 1 -P 8 sh -c '$CC -O2 -w -I"$MBED/include" -I"$MBED/library" -c "$0" -o "$OUT/mbedtls/$(basename "$0" .c).o"'
    ar rcs "$OUT/libmbedcrypto.a" "$OUT"/mbedtls/*.o
fi

python3 -I "$HERE/ref_vectors.py" > "$OUT/ref_vectors.h"
python3 -I "$HERE/json_to_exp.py" "$HERE/data" "$OUT"
if ! python3 -I "$HERE/gen_vectors.py" | cmp -s - "$ROOT/main/liquid_vectors.h"; then
    echo "main/liquid_vectors.h does not match tests/liquid/gen_vectors.py"; exit 1
fi

INC="-I$HERE/stub -I$ROOT/main -I$ZKP/include -I$OUT -I$MBED/include"
for v in asan plain; do
    if [ $v = asan ]; then F="-O1 -g $SAN"; else F="-O2 -g"; fi
    $CC $F $ZDEF -w -c "$ZKP/src/secp256k1.c" -o "$OUT/secp256k1.$v.o"
    $CC $F $ZDEF -w -c "$ZKP/src/precomputed_ecmult.c" -o "$OUT/pre1.$v.o"
    $CC $F $ZDEF -w -c "$ZKP/src/precomputed_ecmult_gen.c" -o "$OUT/pre2.$v.o"
    $CC $F -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers $INC -c "$ROOT/main/btc.c" -o "$OUT/btc.$v.o"
    $CC $F -Wall -Wno-unused-parameter $INC -c "$HERE/host_stubs.c" -o "$OUT/stubs.$v.o"
    $CC $F -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers $INC -c "$HERE/test_liquid.c" -o "$OUT/test.$v.o"
    $CC $F -o "$OUT/test_liquid_$v" "$OUT"/test.$v.o "$OUT"/btc.$v.o "$OUT"/stubs.$v.o "$OUT"/secp256k1.$v.o "$OUT"/pre1.$v.o "$OUT"/pre2.$v.o "$OUT/libmbedcrypto.a" -lpthread
done

echo "=== checks (AddressSanitizer + UBSan build)"
"$OUT/test_liquid_asan" "$HERE/data" "$OUT"
echo "=== cost (plain -O2 build)"
"$OUT/test_liquid_plain" "$HERE/data" "$OUT" cost
