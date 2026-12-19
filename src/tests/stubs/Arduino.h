/* Stand-in for the Arduino core header, for the PC tests only.
 * Gives the firmware files the few Arduino calls they use. The clock is set by the test, so
 * a test controls time instead of waiting for it. */
#ifndef STUB_ARDUINO_H
#define STUB_ARDUINO_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

unsigned long millis(void);
void delay(unsigned long ms);

/** Test control: set the value millis() returns. */
void stub_set_millis(unsigned long now);

/* The ESP object: only what the firmware files call. */
/* The chip: a test may define SOC_CPU_CORES_NUM before including to pick 1 or 2 cores. */
#ifndef SOC_CPU_CORES_NUM
#define SOC_CPU_CORES_NUM 2
#endif

struct EspClass
{
    const char *getSdkVersion() { return "stub-idf"; }
};
extern EspClass ESP;
#endif
