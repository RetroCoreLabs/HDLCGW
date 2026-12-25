/**************************************************************************
** CONSOLE_TASK - the USB serial port: frame channel to the host, or a   **
**                text console                                           **
**                                                                       **
** Here: the line side (frames off the line to the host or the TCP peer, **
** frames from the host onto the line), the packet generator, INSPECT's  **
** copies. Reading what the PC sends (control frames, the ESC ESC ESC    **
** hatch, the line editor, the USB events) is in ../common/host_input.cpp**
** since 2026-12-25, one copy for both firmwares.                        **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/
#include <esp_timer.h>
#include "console_task.h"
#include "libhdlc/hot_path.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <Arduino.h>
#include <esp_heap_caps.h>

#include "libhdlc/byte_frame.h"
#include "commands.h"
#include "../common/console_out.h"
#include "../common/host_input.h"
#include "libhdlc/control_frame.h"
#include "libhdlc/hdlc.h"
#include "libhdlc/esp32s2/spi_rx_task.h"
#include "../common/usb_rx.h"
#include "libhdlc/esp32s2/spi_tx_task.h"
#include "../common/usb_tx_task.h"
#include "wifi_task.h"
#include "../common/board.h"

/** @brief board_ask_ops.print: the debug console writes to Serial directly. */
static void ask_print(const char *text)
{
    Serial.print(text);
}

/** @brief board_ask_ops.wifi_join: a network typed in is meant to be used: WiFi on. */
static void ask_wifi_join(void)
{
    wifi_task_set_enabled(true);
}

/* Questions for a missing setting when the console opens (../common/board.h).
 * HDLCGW has no node number. */
static const board_ask_ops ASK_OPS = {
    ask_print, wifi_task_set_ssid, wifi_task_set_pass, ask_wifi_join, NULL, NULL,
};

console_frame_stats g_sent_stats;
console_frame_stats g_received_stats;

bool g_loopback_enabled = false;
bool g_echo_enabled = false;
bool g_hdlc_mode = false;

/* For the LINE_RX_ACTIVE / LINE_RX_IDLE events: when the last byte came off
 * the line, and whether we last reported the line as active. */
#define LINE_IDLE_MS 2000u
static uint32_t g_last_line_byte_ms = 0;
static bool g_line_active = false;

/* The on-board LED (GPIO 15) shows the WiFi state now, in both firmwares:
 * ../common/board.cpp. It used to blink on every byte from the host. */

/* ------------------------------------------------------ line -> host */

/**
 * @brief One frame being collected from the line.
 *
 * When it ends it is forwarded to the host (FORWARDING) or printed (DEBUG).
 */
typedef struct
{
    uint8_t *frame;                 /**< BYTE_FRAME_MAX bytes from console_task_init(),
                                         internal RAM (line hot path); FCS at the end */
    int len;                        /**< bytes delivered; may exceed the array */
} line_frame;

static line_frame g_line_frame;
static hdlc_decoder g_line_decoder;

/* Copy of the last complete frame off the line, for INSPECT. */
/* BYTE_FRAME_MAX bytes, PSRAM, from console_task_init(): since libxmsg f83e467
 * BYTE_FRAME_MAX is 4112 and a static copy no longer fits dram0_0_seg. */
static uint8_t *g_last_frame = NULL;
static int g_last_len = 0;
static bool g_last_crc_good = false;

/* Copy of the last frame off the line that FAILED its FCS, for INSPECT BAD.
 * A bad frame is never forwarded to the host, so without this copy there is
 * no way to see what the far end actually sent (3 in 1653 on the bench). */
/* 4 KB, allocated from PSRAM in console_task_init(): as a static array it
 * put dram0_0_seg 768 bytes over the top (2026-11-08). */
