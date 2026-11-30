// Host stand-in for the FreeRTOS pieces the firmware uses. Mutexes are real (pthreads), tasks are not started.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef void *SemaphoreHandle_t;
typedef void *TaskHandle_t;
#define portMAX_DELAY 0xffffffffu
#define portTICK_PERIOD_MS 1
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define pdPASS 1
#define pdTRUE 1
#define pdFALSE 0
