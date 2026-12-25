/**************************************************************************
** CONSOLE_TASK - the USB serial port: control frames or a text console  **
**                                                                       **
** Taken from HDLCGW console_task.cpp, host side only. Kept: the bulk    **
** read through usb_rx, the control-frame handling (HELLO, COMMAND,      **
** LOG_LEVEL, STAT_PUSH, PING), the ESC ESC ESC hatch to the text        **
** console, the USB disconnect and overflow events, read-gap timing and  **
** the STAT push timer. Left out: everything that forwards host frames   **
** to the line, PACKET_GEN, LED, and the line drain (node_task's job).   **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#include "console_task.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/stream_buffer.h>

#include "libhdlc/byte_frame.h"
#include "libhdlc/control_frame.h"

#include "commands.h"
#include "../common/console_out.h"
#include "../common/usb_rx.h"
#include "../common/usb_tx_task.h"
#include "settings.h"
#include "telnet_task.h"
#include "../common/board.h"

/** @brief board_ask_ops.print. */
static void ask_print(const char *text)
{
    console_out_print(text);
}

/* Questions for a missing setting when the text console opens: the WiFi
 * network and the node number (../common/board.h). */
static const board_ask_ops ASK_OPS = {
    ask_print, board_set_wifi_ssid, board_set_wifi_pass, telnet_task_reconnect,
    settings_node, settings_set_node,
};

console_mode g_console_mode = CONSOLE_FORWARDING;

/* For the shared text-output code (common/console_out.h): loose text, log
 * lines and events are text only while a person has the text console. */
bool console_task_text_console(void)
{
    return g_console_mode == CONSOLE_DEBUG;
}

bool console_task_wifi_setup(void)
{
    if (g_console_mode != CONSOLE_DEBUG)
    {
        return false;   /* questions need the text console to type the answers */
    }
    return board_ask_wifi(&ASK_OPS);
}

/* Set from the USB CDC event callback (ESP event task) when the host drops
 * DTR or pulls the cable; the console loop acts on it. */
static volatile bool g_host_lost = false;

/* STAT push timer. */
static uint32_t g_last_stat_push_ms = 0;

static byte_frame_decoder g_host_decoder;
static uint32_t g_host_dropped = 0;
static int g_esc_count = 0;     /* ESC presses in a row while idle, 3 = DEBUG */

/* The USB text console as a console place (console_task.h). */
#define USB_TYPED_MAX 512
static StreamBufferHandle_t g_usb_typed = NULL;   /* typed bytes, console task -> node task */
static volatile bool g_usb_open_wanted = false;   /* set here, taken by gw_console.cpp */
static volatile bool g_usb_closed = false;        /* set by gw_console.cpp: EXIT */
static volatile bool g_usb_lost = false;          /* set here, taken by gw_console.cpp */

/* One command run for a console place (console_task.h). The state moves
 * IDLE -> POSTED (node task) -> DONE (this task) -> IDLE (node task). */
#define JOB_TEXT_MAX 4096
typedef enum { JOB_IDLE = 0, JOB_POSTED, JOB_DONE } job_state;
static volatile job_state g_job_state = JOB_IDLE;
static volatile bool g_job_cancelled = false;
static int g_job_place = -1;
static uint8_t g_job_rights = 0;   /* CLI_CALL_* of the user who typed the posted line */
#define JOB_LINE_MAX 256
static char g_job_line[JOB_LINE_MAX + 1];
static char *g_job_text = NULL;                    /* JOB_TEXT_MAX, PSRAM */

static volatile uint32_t g_usb_rx_bytes = 0;

/* One command line, from a COMMAND frame or typed in DEBUG mode. */
#define INPUT_MAX 256
static char g_input[INPUT_MAX + 1];
static int g_input_pos = 0;

uint32_t console_task_usb_rx_bytes(void)
{
    return g_usb_rx_bytes;
}

uint32_t console_task_host_overlong(void)
{
    return g_host_decoder.overlong;
}

uint32_t console_task_host_dropped(void)
{
    return g_host_dropped;
}

/**
 * @brief NAK a control frame.
 * @param[in] id      Request id.
 * @param[in] reason  CONTROL_FRAME_NAK_*.
 */
static void send_nak(uint8_t id, uint8_t reason)
{
    (void)console_out_send_frame(CONTROL_FRAME_NAK, id, CONTROL_FRAME_FLAG_LAST, &reason, 1);
}

/**
 * @brief Answer HELLO: protocol version, then key=value lines, the same
 *        keys HDLCGW sends so one host program reads both.
 * @param[in] cf  The HELLO frame.
 */
