#pragma once
#include <stdio.h>
extern int host_verbose;
#define ESP_LOGI(tag, ...) do { if (host_verbose) { fprintf(stderr, "I %s: ", tag); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)
#define ESP_LOGW(tag, ...) do { fprintf(stderr, "W %s: ", tag); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)
#define ESP_LOGE(tag, ...) do { fprintf(stderr, "E %s: ", tag); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)
#define ESP_LOGD(...) ((void)0)
#define ESP_LOGV(...) ((void)0)