#define BAD_HISTORY 4
/* Line frames longer than GW_FRAME_MAX, dropped (counted as bad too). */
static uint32_t g_line_overlong = 0;
static uint8_t *g_bad_frames = NULL;    /* BAD_HISTORY slots of BYTE_FRAME_MAX */
static int g_bad_lens[BAD_HISTORY];
static int g_bad_next = 0;      /* slot the next bad frame goes into */
static int g_bad_count = 0;     /* frames stored so far, up to BAD_HISTORY */

/**
 * @brief Print a frame as hex, eight bytes per line. DEBUG mode only (the
 *        ECHO hex dump is a feature for a person at a terminal; it stays
 *        off the frame channel, Ronny 2026-11-08).
 * @param[in] lf  Frame; len must not exceed the array.
 */
static void dump_line_frame(const line_frame *lf)
{
    for (int i = 0; i < lf->len; i++)
    {
        console_out_printf("0x%02X ", lf->frame[i]);
        if ((i + 1) % 8 == 0)
        {
            console_out_println();
        }
    }
    console_out_println();
}

/**
 * @brief hdlc_frame_sink callback: store one frame byte.
 * @param[in,out] ctx   The line_frame.
 * @param[in]     data  Frame byte.
 */
static HOT_PATH_CODE void on_line_byte(void *ctx, uint8_t data)
{
    line_frame *lf = (line_frame *)ctx;

    if (lf->frame != NULL && lf->len < BYTE_FRAME_MAX)
    {
        lf->frame[lf->len] = data;
    }
    lf->len++;
}

/**
 * @brief hdlc_frame_sink callback: frame complete, forward or print it.
 * @param[in,out] ctx     The line_frame; emptied on return.
 * @param[in]     status  How the frame ended (libhdlc): only HDLC_RX_OK is
 *                        forwarded; CRC error, odd bit count and too long
 *                        are all bad frames.
 */
static void on_line_end(void *ctx, hdlc_rx_status status)
{
    line_frame *lf = (line_frame *)ctx;
    bool crc_good = (status == HDLC_RX_OK);
    bool fits = (lf->frame != NULL) && (g_last_frame != NULL) && (lf->len <= GW_FRAME_MAX);

    g_received_stats.total_frames++;
    if (!fits && lf->frame != NULL)
    {
        g_line_overlong++;
    }

    if (fits)
    {
        memcpy(g_last_frame, lf->frame, (size_t)lf->len);
        g_last_len = lf->len;
        g_last_crc_good = crc_good;
        if (!crc_good)
        {
            if (g_bad_frames != NULL)
            {
                memcpy(&g_bad_frames[g_bad_next * BYTE_FRAME_MAX], lf->frame, (size_t)lf->len);
                g_bad_lens[g_bad_next] = lf->len;
                g_bad_next = (g_bad_next + 1) % BAD_HISTORY;
                if (g_bad_count < BAD_HISTORY)
                {
                    g_bad_count++;
                }
            }
        }
    }

    if (crc_good && fits)
    {
        g_received_stats.ok_frames++;
        g_received_stats.bytes += lf->len;

        if (g_console_mode != CONSOLE_DEBUG)
        {
            console_task_send_host_frame(lf->frame, lf->len);
        }
        /* Same text as always in DEBUG; as a DEBUG-level log frame in
         * FORWARDING when the host asked for that level. */
        console_out_log(CONTROL_FRAME_LOG_DEBUG, "HDLC frame, %d bytes, FCS good", lf->len);
        if (g_console_mode == CONSOLE_DEBUG && g_echo_enabled)
        {
            dump_line_frame(lf);
        }
    }
    else
    {
        g_received_stats.bad_frames++;
        /* The thing a host could never see before: a bad frame while
         * traffic flows, as a WARN log frame. */
        console_out_log(CONTROL_FRAME_LOG_WARN, "HDLC frame, %d bytes, %s", lf->len,
                        !fits ? "too long, dropped"
                        : (status == HDLC_RX_BAD_CRC) ? "FCS BAD" /* the PC tool filters on it */
                                                      : hdlc_rx_status_name(status));
    }
    lf->len = 0;
}