static void handle_control_hello(const control_frame *cf)
{
    /* The reply buffers live in PSRAM, allocated on the first HELLO. As static
     * arrays (1281 bytes of internal RAM) they made HDLCGW's WiFi stop SENDING
     * under traffic (BUGS.md B2 in HDLCGW); the same code here. */
    enum { TEXT_SIZE = 640 };
    static char *text = NULL;
    static uint8_t *payload = NULL;
    int n;

    if (text == NULL)
    {
        text = (char *)heap_caps_malloc(TEXT_SIZE, MALLOC_CAP_SPIRAM);
        payload = (uint8_t *)heap_caps_malloc(1 + TEXT_SIZE, MALLOC_CAP_SPIRAM);
        if (text == NULL || payload == NULL)
        {
            return;
        }
    }

    /* A fresh host session starts quiet. */
    console_out_host_reset();
    /* From now until it closes the port, this program gets EVENT frames (none before:
     * the same rule as HDLCGW, Ronny 2026-12-25). */
    console_out_host_hello();

    /* name, version, build, maxframe, caps, chip, board, then the hardware facts: built in
     * one place for both firmwares (board_hello_text). "state" in caps: this firmware
     * answers the STATE frame. */
    n = (int)board_hello_text(__DATE__ " " __TIME__, (unsigned)GW_FRAME_MAX,
                             "cmd,log,stat,event,clock,state", text, TEXT_SIZE);
    payload[0] = CONTROL_FRAME_VERSION;
    memcpy(&payload[1], text, (size_t)n);
    (void)console_out_send_frame(CONTROL_FRAME_HELLO_REPLY, cf->id, CONTROL_FRAME_FLAG_LAST,
                                 payload, 1 + n);
}

/**
 * @brief Answer STATE: what the firmware is doing now, as key=value lines in one
 *        STATE_REPLY frame (commands_state_text()).
 * @param[in] cf  The STATE frame.
 */
static void handle_control_state(const control_frame *cf)
{
    /* In PSRAM, allocated on the first STATE, for the reason given at HELLO above. */
    enum { TEXT_SIZE = 512 };
    static uint8_t *text = NULL;
    size_t n;

    if (text == NULL)
    {
        text = (uint8_t *)heap_caps_malloc(TEXT_SIZE, MALLOC_CAP_SPIRAM);
        if (text == NULL)
        {
            return;
        }
    }
    n = commands_state_text((char *)text, TEXT_SIZE);
    (void)console_out_send_frame(CONTROL_FRAME_STATE_REPLY, cf->id, CONTROL_FRAME_FLAG_LAST, text,
                                 (int)n);
}

/**
 * @brief Run a command line from a COMMAND frame; its output becomes REPLY
 *        frames. RESET flushes its reply before restarting (commands.cpp).
 * @param[in] cf  The COMMAND frame.
 */
static void handle_control_command(const control_frame *cf)
{
    if (cf->payload_len > INPUT_MAX)
    {
        send_nak(cf->id, CONTROL_FRAME_NAK_BAD_LENGTH);
        return;
    }
    memcpy(g_input, cf->payload, (size_t)cf->payload_len);
    g_input[cf->payload_len] = '\0';

    console_out_reply_begin(cf->id);
    /* The reply's ERROR flag says whether the line was carried out (commands.h). */
    console_out_reply_end(!commands_process(g_input));
}

/**
 * @brief One control frame from the host, already parsed.
 * @param[in] cf  The frame; payload points into the host decoder buffer.
 */
static void handle_control_frame(const control_frame *cf)
{
    switch (cf->type)
    {
    case CONTROL_FRAME_HELLO:
        handle_control_hello(cf);
        break;

    case CONTROL_FRAME_COMMAND:
        handle_control_command(cf);
        break;

    case CONTROL_FRAME_STATE:
        handle_control_state(cf);
        break;

    case CONTROL_FRAME_LOG_LEVEL:
        if (cf->payload_len == 1 && cf->payload[0] <= CONTROL_FRAME_LOG_TRACE)
        {
            g_console_out_log_level = cf->payload[0];
            console_out_reply_begin(cf->id);
            console_out_printf("Log level %u", (unsigned)g_console_out_log_level);
            console_out_reply_end(false);
        }
        else
        {
            send_nak(cf->id, CONTROL_FRAME_NAK_BAD_LENGTH);
        }
        break;

    case CONTROL_FRAME_STAT_PUSH:
        if (cf->payload_len == 2)
        {
            uint16_t period = (uint16_t)(cf->payload[0] | (cf->payload[1] << 8u));
            if (period != 0 && period < 100u)
            {
                period = 100u;
            }
            g_console_out_stat_period_ms = period;
            g_last_stat_push_ms = millis();
            console_out_reply_begin(cf->id);
            console_out_printf("Stat push every %u ms", (unsigned)period);
            console_out_reply_end(false);
        }
        else
        {
            send_nak(cf->id, CONTROL_FRAME_NAK_BAD_LENGTH);
        }
        break;

    case CONTROL_FRAME_PING:
        (void)console_out_send_frame(CONTROL_FRAME_REPLY, cf->id, CONTROL_FRAME_FLAG_LAST, NULL, 0);
        break;

    default:
        send_nak(cf->id, CONTROL_FRAME_NAK_UNKNOWN_TYPE);
        break;
    }
}

