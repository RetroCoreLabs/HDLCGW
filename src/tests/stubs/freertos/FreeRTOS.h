/* Stand-in for FreeRTOS.h, for the PC tests only. */
#ifndef STUB_FREERTOS_H
#define STUB_FREERTOS_H
#include <stdint.h>
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef struct { int unused; } portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED {0}
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xFFFFFFFFu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
/* Task listing (the TASK command). stubs.cpp answers with a fixed list of two tasks. */
typedef unsigned UBaseType_t;
typedef uint32_t configRUN_TIME_COUNTER_TYPE;
typedef struct
{
    const char *pcTaskName;
    int eCurrentState;
    UBaseType_t uxCurrentPriority;
    uint32_t usStackHighWaterMark;
    UBaseType_t xTaskNumber;
    configRUN_TIME_COUNTER_TYPE ulRunTimeCounter;
} TaskStatus_t;
#define tskKERNEL_VERSION_NUMBER "V0.0-stub"
#ifdef __cplusplus
extern "C" {
#endif
UBaseType_t uxTaskGetNumberOfTasks(void);
#ifdef __cplusplus
extern UBaseType_t stub_task_count;   /* test control: what uxTaskGetNumberOfTasks() answers */
#endif
UBaseType_t uxTaskGetSystemState(TaskStatus_t *out, UBaseType_t cap, configRUN_TIME_COUNTER_TYPE *total);
#ifdef __cplusplus
}
#endif
#endif
