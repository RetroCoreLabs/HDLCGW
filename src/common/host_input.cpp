/**************************************************************************
** HOST_INPUT - what the PC sends on the USB port, for both firmwares     **
**                                                                        **
** See host_input.h. Taken from HDLCGW/console_task.cpp and               **
** XMSGGW/console_task.cpp, which held the same code twice.               **
**                                                                        **
** Ronny Hansen                                                           **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen          **
***************************************************************************/

#include "host_input.h"

#include <stdlib.h>
#include <string.h>

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>

#include "libhdlc/byte_frame.h"
#include "libhdlc/control_frame.h"
#include "libhdlc/hot_path.h"

#include "console_out.h"
#include "usb_rx.h"
#include "usb_tx_task.h"

console_mode g_console_mode = CONSOLE_FORWARDING;

static const host_input_config *g_config = NULL;

/* Set from the USB CDC event callback (ESP event task) when the host drops
 * DTR or pulls the cable; the loop acts on it. */
static volatile bool g_host_lost = false;
/** This close of the port has been dealt with. Two things report one close (the core's event
 *  and the DTR line read by usb_rx), a few milliseconds apart; the second is not a new loss.
 *  Cleared when a host has the port open again or sends anything. */
static bool g_host_loss_handled = false;

/* STAT push timer. */
static uint32_t g_last_stat_push_ms = 0;

static byte_frame_decoder g_host_decoder;
static uint32_t g_host_dropped = 0;
static int g_esc_count = 0;     /* ESC presses in a row while idle, 3 = the text console */

/* Bytes read from the USB serial port since boot, in every mode. Written
 * by the task that owns the port only. */
static volatile uint32_t g_usb_rx_bytes = 0;

/* One command line, from a COMMAND frame or typed in the text console.
 * line_max + 1 bytes, PSRAM (HDLCGW docs/MEMORY-MAP.md, BUGS.md B2). */
static char *g_input = NULL;
static int g_input_pos = 0;

bool host_input_text_console(void)
{
    return g_console_mode == CONSOLE_DEBUG;
}

bool host_input_wifi_setup(void)
{
    if (g_console_mode != CONSOLE_DEBUG || g_config == NULL)
    {
        return false;   /* questions need the text console to type the answers */
    }
    return board_ask_wifi(g_config->ask);
}

uint32_t host_input_usb_rx_bytes(void)
{
    return g_usb_rx_bytes;
}

uint32_t host_input_overlong(void)
{
    return g_host_decoder.overlong;
}

uint32_t host_input_no_buffer(void)
{
    return g_host_decoder.no_buffer;
}

uint32_t host_input_dropped(void)
{
    return g_host_dropped;
}

void host_input_init(const host_input_config *config)
{
    uint8_t *buf;

    g_config = config;
    g_input_pos = 0;
    g_esc_count = 0;
    g_input = (char *)heap_caps_malloc((size_t)config->line_max + 1u, MALLOC_CAP_SPIRAM);
    if (g_input == NULL)
    {
        g_input = (char *)malloc((size_t)config->line_max + 1u);
    }
    /* libxmsg f83e467: the decoder's buffer comes from the caller. PSRAM first, the heap
     * as fallback. -1 only for a NULL buffer; the decoder then counts every byte in
     * no_buffer and keeps none, which STAT shows. */
    buf = (uint8_t *)heap_caps_malloc(BYTE_FRAME_MAX, MALLOC_CAP_SPIRAM);
    if (buf == NULL)
    {
        buf = (uint8_t *)malloc(BYTE_FRAME_MAX);
    }
    (void)byte_frame_decoder_init(&g_host_decoder, buf, GW_FRAME_MAX);
}

/* ------------------------------------------------------ control frames */

/**
 * @brief NAK a control frame.
 * @param[in] id      Request id.
 * @param[in] reason  CONTROL_FRAME_NAK_*.
 */
static void host_input_nak(uint8_t id, uint8_t reason)
{
    (void)console_out_send_frame(CONTROL_FRAME_NAK, id, CONTROL_FRAME_FLAG_LAST, &reason, 1);
}

/**
 * @brief Answer HELLO: protocol version, then key=value lines a host can
 *        read in a dump and RC422Dev can extend without a struct change.
 * @param[in] cf  The HELLO frame.
 */
