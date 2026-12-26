/**************************************************************************
** CONSOLE_OUT - the one place text for the host leaves the firmware     **
**                                                                       **
** See console_out.h for the design. One copy for both firmwares.        **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#include "console_out.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <Arduino.h>
#include <esp_heap_caps.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "libhdlc/byte_frame.h"
#include "libhdlc/ring_buffer.h"

#include "board.h"
#include "usb_tx_task.h"

uint8_t g_console_out_log_level = CONTROL_FRAME_LOG_OFF;
uint16_t g_console_out_stat_period_ms = 0;

/* True once the program on the USB port has sent HELLO, cleared when it
 * closes the port. Until then no EVENT frame is sent. A plain program
 * (RetroCore, nd100x) takes every flagged frame on the port as line
 * traffic: a "line receive idle" event, a complete 0x7E-flagged frame to
 * address 0xFE, reached SINTRAN on D102 as an HDLC frame and its link went
 * silent (bench 2026-11-16, D102 line trace). Ronny chose this fix. */
static volatile bool g_host_said_hello = false;

/* The reply being collected. Only console_task writes replies (commands run
 * there), so one set of state is enough. */
static bool g_in_reply = false;
static uint8_t g_reply_id = 0;
static uint8_t g_chunk_counter = 0;
/* PSRAM, allocated at init: internal RAM that the WiFi radio can send from is
 * scarce (docs/MEMORY-MAP.md, BUGS.md B2). */
static uint8_t *g_chunk = NULL;   /* CONSOLE_OUT_CHUNK bytes */
static int g_chunk_len = 0;

static console_out_stats g_stats;

/* Scratch for building and stuffing one frame. Too much for the stack of a
 * 4 KB line task that wants to log an error, so static and guarded; any task
 * may call console_out_send_frame(). Sized for the longest frame this module
 * sends (a full reply chunk), not for BYTE_FRAME_MAX: static RAM is tight on
 * this chip (the first build with 1 KB + 2 KB here overflowed the data
 * region by 1232 bytes, 2026-11-08).
 * In XMSGGW the node task logs from inside libxmsg through this too. */
#define CONSOLE_OUT_MAX_FRAME (CONSOLE_OUT_CHUNK + CONTROL_FRAME_OVERHEAD)
static SemaphoreHandle_t g_frame_mutex = NULL;
static uint8_t *g_frame = NULL;     /* CONSOLE_OUT_MAX_FRAME bytes, PSRAM */
static uint8_t *g_stuffed = NULL;   /* 2 + 2 * CONSOLE_OUT_MAX_FRAME bytes, PSRAM */

/* PSRAM first; internal only on a board without it. */
static uint8_t *alloc_buffer(size_t size)
{
    uint8_t *p = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM);

    return (p != NULL) ? p : (uint8_t *)malloc(size);
}

/* Text written in DEBUG mode by more than one task (console replies, log
 * lines and events from the line, node and WiFi tasks) is kept whole by this
 * lock. */
static SemaphoreHandle_t g_text_mutex = NULL;

void console_out_init(void)
{
    g_console_out_log_level = CONTROL_FRAME_LOG_OFF;
    g_console_out_stat_period_ms = 0;
    g_host_said_hello = false;
    g_in_reply = false;
    g_chunk_len = 0;
    memset(&g_stats, 0, sizeof(g_stats));
    if (g_chunk == NULL)
    {
        g_chunk = alloc_buffer(CONSOLE_OUT_CHUNK);
        g_frame = alloc_buffer(CONSOLE_OUT_MAX_FRAME);
        g_stuffed = alloc_buffer(2 + 2 * CONSOLE_OUT_MAX_FRAME);
    }
    /* No mutex without the buffers: send_frame then drops every frame. */
    if (g_frame_mutex == NULL && g_chunk != NULL && g_frame != NULL && g_stuffed != NULL)
    {
        g_frame_mutex = xSemaphoreCreateMutex();
    }
    if (g_text_mutex == NULL)
    {
        g_text_mutex = xSemaphoreCreateMutex();
    }
}

/**
 * @brief Write text straight to the USB port, in one piece.
 * @param[in] s  Bytes.
 * @param[in] n  Number of bytes.
 */
static void console_out_serial(const char *s, int n)
{
    bool locked = (g_text_mutex != NULL
                   && xSemaphoreTake(g_text_mutex, pdMS_TO_TICKS(50)) == pdTRUE);
    Serial.write((const uint8_t *)s, (size_t)n);
    if (locked)
    {
        xSemaphoreGive(g_text_mutex);
    }
}

