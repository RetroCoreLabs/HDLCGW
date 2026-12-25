/**************************************************************************
** CONSOLE_TASK - the USB serial port: control frames or a text console  **
**                                                                       **
** Reading the port, the control frames (HELLO, COMMAND, STATE,          **
** LOG_LEVEL, STAT_PUSH, PING), the ESC ESC ESC hatch to the text        **
** console, the line editor for the board's questions, the USB           **
** disconnect and overflow events, read-gap timing and the STAT push     **
** timer are in ../common/host_input.cpp, one copy for both firmwares    **
** (since 2026-12-25; before that this file held a copy of HDLCGW's).    **
** Here: what XMSGGW gives that code, the hand-over of the port to the   **
** shared console (gw_console.cpp), and the jobs commands post to this   **
** task. Nothing here forwards host frames to the line: the node does    **
** the talking (node_task.cpp).                                          **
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
#include "../common/host_input.h"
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
        host_input_mode_changed();   /* the frame decoder starts clean; the host is told */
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

/* ------------------------------------------------------ the PC's side of the port */

/* Reading the port, control frames, the ESC ESC ESC hatch, the line editor for
 * the board's questions and the USB events are in ../common/host_input.cpp,
 * shared with HDLCGW. Below: what is XMSGGW's own in it. */

/** @brief host_input_config.console_ready: no question waits (any more), so the port goes
 *         to the shared console (gw_console.cpp), which telnet users get too. */
static void open_usb_console(void)
{
    g_usb_open_wanted = true;
}

/**
 * @brief host_input_config.typed: a key for the shared console. The node task edits the
 *        line and runs it; a full buffer drops the key (the node task empties it every pass).
 * @param[in] c  The key.
 */
static void pass_key_on(char c)
{
    if (g_usb_typed != NULL)
    {
        (void)xStreamBufferSend(g_usb_typed, &c, 1, 0);
    }
}

/** @brief host_input_config.host_lost: the PC closed the port. A text console that was open
 *         ends: back to frames, and gw_console.cpp ends the console place. */
static void end_usb_console(void)
{
    if (g_console_mode == CONSOLE_DEBUG)
    {
        g_console_mode = CONSOLE_FORWARDING;
        g_usb_open_wanted = false;
        g_usb_lost = true;
    }
}

/* What XMSGGW gives the shared host input code (../common/host_input.h). "state" in caps:
 * this firmware answers the STATE frame. No data_frame: the node, not the host, talks to
 * the line here, so a frame that is no control frame is counted (host_input_dropped()). */
static const host_input_config HOST_INPUT = {
    "cmd,log,stat,event,clock,state",
    __DATE__ " " __TIME__,
    256,
    "\r\n*** XMSGGW text console. HELP lists the commands, EXIT returns to frames. ***",
    &ASK_OPS,
    commands_process,
    commands_state_text,
    NULL,                        /* command_refused: every command may run from a frame */
    NULL,                        /* data_frame */
    open_usb_console,
    console_task_show_prompt,
    pass_key_on,
    NULL,                        /* other_mode: there is no packet generator */
    end_usb_console,
};

void console_task_run(void *params)
{
    (void)params;

    host_input_init(&HOST_INPUT);
    g_usb_typed = xStreamBufferCreate(USB_TYPED_MAX, 1);
    g_job_text = (char *)heap_caps_calloc(1, JOB_TEXT_MAX, MALLOC_CAP_SPIRAM);
    host_input_begin();

    while (true)
    {
        host_input_pass();
        host_input_housekeeping();
        handle_usb_closed();
        run_job();
        usb_rx_poll();
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}