/**
 * @brief One byte from the host in FORWARDING mode.
 *
 * Three ESC in a row between frames opens the text console. Anything else
 * goes to the byte-frame decoder; a complete control frame is handled, any
 * other frame is dropped and counted (the node, not the host, talks to the
 * line here).
 *
 * @param[in] c  Byte from the host.
 */
static void handle_forwarding_input(uint8_t c)
{
    control_frame cf;

    if (byte_frame_decoder_is_idle(&g_host_decoder))
    {
        if (c == 0x1Bu)
        {
            g_esc_count++;
            if (g_esc_count >= 3)
            {
                g_esc_count = 0;
                g_console_mode = CONSOLE_DEBUG;
                console_out_println("\r\n*** XMSGGW text console. HELP lists the commands, "
                                    "EXIT returns to frames. ***");
                /* No login on USB: whoever opens the console is the admin.
                 * Ask for what is missing (../common/board.h). */
                if (!board_ask_start(&ASK_OPS))
                {
                    /* Nothing to ask: straight to the shared console (gw_console.cpp). */
                    g_usb_open_wanted = true;
                }
            }
            return;
        }
        g_esc_count = 0;
    }

    if (byte_frame_decoder_feed(&g_host_decoder, c))
    {
        if (control_frame_parse(g_host_decoder.buffer, g_host_decoder.length, &cf))
        {
            handle_control_frame(&cf);
        }
        else
        {
            g_host_dropped++;
        }
    }
}

/**
 * @brief One keystroke on the text console: line editing and dispatch.
 * @param[in] c  Character. Backspace and DEL erase; CR or LF runs the line.
 */
static void handle_debug_input(char c)
{
    if (!board_ask_active())
    {
        /* The shared console (gw_console.cpp) edits the line and runs it. A
         * full buffer drops the key: the node task empties it every pass. */
        if (g_usb_typed != NULL)
        {
            (void)xStreamBufferSend(g_usb_typed, &c, 1, 0);
        }
        return;
    }
    if (c == '\b' || c == 0x7f)
    {
        if (g_input_pos > 0)
        {
            g_input_pos--;
            g_input[g_input_pos] = '\0';
            console_out_print("\b \b");
        }
    }
    else if (c == '\n' || c == '\r')
    {
        console_out_println();
        if (board_ask_active())
        {
            /* The line answers a question (board_ask_start); empty skips it. */
            g_input[g_input_pos] = '\0';
            board_ask_answer(g_input);
            memset(g_input, 0, (size_t)g_input_pos);   /* may be a password */
            g_input_pos = 0;
            if (!board_ask_active() && g_console_mode == CONSOLE_DEBUG)
            {
                g_usb_open_wanted = true;   /* questions done: the shared console */
            }
            return;
        }
        if (g_input_pos > 0)
        {
            g_input[g_input_pos] = '\0';
            (void)commands_process(g_input);   /* a person reads the answer */
            g_input_pos = 0;
        }
        if (g_console_mode == CONSOLE_DEBUG)
        {
            console_task_show_prompt();
        }
    }
    else if (c >= 32 && c < 127 && g_input_pos < INPUT_MAX)
    {
        char echo[2] = { board_ask_hidden() ? '*' : c, '\0' };
        g_input[g_input_pos++] = c;
        console_out_print(echo);
    }
    else if (g_input_pos >= INPUT_MAX)
    {
        console_out_println("\r\nError: input exceeds maximum length.");
        g_input_pos = 0;
        console_task_show_prompt();
    }
}

/** Most host bytes taken per pass (HDLCGW: a "while available" loop never
 *  returned while the PC wrote non-stop). */
#define HOST_INPUT_CHUNK 256