bool console_out_send_frame(uint8_t type, uint8_t id, uint8_t flags, const uint8_t *payload,
                            int payload_len)
{
    bool ok;
    int n;

    if (payload_len > CONSOLE_OUT_CHUNK)
    {
        g_stats.dropped++;
        return false;
    }
    if (g_frame_mutex == NULL || xSemaphoreTake(g_frame_mutex, pdMS_TO_TICKS(10)) != pdTRUE)
    {
        g_stats.dropped++;
        return false;
    }
    n = control_frame_build(type, id, flags, payload, payload_len, g_frame);
    if (n < 0)
    {
        ok = false;
    }
    else
    {
        n = byte_frame_encode(g_frame, n, g_stuffed);
        ok = usb_tx_task_push(g_stuffed, n);
    }
    xSemaphoreGive(g_frame_mutex);
    if (!ok)
    {
        g_stats.dropped++;
    }
    return ok;
}

/**
 * @brief Send the collected chunk as one REPLY frame and empty it.
 * @param[in] last   Set the LAST flag.
 * @param[in] error  Set the ERROR flag.
 */
static void console_out_send_chunk(bool last, bool error)
{
    uint8_t flags = (uint8_t)(g_chunk_counter << CONTROL_FRAME_CHUNK_SHIFT);

    if (last)
    {
        flags |= CONTROL_FRAME_FLAG_LAST;
    }
    if (error)
    {
        flags |= CONTROL_FRAME_FLAG_ERROR;
    }
    if (console_out_send_frame(CONTROL_FRAME_REPLY, g_reply_id, flags, g_chunk, g_chunk_len))
    {
        g_stats.replies++;
    }
    g_chunk_counter = (uint8_t)((g_chunk_counter + 1u) & 0x0Fu);
    g_chunk_len = 0;
}

/* Text caught for a command run for the console core (console_out_capture_begin). */
static TaskHandle_t g_cap_task = NULL;
static char *g_cap_buf = NULL;
static size_t g_cap_cap = 0;
static size_t g_cap_len = 0;

void console_out_capture_begin(char *buf, size_t cap)
{
    if (buf == NULL || cap == 0u)
    {
        return;
    }
    g_cap_buf = buf;
    g_cap_cap = cap;
    g_cap_len = 0;
    g_cap_buf[0] = '\0';
    g_cap_task = xTaskGetCurrentTaskHandle();
}

size_t console_out_capture_end(void)
{
    g_cap_task = NULL;
    return g_cap_len;
}

/**
 * @brief Append text to the current sink.
 * @param[in] s  Bytes.
 * @param[in] n  Number of bytes.
 */
static void console_out_write(const char *s, int n)
{
    if (g_cap_task != NULL && g_cap_task == xTaskGetCurrentTaskHandle())
    {
        size_t room = g_cap_cap - 1u - g_cap_len;
        size_t take = ((size_t)n < room) ? (size_t)n : room;
        memcpy(&g_cap_buf[g_cap_len], s, take);
        g_cap_len = g_cap_len + take;
        g_cap_buf[g_cap_len] = '\0';
        return;
    }
    if (!g_in_reply || g_chunk == NULL)
    {
        /* Outside a reply the port is the text console only in DEBUG mode;
         * in FORWARDING it carries frames and loose text would break them. */
        if (host_input_text_console())
        {
            console_out_serial(s, n);
        }
        return;
    }
    while (n > 0)
    {
        int room = CONSOLE_OUT_CHUNK - g_chunk_len;
        int take = (n < room) ? n : room;

        memcpy(&g_chunk[g_chunk_len], s, (size_t)take);
        g_chunk_len += take;
        s += take;
        n -= take;
        if (g_chunk_len == CONSOLE_OUT_CHUNK)
        {
            console_out_send_chunk(false, false);
        }
    }
}

void console_out_text(const char *s, int n)
{
    if (s != NULL && n > 0)
    {
        console_out_write(s, n);
    }
}

void console_out_print(const char *s)
{
    console_out_write(s, (int)strlen(s));
}

void console_out_println(const char *s)
{
    console_out_write(s, (int)strlen(s));
    console_out_write("\r\n", 2);
}

void console_out_printf(const char *fmt, ...)
{
    char text[256];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (n < 0)
    {
        return;
    }
    if (n >= (int)sizeof(text))
    {
        n = (int)sizeof(text) - 1;
    }
    console_out_write(text, n);
}

void console_out_reply_begin(uint8_t id)
{
    g_in_reply = true;
    g_reply_id = id;
    g_chunk_counter = 0;
    g_chunk_len = 0;
}

void console_out_reply_end(bool error)
{
    if (!g_in_reply)
    {
        return;
    }
    console_out_send_chunk(true, error);
    g_in_reply = false;
}

void console_out_reply_push(void)
{
    /* Text is collected only inside a reply (console_out_write), and reply_end empties it:
     * something collected means a reply is open. */
    if (g_chunk_len > 0)
    {
        console_out_send_chunk(false, false);
    }
}