static void host_input_hello(const control_frame *cf)
{
    /* The reply buffers live in PSRAM, allocated on the first HELLO. As static
     * arrays (1281 bytes of internal RAM, HDLCGW commit 1154cae) they made WiFi stop
     * SENDING under WIRELESS traffic within 30 s, 4 runs of 4, although total
     * free internal RAM stayed the same; in PSRAM 3 of 3 passed. BUGS.md B2.
     * Keep large buffers out of internal RAM. */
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
    /* A fresh host session starts quiet, but it has asked for control
     * frames, so events go to it from now on (none before: Ronny 2026-12-25). */
    console_out_host_reset();
    console_out_host_hello();
    /* name, version, build, maxframe, caps, chip, board, then the hardware facts: built in
     * one place for both firmwares (board_hello_text). */
    n = (int)board_hello_text(g_config->build, (unsigned)GW_FRAME_MAX, g_config->caps, text,
                             TEXT_SIZE);
    payload[0] = CONTROL_FRAME_VERSION;
    memcpy(&payload[1], text, (size_t)n);
    (void)console_out_send_frame(CONTROL_FRAME_HELLO_REPLY, cf->id, CONTROL_FRAME_FLAG_LAST,
                                 payload, 1 + n);
}

/**
 * @brief Answer STATE: what the firmware is doing now, as key=value lines in one
 *        STATE_REPLY frame (the firmware's state_text).
 * @param[in] cf  The STATE frame.
 */
static void host_input_state(const control_frame *cf)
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
    n = g_config->state_text((char *)text, TEXT_SIZE);
    (void)console_out_send_frame(CONTROL_FRAME_STATE_REPLY, cf->id, CONTROL_FRAME_FLAG_LAST, text,
                                 (int)n);
}

/**
 * @brief Run a command line from a COMMAND frame; its output becomes REPLY
 *        frames. A line the firmware refuses from a frame (HDLCGW: PACKETGEN,
 *        after which the port would stop reading control frames) is answered
 *        with the reason and the ERROR flag. RESET flushes its reply before
 *        restarting (commands.cpp).
 * @param[in] cf  The COMMAND frame.
 */
static void host_input_command(const control_frame *cf)
{
    if (g_input == NULL || cf->payload_len > g_config->line_max)
    {
        host_input_nak(cf->id, CONTROL_FRAME_NAK_BAD_LENGTH);
        return;
    }
    memcpy(g_input, cf->payload, (size_t)cf->payload_len);
    g_input[cf->payload_len] = '\0';
    console_out_reply_begin(cf->id);
    if (g_config->command_refused != NULL && g_config->command_refused(g_input))
    {
        console_out_reply_end(true);
        return;
    }
    /* The reply's ERROR flag says whether the line was carried out (commands.h). */
    console_out_reply_end(!g_config->run_line(g_input));
}

/**
 * @brief One control frame from the host, already parsed.
 * @param[in] cf  The frame; payload points into the host decoder buffer.
 */
static void host_input_control_frame(const control_frame *cf)
{
    switch (cf->type)
    {
    case CONTROL_FRAME_HELLO:
        host_input_hello(cf);
        break;

    case CONTROL_FRAME_COMMAND:
        host_input_command(cf);
        break;

    case CONTROL_FRAME_STATE:
        host_input_state(cf);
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
            host_input_nak(cf->id, CONTROL_FRAME_NAK_BAD_LENGTH);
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
            host_input_nak(cf->id, CONTROL_FRAME_NAK_BAD_LENGTH);
        }
        break;

    case CONTROL_FRAME_PING:
        (void)console_out_send_frame(CONTROL_FRAME_REPLY, cf->id, CONTROL_FRAME_FLAG_LAST, NULL, 0);
        break;

    default:
        host_input_nak(cf->id, CONTROL_FRAME_NAK_UNKNOWN_TYPE);
        break;
    }
}

/**
 * @brief One byte from the host while the port carries frames.
 *
 * Three ESC in a row between frames opens the text console (the same escape
 * hatch as RC422Dev, but checked for the whole session, not only before the
 * first frame). Anything else is fed to the byte-frame decoder. A complete
 * frame that is a control frame (address 0xFE and the un-inverted check,
 * control_frame.h) is handled here; any other frame is the firmware's
 * (HDLCGW puts it on the line as-is, the host supplies the FCS; XMSGGW has no
 * use for one and it is counted).
 *
 * @param[in] c  Byte from the host.
 */
static HOT_PATH_CODE void host_input_frame_byte(uint8_t c)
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
                console_out_println(g_config->banner);
                /* No login on USB: whoever opens the console is the admin.
                 * Ask for what is missing (board.h). */
                if (!board_ask_start(g_config->ask))
                {
                    g_config->console_ready();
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
            host_input_control_frame(&cf);
        }
        else if (g_config->data_frame != NULL)
        {
            g_config->data_frame(g_host_decoder.buffer, g_host_decoder.length);
        }
        else
        {
            g_host_dropped++;
        }
    }
}

/* ------------------------------------------------------ text console */

