#pragma once
#include "FreeRTOS.h"
struct FakeMutex;
using SemaphoreHandle_t = FakeMutex*;
SemaphoreHandle_t xSemaphoreCreateMutex();
int xSemaphoreTake(SemaphoreHandle_t, uint32_t);
void xSemaphoreGive(SemaphoreHandle_t);
void vSemaphoreDelete(SemaphoreHandle_t);
