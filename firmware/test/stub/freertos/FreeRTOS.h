#pragma once
#include <stdint.h>
typedef void* QueueHandle_t; typedef void* SemaphoreHandle_t; typedef void* EventGroupHandle_t; typedef void* TaskHandle_t;
typedef int BaseType_t; typedef unsigned UBaseType_t; typedef uint32_t TickType_t;
#define pdTRUE 1
static inline int xQueueSend(void*q,const void*p,int t){(void)q;(void)p;(void)t;return 1;}
