/* Stand-in for FreeRTOS semaphores, for the PC tests only.
 * There is one thread in a test, so a take never waits: a take of a mutex that is already held
 * (and not recursive) answers pdFALSE at once, the way a real take answers after its timeout.
 * That makes a lock that was not given back show up as a failing test. */
#ifndef STUB_SEMPHR_H
#define STUB_SEMPHR_H
#include "FreeRTOS.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct stub_sem *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void);
void vSemaphoreDelete(SemaphoreHandle_t s);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t wait);
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t s);
/** Test control: the number of mutexes that are held right now. */
int stub_sem_held_count(void);
#ifdef __cplusplus
}
#endif
#endif
