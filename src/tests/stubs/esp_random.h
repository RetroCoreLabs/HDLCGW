/* Stand-in for esp_random.h, for the PC tests only. The bytes come from a fixed-seed
 * generator so a test run is the same every time. */
#ifndef STUB_ESP_RANDOM_H
#define STUB_ESP_RANDOM_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void esp_fill_random(void *buf, size_t len);
#ifdef __cplusplus
}
#endif
#endif