/** @brief Read waiting host bytes in one bulk call and route them by mode. */
static void handle_host_input(void)
{
    console_mode before = g_console_mode;
    uint8_t chunk[HOST_INPUT_CHUNK];
    int got = usb_rx_read(chunk, (int)sizeof(chunk));

    if (got > 0)
    {
        g_usb_rx_bytes = g_usb_rx_bytes + (uint32_t)got;
    }
    for (int i = 0; i < got; i++)
    {
        if (g_console_mode == CONSOLE_DEBUG)
        {
            handle_debug_input((char)chunk[i]);
        }
        else
        {
            handle_forwarding_input(chunk[i]);
        }
    }

    if (g_console_mode != before)
    {
        if (g_console_mode == CONSOLE_FORWARDING)
        {
            /* Start the frame channel clean after typing. */
            byte_frame_decoder_reset(&g_host_decoder);
        }
        console_out_event(CONTROL_FRAME_EVENT_MODE_CHANGE,
                          (g_console_mode == CONSOLE_DEBUG) ? "DEBUG" : "FORWARDING");
    }
}

/** Bytes the Arduino core threw away because its USB receive queue was full
 *  (HDLCGW console_task.cpp explains where; core 3.3.12). */
static volatile uint32_t g_usb_rx_dropped = 0;

/**
 * @brief USB CDC event callback for ARDUINO_USB_CDC_RX_OVERFLOW_EVENT, on the
 *        ESP event task. Adds the dropped byte count.
 */
static void on_usb_rx_overflow(void *arg, esp_event_base_t event_base, int32_t event_id,
                               void *event_data)
{
    (void)arg;
    (void)event_base;
    (void)event_id;
    if (event_data != NULL)
    {
        const arduino_usb_cdc_event_data_t *p = (const arduino_usb_cdc_event_data_t *)event_data;
        g_usb_rx_dropped = g_usb_rx_dropped + (uint32_t)p->rx_overflow.dropped_bytes;
    }
}

uint32_t console_task_usb_rx_dropped(void)
{
    return g_usb_rx_dropped;
}

/**
 * @brief USB CDC event callback: the host closed the port (DTR dropped) or
 *        the cable went. Only sets a flag; the console loop does the work.
 */
static void on_usb_disconnected(void *arg, esp_event_base_t event_base, int32_t event_id,
                                void *event_data)
{
    (void)arg;
    (void)event_base;
    (void)event_id;
    (void)event_data;
    g_host_lost = true;
}

static volatile uint32_t g_host_input_us = 0;

/** The core's USB receive code waits 10 ms for queue room, then drops
 *  (HDLCGW console_task.cpp). */
#define READ_GAP_LIMIT_US 10000u
static volatile uint32_t g_read_gap_max_us = 0;
static volatile uint32_t g_read_gaps_over_limit = 0;

uint32_t console_task_read_gap_max_us(void)
{
    return g_read_gap_max_us;
}

uint32_t console_task_read_gaps_over_limit(void)
{
    return g_read_gaps_over_limit;
}

uint32_t console_task_host_input_us(void)
{
    return g_host_input_us;
}

/**
 * @brief Once per loop: a lost host turns logging and stat push off and
 *        empties the USB ring; the STAT push timer.
 */
static void handle_housekeeping(void)
{
    if (g_host_lost)
    {
        g_host_lost = false;
        if (g_console_mode == CONSOLE_DEBUG)
        {
            g_console_mode = CONSOLE_FORWARDING;
            g_usb_open_wanted = false;
            g_usb_lost = true;   /* gw_console.cpp ends the console place */
        }
        console_out_host_reset();
        ring_buffer_clear(&g_usb_tx_buffer);
        console_out_log(CONTROL_FRAME_LOG_INFO, "USB host lost, log and stat push off");
    }

    if (g_console_out_stat_period_ms != 0
        && millis() - g_last_stat_push_ms >= g_console_out_stat_period_ms)
    {
        g_last_stat_push_ms = millis();
        console_out_stat_push();
    }
}

/** @brief The console place said EXIT: back to control frames, as the old EXIT did. */
static void handle_usb_closed(void)
{
    if (!g_usb_closed)
    {
        return;
    }
    g_usb_closed = false;
    if (g_console_mode == CONSOLE_DEBUG)
    {
        g_console_mode = CONSOLE_FORWARDING;
        byte_frame_decoder_reset(&g_host_decoder);
        console_out_event(CONTROL_FRAME_EVENT_MODE_CHANGE, "FORWARDING");
    }
}