bool console_out_in_reply(void)
{
    return g_in_reply;
}

void console_out_log(uint8_t level, const char *fmt, ...)
{
    char text[200];
    va_list ap;
    int n;

    if (host_input_text_console())
    {
        /* A person is watching: show up to DEBUG, and TRACE too if asked. */
        uint8_t limit = (g_console_out_log_level > CONTROL_FRAME_LOG_DEBUG)
                            ? g_console_out_log_level : CONTROL_FRAME_LOG_DEBUG;
        if (level > limit)
        {
            return;
        }
        va_start(ap, fmt);
        n = vsnprintf(text, sizeof(text) - 2, fmt, ap);
        va_end(ap);
        if (n < 0)
        {
            return;
        }
        if (n >= (int)sizeof(text) - 2)
        {
            n = (int)sizeof(text) - 3;
        }
        text[n++] = '\r';
        text[n++] = '\n';
        console_out_serial(text, n);
        return;
    }

    if (level > g_console_out_log_level)
    {
        return;
    }

    /* LOG payload: level, millis since boot (u32 LE), text. */
    uint8_t payload[5 + sizeof(text)];
    uint32_t now = millis();

    va_start(ap, fmt);
    n = vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (n < 0)
    {
        return;
    }
    if (n >= (int)sizeof(text))
    {
        n = (int)sizeof(text) - 1;
    }
    payload[0] = level;
    payload[1] = (uint8_t)(now & 0xFFu);
    payload[2] = (uint8_t)((now >> 8u) & 0xFFu);
    payload[3] = (uint8_t)((now >> 16u) & 0xFFu);
    payload[4] = (uint8_t)(now >> 24u);
    memcpy(&payload[5], text, (size_t)n);
    if (console_out_send_frame(CONTROL_FRAME_LOG, 0, 0, payload, 5 + n))
    {
        g_stats.logs++;
    }
}

void console_out_event(uint8_t code, const char *text)
{
    if (text == NULL)
    {
        text = "";
    }
    if (host_input_text_console() && board_ask_active())
    {
        return;   /* a question waits for its answer: no event lines in the middle (Ronny) */
    }
    if (host_input_text_console())
    {
        char line[220];
        int n = snprintf(line, sizeof line, "[event %u] %s\r\n", (unsigned)code, text);
        if (n > 0)
        {
            console_out_serial(line, (n < (int)sizeof line) ? n : (int)sizeof line - 1);
        }
        return;
    }
    if (!g_host_said_hello)
    {
        return;   /* nobody on the port asked for control frames: line frames only */
    }

    uint8_t payload[1 + 200];
    int n = (int)strlen(text);

    if (n > 200)
    {
        n = 200;
    }
    payload[0] = code;
    memcpy(&payload[1], text, (size_t)n);
    (void)console_out_send_frame(CONTROL_FRAME_EVENT, 0, 0, payload, 1 + n);
}

/**
 * @brief Store one u32 little-endian.
 * @param[out] p  Four bytes.
 * @param[in]  v  Value.
 */
static void console_out_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8u) & 0xFFu);
    p[2] = (uint8_t)((v >> 16u) & 0xFFu);
    p[3] = (uint8_t)(v >> 24u);
}

void console_out_stat_push(void)
{
    /* Field order is part of the protocol; the host accepts any multiple of
     * four bytes and treats missing trailing fields as "not supported", so
     * new fields go at the END only. Which number is which: each firmware's
     * stat_fields.cpp. */
    uint32_t fields[CONSOLE_OUT_STAT_FIELDS];
    uint8_t payload[CONSOLE_OUT_STAT_FIELDS * 4];

    if (host_input_text_console())
    {
        return;
    }
    memset(fields, 0, sizeof fields);
    stat_fields_fill(fields);
    for (int i = 0; i < CONSOLE_OUT_STAT_FIELDS; i++)
    {
        console_out_put_u32(&payload[4 * i], fields[i]);
    }
    (void)console_out_send_frame(CONTROL_FRAME_STAT, 0, 0, payload, (int)sizeof payload);
}

void console_out_flush(void)
{
    uint32_t start = millis();

    console_out_reply_end(false);
    while (!ring_buffer_is_empty(&g_usb_tx_buffer) && millis() - start < 200u)
    {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    Serial.flush();
}

void console_out_host_reset(void)
{
    g_console_out_log_level = CONTROL_FRAME_LOG_OFF;
    g_console_out_stat_period_ms = 0;
    g_host_said_hello = false;
}

void console_out_host_hello(void)
{
    g_host_said_hello = true;
}

void console_out_get_stats(console_out_stats *out)
{
    *out = g_stats;
}
