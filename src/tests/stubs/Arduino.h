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

#include <time.h>
#ifdef _WIN32
/* MinGW has no localtime_r; the firmware uses it (POSIX). */
static inline struct tm *localtime_r(const time_t *t, struct tm *out)
{
    return (localtime_s(out, t) == 0) ? out : NULL;
}
#endif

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
    const char *getChipModel() { return "ESP32-S2-stub"; }
    uint32_t getCpuFreqMHz() { return 240; }
    uint32_t getFlashChipSize() { return 4u * 1024u * 1024u; }
    uint32_t getFlashChipSpeed() { return 80000000u; }
    uint32_t getHeapSize() { return 300000u; }
    uint32_t getFreeHeap() { return 123456u; }
    uint32_t getMinFreeHeap() { return 100000u; }
    uint32_t getPsramSize() { return 2u * 1024u * 1024u; }
    uint32_t getFreePsram() { return 2000000u; }
    int restarts = 0;                          /* a test reads this: how often ESP.restart() ran */
    void restart() { restarts++; }             /* the real one does not return; a test goes on */
};
extern EspClass ESP;

/* The USB serial port: Serial is a USBCDC on these boards (CDC on boot). Its behaviour is in
 * usb_stubs.cpp; only the tests that use the port link it. */
#include "USBCDC.h"
#endif