/**
 * @brief hdlc_frame_sink callback: frame aborted, drop it.
 * @param[in,out] ctx  The line_frame; emptied on return.
 */
static void on_line_abort(void *ctx)
{
    line_frame *lf = (line_frame *)ctx;

    g_received_stats.total_frames++;
    g_received_stats.bad_frames++;
    console_out_log(CONTROL_FRAME_LOG_WARN, "HDLC abort after %d bytes", lf->len);
    lf->len = 0;
}

/**
 * @brief hdlc_frame_sink callback: the bytes so far were inter-frame padding,
 *        not a frame. Forget them; nothing is counted.
 * @param[in,out] ctx  The line_frame; emptied on return.
 */
static void on_line_discard(void *ctx)
{
    line_frame *lf = (line_frame *)ctx;

    lf->len = 0;
}

static const hdlc_frame_sink LINE_SINK =
{
    &g_line_frame,
    on_line_byte,
    on_line_end,
    on_line_abort,
    on_line_discard,
    NULL            /* on_frame: HDLCGW uses per-byte mode, no buffer set */
};

/**
 * @brief Take what the link has received and act on it.
 *
 * At most 256 bytes per call so the host side stays responsive. Loopback
 * copies raw bytes back to the line; decoding runs in FORWARDING or when
 * the HDLC command is on; otherwise echo prints raw non-idle bytes.
 */
static HOT_PATH_CODE void handle_line_bytes(void)
{
    bool decode = (g_console_mode != CONSOLE_DEBUG) || g_hdlc_mode;

    if (!(decode || g_echo_enabled || g_loopback_enabled))
    {
        return;
    }

    /* One locked block read per pass, not one mutex round per byte (TASK run
     * time, bench 2026-11-09). */
    uint8_t block[256];
    int cnt = ring_buffer_read_block(&g_rx_buffer, block, (int)sizeof(block));

    for (int i = 0; i < cnt; i++)
    {
        uint8_t data = block[i];

        if (g_loopback_enabled)
        {
            ring_buffer_write(&g_tx_buffer, data);
        }

        if (decode)
        {
            hdlc_decoder_feed(&g_line_decoder, data, &LINE_SINK);
        }
        else if (g_echo_enabled && data != HDLC_IDLE)
        {
            console_out_log(CONTROL_FRAME_LOG_TRACE, "Received: 0x%02X", data);
        }
    }

    if (cnt > 0)
    {
        /* spi_rx_task drops repeated idle bytes, so anything in the ring
         * means the line carried something other than idle. */
        g_last_line_byte_ms = millis();
        if (!g_line_active)
        {
            g_line_active = true;
            console_out_event(CONTROL_FRAME_EVENT_LINE_RX_ACTIVE, "line receive active");
        }
    }
    else if (g_line_active && millis() - g_last_line_byte_ms >= LINE_IDLE_MS)
    {
        g_line_active = false;
        console_out_event(CONTROL_FRAME_EVENT_LINE_RX_IDLE, "line receive idle");
    }
}

void console_task_send_host_frame(const uint8_t *frame, int len)
{
    /* PSRAM, not static data: static data is full on this build (2026-11-14). */
    static uint8_t *out = NULL;
    int n;

    if (len < 0 || len > BYTE_FRAME_MAX)
    {
        return;
    }
    if (out == NULL)
    {
        out = (uint8_t *)heap_caps_malloc(2 + 2 * BYTE_FRAME_MAX, MALLOC_CAP_SPIRAM);
        if (out == NULL)
        {
            return;   /* cannot happen with the board's PSRAM */
        }
    }
    n = byte_frame_encode(frame, len, out);
    /* A connected TCP peer gets the line's frames; USB gets them too only
     * when MIRROR is on. Without a peer, USB as always. Never written to
     * Serial from here: see usb_tx_task.h for why. A drop is counted in the
     * ring that dropped it and shows in STAT. */
    if (wifi_task_wireless() || !wifi_task_take_host_frame(out, n) || wifi_task_mirror())
    {
        (void)usb_tx_task_push(out, n);
    }
}

