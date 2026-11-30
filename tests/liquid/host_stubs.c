// Host stand-ins for the two util.c functions that btc.c and liquid.c use.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "util.h"

int g_log_quiet;

void pb_log(const char *fmt, ...)
{
    if (g_log_quiet) return;
    va_list ap;
    va_start(ap, fmt);
    printf("    [pb_log] ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

void strlcpy_safe(char *dst, const char *src, size_t n)
{
    if (!n) return;
    size_t l = strlen(src);
    if (l >= n) l = n - 1;
    memcpy(dst, src, l);
    dst[l] = 0;
}
