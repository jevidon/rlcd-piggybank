# secp256k1-zkp (vendored)

- Source: https://github.com/BlockstreamResearch/secp256k1-zkp
- Commit: `8e1f96c20e16bf960be6caec7f3c94acb360cdf2` (2026-09-23, "Merge elementsproject/secp256k1-zkp#375").
  The project publishes no release tags. This is the commit that libwally-core `release_1.6.1`
  (2026-11-12) pins as its `src/secp256k1` submodule, so it is the code that the current libwally
  release ships.
- Fetched with `git clone --filter=blob:none` from the URL above on 2026-11-22, then
  `git archive 8e1f96c20e16bf960be6caec7f3c94acb360cdf2`. The sha256 of that tar stream is
  `0724e9c44d3deca2eb943808d527988bb396b4750f6b1fb5c77fd918e36a49e3`.
- Licence: MIT. See `upstream/COPYING`.

## What was removed

`upstream/` is that archive with unused parts deleted. No remaining file was edited. Deleted:

- Build systems, CI and tooling: `ci/ contrib/ sage/ examples/ doc/ tools/ cmake/ autotools-aux/ .github/`,
  `CMakeLists.txt CMakePresets.json Makefile.am configure.ac autogen.sh libsecp256k1.pc.in`,
  `CONTRIBUTING.md .gitattributes .gitignore`, `src/CMakeLists.txt`, `src/asm/`.
- Tests and benchmarks: `src/wycheproof/`, `src/tests.c src/tests_exhaustive.c src/bench*.c src/bench.h`,
  `src/ctime_tests.c src/unit_test.[ch] src/testrand*.h src/testutil.h src/tests_common.h`.
- Modules not compiled here: every directory under `src/modules/` except `ecdh/`, `generator/` and `rangeproof/`.
  The public headers in `include/` are all kept.

To check it against upstream:

    git clone https://github.com/BlockstreamResearch/secp256k1-zkp && cd secp256k1-zkp
    git checkout 8e1f96c20e16bf960be6caec7f3c94acb360cdf2
    diff -r . <this dir>/upstream    # reports only "Only in ." lines for the parts removed above

## Build settings

These are in `CMakeLists.txt`: `ENABLE_MODULE_ECDH`, `ENABLE_MODULE_GENERATOR`, `ENABLE_MODULE_RANGEPROOF`,
`ECMULT_WINDOW_SIZE=8` (the same as Blockstream Jade on the ESP32), and the default ecmult_gen table (11 x 6, 22 KB).
The 32-bit field and scalar code (`10x26`, `8x32`) is selected automatically on the Xtensa target.