const uint8_t *console_task_last_frame(int *len, bool *crc_good)
{
    *len = g_last_len;
    *crc_good = g_last_crc_good;
    return g_last_frame;
}

const uint8_t *console_task_last_bad_frame(int index, int *len)
{
    int slot;

    if (g_bad_frames == NULL || index < 0 || index >= g_bad_count)
    {
        *len = 0;
        return NULL;
    }
    /* 0 = newest: one before g_bad_next, then back in time. */
    slot = (g_bad_next - 1 - index + BAD_HISTORY) % BAD_HISTORY;
    *len = g_bad_lens[slot];
    return &g_bad_frames[slot * BYTE_FRAME_MAX];
}

uint32_t console_task_short_frames(void)
{
    return g_line_decoder.stats.short_frames;
}

/* ------------------------------------------------------ host -> line */

/* The shared line encode buffer, 2 + 2 * BYTE_FRAME_MAX + 2 bytes, internal
 * RAM (hot path), from console_task_init(). */
static uint8_t *g_line_encode_buf = NULL;

uint32_t console_task_line_overlong(void)
{
    return g_line_overlong;
}

static int g_esc_count = 0;     /* ESC presses in a row in PACKET_GEN, 3 = back to frames */

/**
 * @brief One byte from the host in PACKET_GEN mode.
 *
 * Same as RC422Dev: three ESC return to FORWARDING; any other byte becomes
 * a frame "01 3F <byte> 00" plus FCS (address 1, SABM with P bit, the byte,
 * a pad), byte-stuffed back to the host. Nothing goes on the line.
 *
 * @param[in] c  Byte from the host.
 */
static void handle_packet_gen_input(uint8_t c)
{
    uint8_t frame[6];
    uint16_t crc = HDLC_CRC_INIT;
    uint16_t fcs;

    if (c == 0x1Bu)
    {
        g_esc_count++;
        if (g_esc_count >= 3)
        {
            g_esc_count = 0;
            g_console_mode = CONSOLE_FORWARDING;
            Serial.println("\r\n*** Switching to FORWARDING mode ***");
        }
        return;
    }
    g_esc_count = 0;

    frame[0] = 0x01u;
    frame[1] = 0x3Fu;
    frame[2] = c;
    frame[3] = 0x00u;
    for (int i = 0; i < 4; i++)
    {
        crc = hdlc_crc_byte(crc, frame[i]);
    }
    fcs = (uint16_t)~crc;
    frame[4] = (uint8_t)(fcs & 0xFFu);
    frame[5] = (uint8_t)(fcs >> 8u);
    console_task_send_host_frame(frame, (int)sizeof(frame));
}

/* Two tasks send frames to the line, console_task (USB) and wifi_task (TCP);
 * the static encode buffer below is shared, so one at a time. */
static SemaphoreHandle_t g_line_mutex = NULL;

static void send_line_frame_locked(const uint8_t *frame, int len, uint8_t *line,
                                   hdlc_encoder *encp, int *np);


void console_task_send_line_frame(const uint8_t *frame, int len)
{
    /* Whole stuffed frame, built first and pushed in one piece: the encoder
     * returns at most 2 bytes per input byte, plus the opening and closing
     * flag and one idle byte. Shared by the two sending tasks under
     * g_line_mutex. */
    uint8_t *line = g_line_encode_buf;
    hdlc_encoder enc;
    int n = 0;

    if (line == NULL)
    {
        g_sent_stats.total_frames++;
        g_sent_stats.bad_frames++;
        return;
    }

    if (g_line_mutex != NULL)
    {
        (void)xSemaphoreTake(g_line_mutex, portMAX_DELAY);
    }
    send_line_frame_locked(frame, len, line, &enc, &n);
    if (g_line_mutex != NULL)
    {
        xSemaphoreGive(g_line_mutex);
    }
}

