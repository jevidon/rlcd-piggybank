#pragma once
// Host stand-in: tasks created "with caps" really run, as threads (the Liquid scan task and unblind worker).
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
BaseType_t xTaskCreatePinnedToCoreWithCaps(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, int prio,
                                           TaskHandle_t *h, int core, uint32_t caps);
static inline BaseType_t xTaskCreateWithCaps(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, int prio, TaskHandle_t *h, uint32_t caps)
{ return xTaskCreatePinnedToCoreWithCaps(fn, name, stack, arg, prio, h, 0, caps); }
static inline void vTaskDeleteWithCaps(TaskHandle_t t) { (void)t; }
