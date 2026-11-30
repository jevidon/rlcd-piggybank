idf_component_register(
    SRCS "main.c" "util.c" "source.c" "config.c" "st7305.c" "gfx.c" "faces.c" "btc.c" "liquid.c" "elements.c" "lsync.c" "mempool.c" "fx.c" "sync.c" "net.c" "web.c" "console.c" "power.c" "power_policy.c" "power_json.c"
    INCLUDE_DIRS "."
    EMBED_FILES "fonts/bc-bold.ttf" "fonts/bc-semi.ttf" "fonts/mono-semi.ttf" "www/index.html" "www/zones.json"
)
set_source_files_properties(gfx.c PROPERTIES COMPILE_FLAGS "-Wno-unused-function -Wno-maybe-uninitialized -Wno-unused-but-set-variable")