/**
 * @brief One keystroke on the text console: line editing and dispatch.
 *
 * While a question of the board is waiting (WiFi network, node number) the
 * line typed is its answer. Otherwise the key is the firmware's own console's
 * when it has one (typed), or this editor's: the line is run as a command.
 * Bytes below 32 other than CR, LF and backspace are not part of a line; bytes
 * from 128 up are (a network name may be UTF-8).
 *
 * @param[in] c  Character from the host. Backspace and DEL erase; CR or LF
 *               ends the line.
 */
static void host_input_key(char c)
{
    uint8_t u = (uint8_t)c;

    if (g_config->typed != NULL && !board_ask_active())
    {
        g_config->typed(c);
        return;
    }
    if (g_input == NULL)
    {
        return;
    }
    if (c == '\b' || u == 0x7Fu)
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
        console_out_println("");
        if (board_ask_active())
        {
            /* The line answers a question (board_ask_start); empty skips it. */
            g_input[g_input_pos] = '\0';
            board_ask_answer(g_input);
            memset(g_input, 0, (size_t)g_input_pos);   /* may be a password */
            g_input_pos = 0;
            if (!board_ask_active() && g_console_mode == CONSOLE_DEBUG)
            {
                g_config->console_ready();   /* questions done */
            }
            return;
        }
        if (g_input_pos > 0)
        {
            g_input[g_input_pos] = '\0';
            (void)g_config->run_line(g_input);   /* a person reads the answer */
            g_input_pos = 0;
        }
        if (g_console_mode == CONSOLE_DEBUG && !board_ask_active())   /* no prompt under a question */
        {
            g_config->prompt();
        }
    }
    else if (g_input_pos >= g_config->line_max)
    {
        console_out_println("\r\nError: input exceeds maximum length.");
        g_input_pos = 0;
        g_config->prompt();
    }
    else if (u >= 32u)
    {
        char echo[2] = { board_ask_hidden() ? '*' : c, '\0' };

        g_input[g_input_pos++] = c;
        console_out_print(echo);
    }
}

void host_input_mode_changed(void)
{
    static const char *const NAMES[] = { "FORWARDING", "DEBUG", "PACKET_GEN" };

    if (g_console_mode == CONSOLE_FORWARDING)
    {
        /* Start the frame channel clean after typing. */
        byte_frame_decoder_reset(&g_host_decoder);
    }
    console_out_event(CONTROL_FRAME_EVENT_MODE_CHANGE, NAMES[g_console_mode]);
}

/** Most host bytes taken per pass, so the caller's other work (HDLCGW: the
 *  line RX ring) is done between USB blocks however fast the PC writes. */
#define HOST_INPUT_CHUNK 256

/** @brief Read waiting host bytes in one bulk call and route them by mode. */
static void host_input_read(void)
{
    console_mode before = g_console_mode;
    /* At most HOST_INPUT_CHUNK bytes per pass, read in one bulk call. The
     * old loop ran "while (Serial.available())": with the PC writing
     * non-stop (it sat in Write() for the whole 60 s run) the queue never
     * emptied, the loop never returned, the line RX ring was never drained, and
     * it overflowed after its first 4096 bytes (bench 2026-11-09, two-way runs
     * at 983000 delivered 0 frames B->A). */
    uint8_t chunk[HOST_INPUT_CHUNK];
    int got = usb_rx_read(chunk, (int)sizeof(chunk));

    if (got > 0)
    {
        g_usb_rx_bytes = g_usb_rx_bytes + (uint32_t)got;
        /* Bytes mean a host is there, also one that raises no DTR: its leaving counts. */
        g_host_loss_handled = false;
    }
    for (int i = 0; i < got; i++)
    {
        uint8_t c = chunk[i];

        if (g_console_mode == CONSOLE_DEBUG)
        {
            host_input_key((char)c);
        }
        else if (g_console_mode == CONSOLE_PACKET_GEN)
        {
            if (g_config->other_mode != NULL)
            {
                g_config->other_mode(c);
            }
        }
        else
        {
            host_input_frame_byte(c);
        }
    }
    if (g_console_mode != before)
    {
        host_input_mode_changed();
    }
}

/* ------------------------------------------------------ USB events, timing */

/** Bytes the Arduino core threw away because its USB receive queue was full
 *  (USBCDC::_onRX, core 3.3.12: xQueueSend with a 10 tick wait, then the rest
 *  of the USB packet is dropped and only an event and log_e say so). A lost
 *  byte inside a host frame puts that frame on the line with a bad FCS, since
 *  the ESP does not check the host's FCS. Added 2026-11-09. */
static volatile uint32_t g_usb_rx_dropped = 0;

/**
 * @brief USB CDC event callback for ARDUINO_USB_CDC_RX_OVERFLOW_EVENT, runs on
 *        the ESP event task. Adds the dropped byte count.
 * @param[in] arg         Unused.
 * @param[in] event_base  Unused.
 * @param[in] event_id    Unused.
 * @param[in] event_data  arduino_usb_cdc_event_data_t with rx_overflow set.
 */
