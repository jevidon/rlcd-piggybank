// Tiny test helpers shared by the host tests.
#pragma once
#include <stdio.h>
#include <string.h>
static int g_pass, g_fail;
#define CHECK(name, cond, ...) do { \
    if (cond) { g_pass++; printf("PASS %s\n", name); } \
    else { g_fail++; printf("FAIL %s: ", name); printf(__VA_ARGS__); printf("  (%s:%d)\n", __FILE__, __LINE__); } \
} while (0)
#define SUMMARY(what) (printf("%s: %d passed, %d failed\n", what, g_pass, g_fail), g_fail ? 1 : 0)
