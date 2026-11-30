# secp256k1-zkp, vendored for Liquid unblinding (main/liquid.c). See UPSTREAM.md for where it came from.
# Only the modules liquid.c needs are compiled in: ECDH, generator (asset generators and Pedersen
# commitments) and rangeproof (rewind). The library sources under upstream/ are not modified.
idf_component_register(
    SRCS "upstream/src/secp256k1.c"
         "upstream/src/precomputed_ecmult.c"
         "upstream/src/precomputed_ecmult_gen.c"
    INCLUDE_DIRS "upstream/include"
    PRIV_INCLUDE_DIRS "upstream/src" "upstream")

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    ENABLE_MODULE_ECDH=1
    ENABLE_MODULE_GENERATOR=1
    ENABLE_MODULE_RANGEPROOF=1
    # Table sizes as Blockstream Jade uses on the ESP32: an 8-bit window keeps the a*P+b*G tables at
    # 2 x 4 KB instead of 2 x 512 KB. The generator-multiplication table stays at the library default
    # (COMB_BLOCKS=11, COMB_TEETH=6, 22 KB). Both tables are const and live in flash.
    ECMULT_WINDOW_SIZE=8
    COMB_BLOCKS=11
    COMB_TEETH=6)

# Upstream code is warning-clean under its own flags; these silence ESP-IDF's extra warnings only.
target_compile_options(${COMPONENT_LIB} PRIVATE
    -Wno-unused-function -Wno-nonnull-compare -Wno-type-limits)