static void host_input_on_rx_overflow(void *arg, esp_event_base_t event_base, int32_t event_id,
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

uint32_t host_input_usb_rx_dropped(void)
{
    return g_usb_rx_dropped;
}

/**
 * @brief USB CDC event callback, runs on the ESP event task: the host closed
 *        the port (DTR dropped) or the cable went. Only sets a flag; the
 *        loop does the work.
 * @param[in] arg         Unused.
 * @param[in] event_base  Unused.
 * @param[in] event_id    Unused (registered for DISCONNECTED only).
 * @param[in] event_data  Unused.
 */
static void host_input_on_disconnected(void *arg, esp_event_base_t event_base, int32_t event_id,
                                       void *event_data)
{
    (void)arg;
    (void)event_base;
    (void)event_id;
    (void)event_data;
    g_host_lost = true;
}

/** Microseconds spent reading host input since boot (wrap after 71 min; read
 *  as deltas). Added 2026-11-09 to measure where the time goes in two-way runs
 *  at 983000. */
static volatile uint32_t g_host_input_us = 0;

/** The core's USB receive code (USBCDC::_onRX, core 3.3.12) waits 10 ticks
 *  (10 ms at CONFIG_FREERTOS_HZ=1000) for queue room per byte, then drops
 *  the rest of the packet. A gap longer than this between two host reads
 *  is the only way that wait can run out once the queue is full. */
#define READ_GAP_LIMIT_US 10000u

/** Longest time between the end of one host read and the start of the next
 *  since boot, microseconds (2026-11-09, to test whether field 39 drops come
 *  from console stalls). */
static volatile uint32_t g_read_gap_max_us = 0;

/** Number of host read gaps longer than READ_GAP_LIMIT_US since boot. */
static volatile uint32_t g_read_gaps_over_limit = 0;

/** When the last host read ended (esp_timer_get_time). */
static int64_t g_last_read_end = 0;

uint32_t host_input_read_gap_max_us(void)
{
    return g_read_gap_max_us;
}

uint32_t host_input_read_gaps_over_limit(void)
{
    return g_read_gaps_over_limit;
}

uint32_t host_input_us(void)
{
    return g_host_input_us;
}

void host_input_begin(void)
{
    byte_frame_decoder_reset(&g_host_decoder);
    /* "Disconnected" is posted when DTR drops (the PC tool sets DTR and RTS
     * on open, so closing the port drops it) and on cable removal
     * (USBCDC::_onLineState / _onUnplugged in the core). */
    Serial.onEvent(ARDUINO_USB_CDC_DISCONNECTED_EVENT, host_input_on_disconnected);
    Serial.onEvent(ARDUINO_USB_CDC_RX_OVERFLOW_EVENT, host_input_on_rx_overflow);
    g_last_read_end = esp_timer_get_time();
}

void host_input_pass(void)
{
    int64_t t0 = esp_timer_get_time();
    uint32_t gap = (uint32_t)(t0 - g_last_read_end);
    int64_t t1;

    if (gap > g_read_gap_max_us)
    {
        g_read_gap_max_us = gap;
    }
    if (gap > READ_GAP_LIMIT_US)
    {
        g_read_gaps_over_limit = g_read_gaps_over_limit + 1u;
    }
    host_input_read();
    t1 = esp_timer_get_time();
    g_last_read_end = t1;
    g_host_input_us = g_host_input_us + (uint32_t)(t1 - t0);
}

void host_input_housekeeping(void)
{
    /* Two reports of the same thing: the core's event (needs a host that raised DTR and RTS;
     * also comes when the cable goes) and the DTR line itself (usb_rx.h says why). */
    bool gone = usb_rx_host_gone();

    if (usb_rx_host_open())
    {
        g_host_loss_handled = false;
    }
    if (g_host_lost)
    {
        g_host_lost = false;
        gone = true;
    }
    if (gone && !g_host_loss_handled)
    {
        g_host_loss_handled = true;
        if (g_config->host_lost != NULL)
        {
            g_config->host_lost();
        }
        console_out_host_reset();
        ring_buffer_clear(&g_usb_tx_buffer);
        /* Nobody is listening now; this reaches the NEXT host only if it
         * asks for the log, which is the point: a record that it happened. */
        console_out_log(CONTROL_FRAME_LOG_INFO, "USB host lost, log and stat push off");
    }

    if (g_console_out_stat_period_ms != 0
        && millis() - g_last_stat_push_ms >= g_console_out_stat_period_ms)
    {
        g_last_stat_push_ms = millis();
        console_out_stat_push();
    }
}
