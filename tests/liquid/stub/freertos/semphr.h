#pragma once
#define xSemaphoreCreateMutex() ((void *)1)
#define xSemaphoreTake(a, b) ((void)(a), 1)
#define xSemaphoreGive(a) ((void)(a))