/** @brief Run a posted command with its text caught (console_task.h). */
static void run_job(void)
{
    if (g_job_state != JOB_POSTED)
    {
        return;
    }
    if (g_job_text == NULL)
    {
        g_job_state = JOB_IDLE;   /* no PSRAM: console_task_job_post() refuses then */
        return;
    }
    console_out_capture_begin(g_job_text, JOB_TEXT_MAX);
    commands_run(g_job_line, g_job_rights);
    (void)console_out_capture_end();
    g_job_state = JOB_DONE;
}

bool console_task_usb_take_open(void)
{
    bool wanted = g_usb_open_wanted;
    g_usb_open_wanted = false;
    return wanted;
}

int console_task_usb_read(uint8_t *buf, int cap)
{
    if (g_usb_typed == NULL || buf == NULL || cap <= 0)
    {
        return 0;
    }
    return (int)xStreamBufferReceive(g_usb_typed, buf, (size_t)cap, 0);
}

void console_task_usb_closed(void)
{
    g_usb_closed = true;
}

bool console_task_usb_take_lost(void)
{
    bool lost = g_usb_lost;
    g_usb_lost = false;
    return lost;
}

bool console_task_job_post(int place, const char *line, uint8_t rights)
{
    size_t n;
    if (g_job_state != JOB_IDLE || g_job_text == NULL || line == NULL)
    {
        return false;
    }
    n = strlen(line);
    if (n > JOB_LINE_MAX)
    {
        n = JOB_LINE_MAX;
    }
    memcpy(g_job_line, line, n);
    g_job_line[n] = '\0';
    g_job_place = place;
    g_job_rights = rights;
    g_job_cancelled = false;
    g_job_state = JOB_POSTED;
    return true;
}

const char *console_task_job_result(int *place)
{
    if (g_job_state != JOB_DONE)
    {
        return NULL;
    }
    if (g_job_cancelled)
    {
        g_job_state = JOB_IDLE;   /* nobody wants the text any more */
        return NULL;
    }
    if (place != NULL)
    {
        *place = g_job_place;
    }
    return g_job_text;
}

void console_task_job_release(void)
{
    if (g_job_state == JOB_DONE)
    {
        g_job_state = JOB_IDLE;
    }
}

void console_task_job_cancel(int place)
{
    if (g_job_state != JOB_IDLE && g_job_place == place)
    {
        g_job_cancelled = true;
    }
}

void console_task_show_prompt(void)
{
    console_out_print("XMSG# ");   /* USB console (Ronny, 2026-11-12; was "# "); telnet shows "XMSG> " */
}

void console_task_run(void *params)
{
    (void)params;

    /* libxmsg f83e467: the decoder's buffer comes from the caller. PSRAM
     * first (control frames only, not the line), internal heap as fallback;
     * NULL makes the decoder count every byte in no_buffer and keep none. */
    uint8_t *host_buf = (uint8_t *)heap_caps_malloc(BYTE_FRAME_MAX, MALLOC_CAP_SPIRAM);
    if (host_buf == NULL)
    {
        host_buf = (uint8_t *)malloc(BYTE_FRAME_MAX);
    }
    (void)byte_frame_decoder_init(&g_host_decoder, host_buf, GW_FRAME_MAX);
    g_usb_typed = xStreamBufferCreate(USB_TYPED_MAX, 1);
    g_job_text = (char *)heap_caps_calloc(1, JOB_TEXT_MAX, MALLOC_CAP_SPIRAM);

    /* "Disconnected" is posted when DTR drops and on cable removal. */
    Serial.onEvent(ARDUINO_USB_CDC_DISCONNECTED_EVENT, on_usb_disconnected);
    Serial.onEvent(ARDUINO_USB_CDC_RX_OVERFLOW_EVENT, on_usb_rx_overflow);

    int64_t last_read_end = esp_timer_get_time();

    while (true)
    {
        int64_t t0 = esp_timer_get_time();
        uint32_t gap = (uint32_t)(t0 - last_read_end);
        if (gap > g_read_gap_max_us)
        {
            g_read_gap_max_us = gap;
        }
        if (gap > READ_GAP_LIMIT_US)
        {
            g_read_gaps_over_limit = g_read_gaps_over_limit + 1u;
        }
        handle_host_input();
        int64_t t1 = esp_timer_get_time();
        last_read_end = t1;
        g_host_input_us = g_host_input_us + (uint32_t)(t1 - t0);
        handle_housekeeping();
        handle_usb_closed();
        run_job();
        usb_rx_poll();
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}
