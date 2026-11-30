#pragma once
#include "freertos/FreeRTOS.h"
typedef enum { eNoAction, eSetBits, eIncrement, eSetValueWithOverwrite } eNotifyAction;
typedef void (*TaskFunction_t)(void *);
// Tasks are not started on the host: tests call the work functions themselves. A notification is kept in
// host_notify_bits (host_stubs.c) for whoever plays the task (the emulator's sync thread).
void host_task_notify(uint32_t bits);
static inline BaseType_t xTaskCreatePinnedToCore(TaskFunction_t f, const char *n, uint32_t st, void *a, int p, TaskHandle_t *h, int core)
{ (void)f; (void)n; (void)st; (void)a; (void)p; (void)core; if (h) *h = (TaskHandle_t)1; return pdPASS; }
static inline BaseType_t xTaskCreate(TaskFunction_t f, const char *n, uint32_t st, void *a, int p, TaskHandle_t *h)
{ (void)f; (void)n; (void)st; (void)a; (void)p; if (h) *h = (TaskHandle_t)1; return pdPASS; }
static inline BaseType_t xTaskNotify(TaskHandle_t t, uint32_t v, eNotifyAction a) { (void)t; (void)a; host_task_notify(v); return pdPASS; }
static inline void xTaskNotifyGive(TaskHandle_t t) { (void)t; }
static inline BaseType_t xTaskNotifyWait(uint32_t a, uint32_t b, uint32_t *v, TickType_t t) { (void)a; (void)b; (void)t; if (v) *v = 0; return pdFALSE; }
static inline uint32_t ulTaskNotifyTake(BaseType_t c, TickType_t t) { (void)c; (void)t; return 0; }
void vTaskDelay(TickType_t t);                       // sleeps (host_stubs.c)
static inline unsigned uxTaskGetStackHighWaterMark(TaskHandle_t t) { (void)t; return 0; }
