#pragma once
#include "freertos/FreeRTOS.h"
SemaphoreHandle_t host_mutex_create(void);
void host_mutex_take(SemaphoreHandle_t m);
void host_mutex_give(SemaphoreHandle_t m);
#define xSemaphoreCreateMutex() host_mutex_create()
#define xSemaphoreTake(m, t) (host_mutex_take(m), 1)
#define xSemaphoreGive(m) host_mutex_give(m)
