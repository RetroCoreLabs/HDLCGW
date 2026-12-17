/* Stand-in for esp_heap_caps.h, for the PC tests only: every capability is the PC heap.
 * Each block gets 16 guard bytes after it. stub_heap_guards_ok() says whether any block's guard
 * was written over, so a test finds a write past the end by one byte that the PC would not
 * notice and the chip would (a crash or a damaged neighbour). */
#ifndef STUB_ESP_HEAP_CAPS_H
#define STUB_ESP_HEAP_CAPS_H
#include <stdbool.h>
#include <stddef.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_INTERNAL 2
#define MALLOC_CAP_8BIT 4
#ifdef __cplusplus
extern "C" {
#endif
void *heap_caps_calloc(size_t n, size_t size, unsigned caps);
void *heap_caps_malloc(size_t size, unsigned caps);
void heap_caps_free(void *p);
/** Test control: true when no block's guard bytes were changed. */
bool stub_heap_guards_ok(void);
#ifdef __cplusplus
}
#endif
#endif