/**
 * @brief The body of console_task_send_line_frame(), run with the mutex held.
 * @param[in]     frame  Address, control, data and FCS.
 * @param[in]     len    Number of bytes.
 * @param[out]    line   The shared encode buffer.
 * @param[in,out] enc    An encoder to use.
 * @param[out]    n      Scratch for the byte count.
 */
static HOT_PATH_CODE void send_line_frame_locked(const uint8_t *frame, int len, uint8_t *line,
                                                 hdlc_encoder *encp, int *np)
{
    hdlc_encoder &enc = *encp;
    int &n = *np;

    g_sent_stats.total_frames++;
    if (len < 0 || len > BYTE_FRAME_MAX)
    {
        g_sent_stats.bad_frames++;
        return;
    }

    n += hdlc_encoder_open(&enc, &line[n]);
    for (int i = 0; i < len; i++)
    {
        n += hdlc_encoder_write(&enc, frame[i], &line[n]);
    }
    n += hdlc_encoder_close(&enc, &line[n]);
    /* One whole byte of idle ones after the closing flag. The close above
     * pads its last byte with 1..7 ones; when the next frame is already
     * queued, those ones are all that separates two flags, and ISO 13239
     * knows no such fill: between frames the line carries either flags or
     * idle (7 ones or more). A real receiver (RC422Dev, bench 2026-11-08)
     * took exactly six pad ones plus the next flag's first zero for a
     * phantom flag and lost the frame after it, about every second frame.
     * With this byte the gap is always at least 8 ones, which every
     * receiver reads as idle and returns to hunting from. Cost: 8 bit
     * times per frame. */
    line[n++] = HDLC_IDLE;

    if (spi_tx_task_push(line, n) != 0)
    {
        g_sent_stats.bad_frames++;
        return;
    }
    g_sent_stats.ok_frames++;
    g_sent_stats.bytes += len;
}

/* ------------------------------------------------------ the PC's side of the port */

/* Reading the port, control frames, the ESC ESC ESC hatch, the line editor
 * and the USB events are in ../common/host_input.cpp, shared with XMSGGW.
 * Below: what is HDLCGW's own in it. */

/**
 * @brief host_input_config.command_refused: PACKETGEN may not run from a COMMAND
 *        frame. After it the port would stop parsing control frames and
 *        ESC ESC ESC would be the only way back. EXIT is harmless (already
 *        forwarding).
 * @param[in] line  The command line of the frame.
 * @return true when the line was refused (the reason is printed).
 */
static bool refuse_from_frame(const char *line)
{
    if (strncasecmp(line, "PACKETGEN", 9) == 0)
    {
        console_out_println("PACKETGEN is not available through a control frame; "
                            "use the text console.");
        return true;
    }
    return false;
}

/**
 * @brief host_input_config.data_frame: a frame from the PC that is not a control
 *        frame goes onto the line as-is, the host supplies the FCS.
 * @param[in] frame  The frame, unstuffed.
 * @param[in] len    Its length.
 */
static HOT_PATH_CODE void take_host_data_frame(const uint8_t *frame, int len)
{
    if (wifi_task_wireless())
    {
        /* WIRELESS ON: the TCP peer stands in for the cable. With no peer
         * the frame is lost, as on a line with no cable in it. */
        static uint8_t *peer_out = NULL;   /* PSRAM: static data is full on this build */

        if (peer_out == NULL)
        {
            peer_out = (uint8_t *)heap_caps_malloc(2 + 2 * BYTE_FRAME_MAX, MALLOC_CAP_SPIRAM);
        }
        if (peer_out != NULL)
        {
            int n = byte_frame_encode(frame, len, peer_out);

            (void)wifi_task_take_host_frame(peer_out, n);
        }
    }
    else
    {
        console_task_send_line_frame(frame, len);
    }
}

/* What HDLCGW gives the shared host input code (../common/host_input.h).
 * "state" in caps: this firmware answers the STATE frame. The banner's second
 * line: a first-time user has nothing else to go by (Ronny, 2026-12-22); the PC
 * tool waits for the prompt, not for this text. */
static const host_input_config HOST_INPUT = {
    "cmd,log,stat,event,clock,wifi,state",
    __DATE__ " " __TIME__,
    1024,
    "\r\n*** Debug console. EXIT returns to forwarding. ***\r\n"
    "HELP lists the commands, STATUS shows the health.",
    &ASK_OPS,
    commands_process,
    commands_state_text,
    refuse_from_frame,
    take_host_data_frame,
    console_task_show_prompt,    /* console_ready: straight to the prompt */
    console_task_show_prompt,
    NULL,                        /* typed: the shared line editor runs the commands */
    handle_packet_gen_input,
    NULL,                        /* host_lost: nothing of HDLCGW's own */
};

void console_task_init(void)
{
    host_input_init(&HOST_INPUT);
    g_line_mutex = xSemaphoreCreateMutex();
    /* PSRAM first, internal heap as fallback; NULL leaves INSPECT BAD empty. */
    g_bad_frames = (uint8_t *)heap_caps_malloc(BAD_HISTORY * BYTE_FRAME_MAX, MALLOC_CAP_SPIRAM);
    if (g_bad_frames == NULL)
    {
        g_bad_frames = (uint8_t *)malloc(BAD_HISTORY * BYTE_FRAME_MAX);
    }
    /* Line side, hot path: internal RAM only. NULL leaves the line closed
     * both ways (frames are counted as bad), which STAT shows. */
    g_line_frame.frame = (uint8_t *)heap_caps_malloc(BYTE_FRAME_MAX,
                                                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    g_line_encode_buf = (uint8_t *)heap_caps_malloc(2 + 2 * BYTE_FRAME_MAX + 2,
                                                    MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    /* Copies: PSRAM first, internal heap as fallback. */
    g_last_frame = (uint8_t *)heap_caps_malloc(BYTE_FRAME_MAX, MALLOC_CAP_SPIRAM);
    if (g_last_frame == NULL)
    {
        g_last_frame = (uint8_t *)malloc(BYTE_FRAME_MAX);
    }
}

/** Microseconds the console loop spent draining the line RX ring since boot
 *  (wrap after 71 min; read as deltas). Added 2026-11-09 to measure where the
 *  time goes in two-way runs at 983000. The time spent on host input is
 *  host_input_us(). */
static volatile uint32_t g_line_drain_us = 0;

/**
 * @brief Microseconds spent draining and decoding the line RX ring since boot.
 * @return The count; wraps, read as a delta.
 */
uint32_t console_task_line_drain_us(void)
{
    return g_line_drain_us;
}


void console_task_show_prompt(void)
{
    int rx_len = ring_buffer_length(&g_rx_buffer);
    int tx_len = ring_buffer_length(&g_tx_buffer);

    if (rx_len > 0 || tx_len > 0)
    {
        Serial.printf("[%d:%d]", rx_len, tx_len);
    }
    /* "HDLC# " (Ronny, 2026-11-12; was "# "). As before, "@" takes the
     * place of "#" while HDLC decoding is on, and ">" follows while ECHO is on. */
    Serial.print(g_hdlc_mode ? "HDLC@" : "HDLC#");
    if (g_echo_enabled)
    {
        Serial.print(">");
    }
    Serial.print(" ");
}

void console_task_run(void *params)
{
    (void)params;

    hdlc_decoder_reset(&g_line_decoder);
    g_line_frame.len = 0;
    host_input_begin();

    while (true)
    {
        int64_t t1;
        int64_t t2;

        host_input_pass();
        t1 = esp_timer_get_time();
        handle_line_bytes();
        t2 = esp_timer_get_time();
        g_line_drain_us = g_line_drain_us + (uint32_t)(t2 - t1);

        host_input_housekeeping();
        usb_rx_poll();
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}
