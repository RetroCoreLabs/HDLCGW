/**************************************************************************
** COMMANDS - text commands, typed or sent in a COMMAND control frame    **
**                                                                       **
** The same table and handlers as HDLCGW commands.cpp for what applies   **
** to a gateway that runs its own node (HELP, BAUD, CLOCK, TASK, INFO,   **
** STAT, LOG, RESET, INSPECT, EXIT), plus NODE and LINK. HDLCGW's        **
** frame-sending and test commands are left out: here the node, not a    **
** person, talks to the line.                                            **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#include "commands.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <Arduino.h>
#include <esp_heap_caps.h>

#include "libhdlc/hdlc.h"
#include "libhdlc/esp32s2/spi_rx_task.h"
#include "libhdlc/esp32s2/spi_tx_task.h"

#include "console_out.h"
#include "console_task.h"
#include "gw_console.h"
#include "node_task.h"
#include "names.h"
#include "settings.h"
#include "telnet_task.h"
#include "usb_tx_task.h"
#include "users.h"
#include "../common/board.h"

/* Same limits as HDLCGW: 983000 is the most the SPI clock divider gives
 * cleanly; the design rate is 307200. */
#define MIN_BIT_RATE     BOARD_RATE_MIN
#define MAX_BIT_RATE     BOARD_RATE_MAX
#define DEFAULT_BIT_RATE BOARD_RATE_DEFAULT

static void handle_help(const char *args);
static void handle_baud(const char *args);
static void handle_tz(const char *args);
static void handle_clock(const char *args);
static void handle_task(const char *args);
static void handle_info(const char *args);
static void handle_stat(const char *args);
static void handle_log(const char *args);
static void handle_reset(const char *args);
static void handle_download(const char *args);
static void handle_firmware(const char *args);
static void handle_inspect(const char *args);
static void handle_exit(const char *args);
static void handle_node(const char *args);
static void handle_link(const char *args);
static void handle_reach(const char *args);
static void handle_term(const char *args);
static void handle_wifi(const char *args);
static void handle_ttyp(const char *args);
static void handle_parity(const char *args);
static void handle_alias(const char *args);
static void handle_cores(const char *args);

/* Help text: "USAGE - what it does". The console core shows the part after
 * " - " in plain HELP and the whole text in HELP <command> (commands_shared_info). */
static const command COMMANDS[] =
{
    { "HELP",    "HELP - All commands",                                         handle_help },
    { "STAT",    "STAT - Line, link, node and USB counters",                    handle_stat },
    { "NODE",    "NODE [n] - Show or store our node number (used after RESET)", handle_node },
    { "LINK",    "LINK START|STOP - Start the XMSG link, or take it down",      handle_link },
    { "REACH",   "REACH - Ask the peer whether it is there; STAT shows the answer", handle_reach },
    { "TERM",    "TERM CONNECT <system>|TYPE <text>|SHOW|STATUS|HANGUP - A terminal session "
                 "to a SINTRAN system, from the USB console",                   handle_term },
    { "WIFI",    "WIFI [STATUS]|SCAN|SETUP|SHOW|SSID <name>|PASS <password>|CONNECT - The "
                 "WiFi network: state, list, pick from a list, set, join",                    handle_wifi },
    { "TTYP",    "TTYP [n] - Terminal type for new sessions (0 default, 93 = TDV 2200)", handle_ttyp },
    { "PARITY",  "PARITY [ON|OFF] - Even parity on typed keys for new sessions (ON default)",
      handle_parity },
    { "ALIAS",   "ALIAS [<name> <system number>|DEL <name>] - Extra system names CONNECT knows",
      handle_alias },
    { "BAUD",    "BAUD <bit/s>|MAX|DEFAULT - Line speed (stored, shared with HDLCGW)", handle_baud },
    { "TZ",      "TZ [<posix zone>|DEFAULT] - Time zone for the date and time (stored, shared with "
                 "HDLCGW; default CET)",                                         handle_tz },
    { "CLOCK",   "CLOCK ON|OFF - Run or stop the line clock",                   handle_clock },
    { "CORES",   "CORES [FLOAT|LINE1|LINE0|DEFAULT] - Which CPU core the tasks run on (two-core chips; after RESET)",
      handle_cores },
    { "INSPECT", "INSPECT [BAD [0..3]] - The last frame, or one of the 4 newest bad frames, in hex",
      handle_inspect },
    { "LOG",     "LOG [0..5] - How much the gateway logs: 0 off, 1 errors ... 5 everything",
      handle_log },
    { "TASK",    "TASK - The running tasks and their free stack",               handle_task },
    { "INFO",    "INFO - Build, chip and memory",                               handle_info },
    { "RESET",   "RESET - Restart the gateway; every session ends",             handle_reset },
    { "DOWNLOAD", "DOWNLOAD - Restart into the ROM download mode (USB 303A:0002) to write a new "
                  "firmware with no button; needs RST afterwards to run",       handle_download },
    { "FIRMWARE", "FIRMWARE [SWITCH] - Show both firmware slots, or restart into HDLCGW",
      handle_firmware },
    { "EXIT",    "EXIT - Leave the text console, back to control frames",       handle_exit },
};

#define NUM_COMMANDS ((int)(sizeof(COMMANDS) / sizeof(COMMANDS[0])))

/**
 * @brief HELP command.
 * @param[in] args  Unused.
 */
static void handle_help(const char *args)
{
    (void)args;
    console_out_println("Available commands:");
    for (int i = 0; i < NUM_COMMANDS; i++)
    {
        console_out_printf("  %s\r\n", COMMANDS[i].help);   /* the help starts with the usage */
    }
}

/**
 * @brief Set and store the transmit bit rate.
 * @param[in] rate  Bits per second.
 * @return true when in range and set.
 */
static bool set_bit_rate(uint32_t rate)
{
    if (rate < MIN_BIT_RATE || rate > MAX_BIT_RATE)
    {
        console_out_printf("Bit rate must be %u..%u.\r\n", (unsigned)MIN_BIT_RATE,
                           (unsigned)MAX_BIT_RATE);
        return false;
    }
    spi_tx_task_set_bit_rate(rate);
    if (board_set_rate(rate) != 0)
    {
        console_out_println("Rate set, but could not be stored.");
    }
    return true;
}

/**
 * @brief TZ command: show, set or reset the time zone both firmwares use for the date and
 *        time. A POSIX TZ string, for example CET-1CEST,M3.5.0,M10.5.0/3 (the default) or
 *        GMT0BST,M3.5.0/1,M10.5.0. Stored, so it survives RESET and is the same in HDLCGW.
 * @param[in] args  The zone, DEFAULT, or NULL / empty to show.
 */
static void handle_tz(const char *args)
{
    char tz[BOARD_TZ_SIZE];

    if (args != NULL && *args != '\0')
    {
        const char *use = (strcasecmp(args, "DEFAULT") == 0) ? "" : args;
        if (board_set_timezone(use) != 0)
        {
            console_out_printf("The zone could not be stored (at most %u characters).\r\n",
                               (unsigned)(BOARD_TZ_SIZE - 1u));
            return;
        }
    }
    board_timezone(tz, sizeof tz);
    console_out_printf("Time zone: %s\r\n", tz);
}

/** @brief The BAUD options, in words: what each form does and the limits. */
static void baud_help(void)
{
    console_out_println("BAUD sets the clock this board SENDS on the line. The receive side follows");
    console_out_println("whatever clock the far end sends, so it needs no setting.");
    console_out_println("  BAUD            show the rate now");
    console_out_printf("  BAUD <bit/s>    any whole number from %u to %u, for example BAUD 307200\r\n",
                       (unsigned)MIN_BIT_RATE, (unsigned)MAX_BIT_RATE);
    console_out_printf("  BAUD MAX        %u, the most the chip's clock divider gives\r\n",
                       (unsigned)MAX_BIT_RATE);
    console_out_printf("  BAUD DEFAULT    %u\r\n", (unsigned)DEFAULT_BIT_RATE);
    console_out_println("  BAUD HELP       this text");
    console_out_println("The design rate is 307200. The rate is stored and used by HDLCGW and XMSGGW alike.");
}

/**
 * @brief BAUD command. Sets the TRANSMIT clock only; the receiver follows
 *        whatever clock the far end sends. Stored, so it survives RESET.
 * @param[in] args  Rate, MAX, DEFAULT, HELP, or NULL to show.
 */
static void handle_baud(const char *args)
{
    uint32_t rate;

    if (args == NULL || *args == '\0')
    {
        console_out_printf("Current baud rate: %u\r\n", (unsigned)spi_tx_task_bit_rate());
        console_out_println("BAUD HELP lists the options.");
        return;
    }
    if (strcasecmp(args, "HELP") == 0 || strcmp(args, "?") == 0)
    {
        baud_help();
        return;
    }
    if (strcasecmp(args, "MAX") == 0)
    {
        rate = MAX_BIT_RATE;
    }
    else if (strcasecmp(args, "DEFAULT") == 0)
    {
        rate = DEFAULT_BIT_RATE;
    }
    else
    {
        char *end = NULL;
        unsigned long value = strtoul(args, &end, 10);
        if (end == args || *end != '\0')
        {
            console_out_println("Not a number, MAX, DEFAULT or HELP.");
            baud_help();
            return;
        }
        rate = (uint32_t)value;
    }
    if (set_bit_rate(rate))
    {
        console_out_printf("Baud rate set to %u\r\n", (unsigned)spi_tx_task_bit_rate());
    }
}

/**
 * @brief CLOCK command: run or stop the transmit clock.
 * @param[in] args  ON, OFF, or NULL to show.
 */
static void handle_clock(const char *args)
{
    if (args == NULL || *args == '\0')
    {
        console_out_printf("Transmit clock is %s\r\n", spi_tx_task_clock_enabled() ? "ON" : "OFF");
    }
    else if (strcasecmp(args, "ON") == 0)
    {
        spi_tx_task_set_clock_enabled(true);
        console_out_println("Transmit clock ON.");
    }
    else if (strcasecmp(args, "OFF") == 0)
    {
        spi_tx_task_set_clock_enabled(false);
        console_out_println("Transmit clock OFF: line quiet, frames wait until CLOCK ON.");
    }
    else
    {
        console_out_println("Usage: CLOCK ON|OFF");
    }
}

/**
 * @brief CORES command: show or store where the tasks are made on a chip with two cores
 *        (cores.h says what each setting does). A task's core is chosen when it is made, so a
 *        new setting is used after RESET.
 * @param[in] args  FLOAT, LINE1, LINE0, DEFAULT, or NULL to show.
 */
static void handle_cores(const char *args)
{
    if (args != NULL && *args != '\0')
    {
        int mode = (strcasecmp(args, "DEFAULT") == 0) ? -1 : cores_parse(args);
        if (mode == -1 && strcasecmp(args, "DEFAULT") != 0)
        {
            console_out_println("Usage: CORES [FLOAT|LINE1|LINE0|DEFAULT]");
            return;
        }
        if (board_set_cores(mode) != 0)
        {
            console_out_println("Could not store the core setting.");
            return;
        }
    }
    console_out_printf("Core setting %s, tasks of this run made with %s; this chip has %d core(s)%s.\r\n",
                       cores_name(board_cores()), cores_name(board_cores_active()),
                       (int)SOC_CPU_CORES_NUM,
                       (board_cores() != board_cores_active()) ? "; RESET to use the new setting" : "");
    console_out_println("FLOAT: FreeRTOS chooses. LINE1: line and node on core 1, the rest and WiFi on core 0.");
    console_out_println("LINE0: line and node on core 0, the rest on core 1. One-core chips ignore it.");
}

/**
 * @brief TASK command: every FreeRTOS task with its least free stack.
 * @param[in] args  Unused.
 */
static void handle_task(const char *args)
{
    UBaseType_t count = uxTaskGetNumberOfTasks();
    TaskStatus_t *status = (TaskStatus_t *)malloc(count * sizeof(TaskStatus_t));

    (void)args;
    if (status == NULL)
    {
        console_out_println("Out of memory");
        return;
    }
    configRUN_TIME_COUNTER_TYPE total = 0;
    count = uxTaskGetSystemState(status, count, &total);

    console_out_println("Task Name    State    Priority   Stack    Task ID  Run us");
    console_out_println("------------------------------------------------------------");
    for (UBaseType_t i = 0; i < count; i++)
    {
        console_out_printf("%-12s %-8d %-10u %-8u %-8u %u\r\n", status[i].pcTaskName,
                           (int)status[i].eCurrentState, (unsigned)status[i].uxCurrentPriority,
                           (unsigned)status[i].usStackHighWaterMark,
                           (unsigned)status[i].xTaskNumber, (unsigned)status[i].ulRunTimeCounter);
    }
    console_out_printf("Total run us %u\r\n", (unsigned)total);
    free(status);
}

/**
 * @brief INFO command: build, chip, memory, and what the node takes.
 * @param[in] args  Unused.
 */
static void handle_info(const char *args)
{
    node_status st;

    (void)args;
    node_task_get_status(&st);
    console_out_printf("XMSGGW %s, build %s %s\r\n", XMSGGW_VERSION, __DATE__, __TIME__);
    board_print_restart(console_out_print);
    board_print_time(console_out_print);
    console_out_printf("FreeRTOS version: %s\r\n", tskKERNEL_VERSION_NUMBER);
    console_out_printf("ESP-IDF: %s\r\n", ESP.getSdkVersion());
    board_print_hardware(console_out_print);
    console_out_printf("XMSG node: %u bytes of static RAM\r\n", (unsigned)st.node_bytes);
}

/**
 * @brief STAT command: the node, the line and the USB port.
 * @param[in] args  Unused.
 */
static void handle_stat(const char *args)
{
    node_status st;
    spi_rx_task_stats rx;

    (void)args;
    node_task_get_status(&st);
    spi_rx_task_get_stats(&rx);

    if (st.own_node == 0)
    {
        console_out_println("Node: not set (NODE <n>, then RESET)");
    }
    else
    {
        console_out_printf("Node %u, LAPB state %d, %s%s, peer %ld\r\n", (unsigned)st.own_node,
                           st.lapb_state, st.up ? "up" : "down", st.ready ? ", ready" : "",
                           (long)st.peer_node);
    }
    console_out_printf("XMSG: datagrams in %u, out %u, bad headers %u\r\n",
                       (unsigned)st.datagrams_in, (unsigned)st.datagrams_out,
                       (unsigned)st.bad_headers);
    console_out_printf("Reachability: we sent %u, peer answered %u, peer asked us %u\r\n",
                       (unsigned)st.resyncs_asked, (unsigned)st.resyncs_done,
                       (unsigned)st.reach_in);
    console_out_printf("Line %u bit/s, clock %s\r\n", (unsigned)spi_tx_task_bit_rate(),
                       spi_tx_task_clock_enabled() ? "on" : "off");
    console_out_printf("  sent     %u frames, %u bytes; transmit ring full %u times\r\n",
                       (unsigned)st.frames_out, (unsigned)st.bytes_out, (unsigned)st.tx_full);
    console_out_printf("  received %u good frames, %u bytes\r\n", (unsigned)st.frames_in,
                       (unsigned)st.bytes_in);
    console_out_printf("  bad: FCS %u, odd bits %u, too long %u, aborts %u, short runs %u\r\n",
                       (unsigned)st.bad_crc, (unsigned)st.odd_bits, (unsigned)st.too_long,
                       (unsigned)st.aborts, (unsigned)st.short_frames);
    console_out_printf("  receive: bytes %u, FIFO overruns %u, DMA errors %u, ring overflow %u, "
                       "longest gap %u us\r\n",
                       (unsigned)rx.bytes, (unsigned)rx.fifo_full, (unsigned)rx.dma_errors,
                       (unsigned)rx.overflow, (unsigned)rx.pass_gap_max_us);
    console_out_printf("USB: in %u bytes, core dropped %u, host frames not control %u, "
                       "too long %u; out dropped %u\r\n",
                       (unsigned)console_task_usb_rx_bytes(),
                       (unsigned)console_task_usb_rx_dropped(),
                       (unsigned)console_task_host_dropped(),
                       (unsigned)console_task_host_overlong(), (unsigned)usb_tx_task_dropped());
    console_out_printf("Node task: least stack free %u bytes\r\n", (unsigned)st.stack_free);
    /* A login runs the password hash in the node task: while it runs the line is not served.
     * USERS_ITERATIONS rounds; the time of the last one is shown (0 = none yet). */
    console_out_printf("Password hash (%u rounds): last run %u ms, in the node task\r\n",
                       (unsigned)USERS_ITERATIONS, (unsigned)users_last_hash_ms());
    /* Where the node task's time goes: average and longest microseconds one pass spends in each
     * part, and the share of the time it is busy (a pass that finds nothing to do sleeps 1 tick). */
    {
        static const char *const SECT[NODE_SECTS] = { "decode", "term", "names", "console",
                                                     "files", "tick", "status" };
        console_out_printf("Node task: %u passes, busy %u.%u%% of its time; us per pass avg/max:\r\n",
                           (unsigned)st.passes,
                           (unsigned)((st.up_us > 0u) ? (uint32_t)((uint64_t)st.busy_us * 100u / st.up_us) : 0u),
                           (unsigned)((st.up_us > 0u) ? (uint32_t)((uint64_t)st.busy_us * 1000u / st.up_us % 10u) : 0u));
        for (int k = 0; k < NODE_SECTS; k++)
        {
            console_out_printf("  %-8s %u / %u\r\n", SECT[k], (unsigned)st.sect_avg_us[k],
                               (unsigned)st.sect_max_us[k]);
        }
    }
}

/**
 * @brief LOG command: show or set the log level (the same level the
 *        LOG_LEVEL control frame sets).
 * @param[in] args  0..5, or NULL to show.
 */
static void handle_log(const char *args)
{
    static const char *const NAMES[] = { "OFF", "ERROR", "WARN", "INFO", "DEBUG", "TRACE" };

    if (args != NULL && *args != '\0')
    {
        char *end = NULL;
        unsigned long value = strtoul(args, &end, 10);
        if (end == args || *end != '\0' || value > CONTROL_FRAME_LOG_TRACE)
        {
            console_out_println("Usage: LOG [0..5]");
            return;
        }
        g_console_out_log_level = (uint8_t)value;
    }
    console_out_printf("Log level %u (%s)\r\n", (unsigned)g_console_out_log_level,
                       NAMES[g_console_out_log_level]);
}

/**
 * @brief RESET command: flush the reply so the host sees it, then restart.
 * @param[in] args  Unused.
 */
/**
 * @brief FIRMWARE command: show what both slots hold, or (SWITCH) restart
 *        into the other one (../common/board.h).
 * @param[in] args  NULL / empty, or SWITCH.
 */
static void handle_firmware(const char *args)
{
    char text[512];

    if (args == NULL || *args == '\0')
    {
        board_firmware_report(text, sizeof text);
        console_out_printf("%s", text);
        return;
    }
    if (strcasecmp(args, "SWITCH") != 0)
    {
        console_out_println("Usage: FIRMWARE [SWITCH]");
        return;
    }
    if (board_firmware_switch(text, sizeof text) != 0)
    {
        console_out_printf("%s", text);
        return;
    }
    console_out_printf("%s", text);
    console_out_flush();
    gw_console_restart();   /* telnet users are told and closed first, then the board restarts */
}

/**
 * @brief DOWNLOAD command (admin on telnet): restart into the ROM download mode, so a new
 *        firmware can be written over USB without holding 0 and pressing RST. Telnet users are
 *        told and closed first (gw_console_restart_download).
 * @param[in] args  Unused.
 */
static void handle_download(const char *args)
{
    (void)args;
    console_out_println("Restarting into the download mode; the board then shows as USB 303A:0002.");
    console_out_flush();
    gw_console_restart_download();
}

static void handle_reset(const char *args)
{
    (void)args;
    console_out_println("Resetting...");
    console_out_flush();
    gw_console_restart();   /* telnet users are told and closed first, then the board restarts */
}

/**
 * @brief Print a frame: control field, length, FCS verdict, bytes eight per
 *        line. The same layout as HDLCGW INSPECT.
 * @param[in] frame     Frame bytes, FCS included.
 * @param[in] len       Number of bytes, at least 2.
 * @param[in] crc_good  Whether the FCS matched.
 */
static void print_frame(const uint8_t *frame, int len, bool crc_good)
{
    int data_len = len - 2;
    uint16_t fcs = (uint16_t)(frame[len - 2] | (frame[len - 1] << 8u));
    hdlc_control_field f = hdlc_decode_control(frame[1]);

    console_out_printf("Frame type %s, %s, P/F %d", hdlc_frame_type_name(f.type), f.name,
                       f.poll_final ? 1 : 0);
    if (f.type == HDLC_FRAME_I)
    {
        console_out_printf(", N(S) %d", f.ns);
    }
    if (f.type == HDLC_FRAME_I || f.type == HDLC_FRAME_S)
    {
        console_out_printf(", N(R) %d", f.nr);
    }
    console_out_println();
    console_out_printf("Length %d without FCS, FCS 0x%04X", data_len, fcs);
    if (crc_good)
    {
        console_out_println(" [OK]");
    }
    else
    {
        uint16_t crc = HDLC_CRC_INIT;
        for (int i = 0; i < data_len; i++)
        {
            crc = hdlc_crc_byte(crc, frame[i]);
        }
        console_out_printf(" [NOT OK (Correct=0x%04X)]\r\n", (uint16_t)~crc);
    }
    for (int i = 0; i < data_len; i++)
    {
        console_out_printf("0x%02X ", frame[i]);
        if ((i + 1) % 8 == 0)
        {
            console_out_println();
        }
    }
    console_out_println();
}

/**
 * @brief INSPECT command: the last frame off the line, or INSPECT BAD [n],
 *        the n-th newest one whose FCS was bad.
 * @param[in] args  NULL, or BAD [0..3].
 */
static void handle_inspect(const char *args)
{
    int len;
    bool crc_good;
    const uint8_t *frame;

    if (args != NULL && strncasecmp(args, "BAD", 3) == 0)
    {
        int index = 0;
        const char *rest = args + 3;

        while (*rest == ' ')
        {
            rest++;
        }
        if (*rest != '\0')
        {
            char *end = NULL;
            unsigned long value = strtoul(rest, &end, 10);
            if (end == rest || *end != '\0' || value > 3u)
            {
                console_out_println("Use INSPECT BAD [0..3], 0 = newest.");
                return;
            }
            index = (int)value;
        }
        frame = node_task_last_bad_frame(index, &len);
        if (len < 2)
        {
            console_out_printf("No bad frame %d received yet\r\n", index);
            return;
        }
        console_out_printf("Bad frame %d (0 = newest):\r\n", index);
        print_frame(frame, len, false);
        return;
    }

    frame = node_task_last_frame(&len, &crc_good);
    if (len < 2)
    {
        console_out_println("No frame received yet");
        return;
    }
    print_frame(frame, len, crc_good);
}

/**
 * @brief EXIT command: back to control frames.
 * @param[in] args  Unused.
 */
static void handle_exit(const char *args)
{
    (void)args;
    console_out_println("Leaving the text console...");
    g_console_mode = CONSOLE_FORWARDING;
}

/**
 * @brief NODE command: show or store our node number.
 * @param[in] args  1..65535, or NULL to show.
 */
static void handle_node(const char *args)
{
    node_status st;

    if (args == NULL || *args == '\0')
    {
        node_task_get_status(&st);
        console_out_printf("Stored node number %u, running as %u (0 = not set)\r\n",
                           (unsigned)settings_node(), (unsigned)st.own_node);
        return;
    }
    char *end = NULL;
    unsigned long value = strtoul(args, &end, 10);
    if (end == args || *end != '\0' || value == 0 || value > 65535u)
    {
        console_out_println("NODE takes a number from 1 to 65535.");
        return;
    }
    if (settings_set_node((uint16_t)value) != 0)
    {
        console_out_println("Could not store the node number.");
        return;
    }
    console_out_printf("Node number %u stored; RESET to use it.\r\n", (unsigned)value);
}

/**
 * @brief LINK command: start the link (SABM) or take it down (DISC).
 * @param[in] args  START or STOP.
 */
static void handle_link(const char *args)
{
    if (args != NULL && strcasecmp(args, "START") == 0)
    {
        node_task_request_start();
        console_out_println("Link start asked for.");
    }
    else if (args != NULL && strcasecmp(args, "STOP") == 0)
    {
        node_task_request_stop();
        console_out_println("Link stop asked for.");
    }
    else
    {
        console_out_println("Usage: LINK START|STOP");
    }
}

/**
 * @brief REACH command: queue a reachability request to the peer. The node
 *        task sends it on its next pass once the peer number is known.
 * @param[in] args  Unused.
 */
static void handle_reach(const char *args)
{
    node_status st;

    (void)args;
    node_task_get_status(&st);
    if (!st.up || st.peer_node < 0)
    {
        console_out_println("The link is not up (or the peer is not known yet); nothing sent.");
        return;
    }
    node_task_request_reach();
    console_out_printf("Reachability request to node %ld queued (nothing new is sent while an "
                       "earlier one waits for its answer). Before it: sent %u, answered %u.\r\n", (long)st.peer_node, (unsigned)st.resyncs_asked,
                       (unsigned)st.resyncs_done);
}

/**
 * @brief Print the host text collected since the last SHOW. Bit 7 is
 *        cleared for display (a host may send parity); control bytes other
 *        than CR, LF, BS and TAB are shown as <xx>.
 */
static void term_show(void)
{
    uint8_t buf[128];
    int n;
    int total = 0;

    while ((n = term_read(TERM_CONSOLE_SLOT, buf, (int)sizeof buf)) > 0)
    {
        for (int i = 0; i < n; i++)
        {
            uint8_t c = (uint8_t)(buf[i] & 0x7Fu);
            if (c >= 32u || c == '\r' || c == '\n' || c == '\b' || c == '\t')
            {
                char s[2] = { (char)c, '\0' };
                console_out_print(s);
            }
            else
            {
                console_out_printf("<%02X>", (unsigned)c);
            }
        }
        total += n;
    }
    console_out_printf("\r\n[%d bytes of host text]\r\n", total);
}

/**
 * @brief TERM command: one terminal session to a system on the peer.
 * @param[in] args  CONNECT <system>, TYPE <text> (CR added), SHOW, STATUS
 *                  or HANGUP.
 */
static void handle_term(const char *args)
{
    if (args == NULL)
    {
        args = "";
    }
    if (strncasecmp(args, "CONNECT", 7) == 0)
    {
        const char *sys = args + 7;
        while (*sys == ' ')
        {
            sys++;
        }
        if (*sys == '\0')
        {
            console_out_println("Usage: TERM CONNECT <system number or alias>, e.g. TERM CONNECT 100");
        }
        else if (int rc = term_open(TERM_CONSOLE_SLOT, sys, NULL); rc == -2)
        {
            console_out_printf("%s is not a system number, and not an alias (ALIAS lists them).\r\n",
                               sys);
        }
        else if (rc != 0)
        {
            console_out_println("Not started: a session is open, or the name is too long.");
        }
        else
        {
            console_out_printf("Connect to %s asked for; TERM STATUS and TERM SHOW follow it.\r\n",
                               sys);
        }
    }
    else if (strncasecmp(args, "TYPE", 4) == 0)
    {
        const char *text = args + 4;
        uint8_t line[200];
        int len;
        if (*text == ' ')
        {
            text++;
        }
        len = (int)strlen(text);
        if (len > (int)sizeof line - 1)
        {
            len = (int)sizeof line - 1;
        }
        memcpy(line, text, (size_t)len);
        line[len++] = '\r';
        int took = term_type(TERM_CONSOLE_SLOT, line, len);
        if (took < 0)
        {
            console_out_println("No session open.");
        }
        else
        {
            console_out_printf("%d of %d bytes queued (CR included).\r\n", took, len);
        }
    }
    else if (strcasecmp(args, "SHOW") == 0)
    {
        term_show();
    }
    else if (strcasecmp(args, "HANGUP") == 0)
    {
        term_hangup(TERM_CONSOLE_SLOT);
        console_out_println("Hangup asked for.");
    }
    else if (strcasecmp(args, "STATUS") == 0 || *args == '\0')
    {
        term_status ts;
        term_get_status(TERM_CONSOLE_SLOT, &ts);
        console_out_printf("Session %s, error %d, %s; host text in %u bytes (lost %u), typed out "
                           "%u bytes, %d waiting\r\n",
                           ts.state, ts.error, ts.may_type ? "may type" : "may not type",
                           (unsigned)ts.bytes_in, (unsigned)ts.lost_in, (unsigned)ts.bytes_out,
                           ts.queued_out);
    }
    else
    {
        console_out_println("Usage: TERM CONNECT <system>|TYPE <text>|SHOW|STATUS|HANGUP");
    }
}

/**
 * @brief WIFI command. Only WIFI SHOW prints the password (USB console only).
 * @param[in] args  STATUS (or nothing), SSID <name>, PASS <password> or
 *                  CONNECT (read the settings again and join).
 */
static void handle_wifi(const char *args)
{
    if (args == NULL || *args == '\0' || strcasecmp(args, "STATUS") == 0)
    {
        telnet_task_stats ts;
        char ssid[BOARD_SSID_SIZE];
        char pass[BOARD_PASS_SIZE];
        int src = board_wifi(ssid, pass);
        telnet_task_get_stats(&ts);
        memset(pass, 0, sizeof pass);
        if (src < 0)
        {
            console_out_println("WiFi: no network stored (WIFI SSID <name>, WIFI PASS <p>, "
                                "WIFI CONNECT)");
        }
        else
        {
            console_out_printf("WiFi network %s (shared with HDLCGW), %s", ssid,
                               ts.wifi_up ? "joined" : "not joined");
            if (ts.wifi_up)
            {
                console_out_printf(", ip %u.%u.%u.%u, rssi %d dBm",
                                   (unsigned)(ts.ip & 0xFFu), (unsigned)((ts.ip >> 8u) & 0xFFu),
                                   (unsigned)((ts.ip >> 16u) & 0xFFu), (unsigned)(ts.ip >> 24u),
                                   ts.rssi);
            }
            console_out_println();
        }
        console_out_printf("Telnet port %u: %u of %u users on; users so far %u, turned away %u, "
                           "WiFi joins %u, typed %u bytes, sent %u bytes\r\n",
                           (unsigned)TELNET_TASK_PORT, (unsigned)ts.users_on,
                           (unsigned)TELNET_TASK_USERS,
                           (unsigned)ts.users, (unsigned)ts.refused, (unsigned)ts.wifi_connects,
                           (unsigned)ts.bytes_from_user, (unsigned)ts.bytes_to_user);
        return;
    }
    if (strncasecmp(args, "SSID ", 5) == 0)
    {
        if (board_set_wifi_ssid(args + 5) != 0)
        {
            console_out_println("Not stored: 1 to 32 characters.");
            return;
        }
        console_out_println("Network name stored; WIFI CONNECT to use it.");
        return;
    }
    if (strncasecmp(args, "PASS", 4) == 0 && (args[4] == ' ' || args[4] == '\0'))
    {
        const char *p = (args[4] == ' ') ? args + 5 : "";
        if (board_set_wifi_pass(p) != 0)
        {
            console_out_println("Not stored: at most 64 characters.");
            return;
        }
        console_out_println("Password stored (not shown); WIFI CONNECT to use it.");
        return;
    }
    if (strcasecmp(args, "SCAN") == 0)
    {
        board_wifi_scan(console_out_print);
        return;
    }
    if (strcasecmp(args, "SETUP") == 0)
    {
        if (!console_task_wifi_setup())
        {
            console_out_println("WIFI SETUP asks questions: open the USB text console "
                                "(ESC ESC ESC) and type it there.");
        }
        return;
    }
    if (strcasecmp(args, "SHOW") == 0)
    {
        /* Ronny, 2026-11-12: the password may be shown on the USB console.
         * This command table only runs from the USB console; the telnet
         * console (gw_console.cpp) has no WIFI command. */
        board_wifi_show(console_out_print);
        return;
    }
    if (strcasecmp(args, "CONNECT") == 0)
    {
        telnet_task_reconnect();
        console_out_println("Joining the network again; WIFI STATUS shows when it is up.");
        return;
    }
    console_out_println("Usage: WIFI [STATUS]|SCAN|SETUP|SHOW|SSID <name>|PASS <password>|CONNECT");
}

/**
 * @brief ALIAS: list, add or remove the names CONNECT takes in place of a
 *        system number (settings.h says why the list is kept by hand).
 * @param[in] args  "", "<name> <number>" or "DEL <name>".
 */
static void handle_alias(const char *args)
{
    char name[SETTINGS_ALIAS_NAME_MAX + 2];
    if (args == NULL || *args == '\0')
    {
        /* In PSRAM, made on first use: internal RAM is full once WiFi is in. */
        static char *text = NULL;
        const size_t size = (size_t)(SETTINGS_ALIAS_MAX + NAMES_MAX + 4) * 32u;
        if (text == NULL)
        {
            text = (char *)heap_caps_calloc(1, size, MALLOC_CAP_SPIRAM);
            if (text == NULL)
            {
                console_out_println("No memory for the list.");
                return;
            }
        }
        int n = settings_alias_list(text, size);
        if (n == 0)
        {
            console_out_println("Set by hand: none. ALIAS <name> <system number> adds one.");
        }
        else
        {
            console_out_println("Set by hand:");
            console_out_printf("%s", text);
        }
        (void)names_list(text, size);
        console_out_println("From the host's name table (ALIAS READ reads it again):");
        console_out_printf("%s", text);
        return;
    }
    if (strcasecmp(args, "READ") == 0)
    {
        names_refresh();
        console_out_println("The host's name table is read again; ALIAS shows it.");
        return;
    }
    if (strncasecmp(args, "DEL ", 4) == 0)
    {
        const char *del = args + 4;
        console_out_printf("%s\r\n", (settings_alias_delete(del) == 0) ? "Deleted."
                                                                         : "No such alias.");
        return;
    }
    const char *space = strchr(args, ' ');
    size_t len = (space == NULL) ? 0u : (size_t)(space - args);
    char *end = NULL;
    unsigned long no = (space == NULL) ? 0ul : strtoul(space + 1, &end, 10);
    if (len == 0 || len > SETTINGS_ALIAS_NAME_MAX || end == space + 1 || no == 0
        || no > 65535ul)
    {
        console_out_println("Usage: ALIAS <name> <system number>, e.g. ALIAS D102 102");
        return;
    }
    memcpy(name, args, len);
    name[len] = '\0';
    if (settings_alias_set(name, (uint16_t)no) != 0)
    {
        console_out_println("Not stored: a name of only digits, a full list, or a write error.");
        return;
    }
    console_out_printf("%s = system %lu stored.\r\n", name, no);
}

/**
 * @brief TTYP command: show or store the terminal type sent when a session
 *        opens (settings.h). Sessions already open keep theirs.
 * @param[in] args  0..65535 decimal, or NULL to show.
 */
static void handle_ttyp(const char *args)
{
    if (args != NULL && *args != '\0')
    {
        char *end = NULL;
        unsigned long v = strtoul(args, &end, 10);
        if (end == args || *end != '\0' || v > 65535u)
        {
            console_out_println("Usage: TTYP [0..65535]");
            return;
        }
        if (settings_set_ttyp((uint16_t)v) != 0)
        {
            console_out_println("Could not store the terminal type.");
            return;
        }
    }
    console_out_printf("Terminal type %u for sessions opened from now on.\r\n",
                       (unsigned)settings_ttyp());
}

/**
 * @brief PARITY command: show, or set ON / OFF, even parity on typed bytes
 *        for sessions opened from now on (settings_parity).
 * @param[in] args  ON, OFF, or NULL to show.
 */
static void handle_parity(const char *args)
{
    if (args != NULL && *args != '\0')
    {
        bool on;
        if (strcasecmp(args, "ON") == 0)
        {
            on = true;
        }
        else if (strcasecmp(args, "OFF") == 0)
        {
            on = false;
        }
        else
        {
            console_out_println("Usage: PARITY [ON|OFF]");
            return;
        }
        if (settings_set_parity(on) != 0)
        {
            console_out_println("Could not store the parity choice.");
            return;
        }
    }
    console_out_printf("Typed bytes %s parity for sessions opened from now on.\r\n",
                       settings_parity() ? "with even" : "without");
}

/* Commands the shared list leaves to the console core or gw_console.cpp
 * (commands.h): the core takes HELP, INFO and EXIT before the application
 * sees a line, and gw_console.cpp answers NODE and FIRMWARE itself. */
static const char *const NOT_SHARED[] = { "HELP", "INFO", "EXIT", "NODE", "FIRMWARE" };

/** Commands an ordinary (not admin) user may run; WIFI only to look. */
static const char *const FOR_USERS[] = { "STAT", "INSPECT", "TASK", "WIFI" };

/** @brief Copy the first word of line (upper or lower case kept) into word. */
static const char *first_word(const char *line, char *word, size_t cap)
{
    size_t n = 0;
    while (*line == ' ')
    {
        line++;
    }
    while (*line != '\0' && *line != ' ' && n + 1u < cap)
    {
        word[n++] = *line++;
    }
    word[n] = '\0';
    while (*line == ' ')
    {
        line++;
    }
    return line;
}

/** @brief Whether name is in list. */
static bool in_list(const char *name, const char *const *list, size_t count)
{
    for (size_t i = 0; i < count; i++)
    {
        if (strcasecmp(name, list[i]) == 0)
        {
            return true;
        }
    }
    return false;
}

/** @brief The table row for name, or NULL. */
static const command *find_command(const char *name)
{
    for (int i = 0; i < NUM_COMMANDS; i++)
    {
        if (strcasecmp(name, COMMANDS[i].name) == 0)
        {
            return &COMMANDS[i];
        }
    }
    return NULL;
}

int commands_shared_check(const char *line, bool admin, bool usb, char *why, size_t cap)
{
    char word[16];
    const char *args;

    if (line == NULL || why == NULL || cap == 0u)
    {
        return 0;
    }
    why[0] = '\0';
    args = first_word(line, word, sizeof word);
    if (find_command(word) == NULL
        || in_list(word, NOT_SHARED, sizeof NOT_SHARED / sizeof NOT_SHARED[0]))
    {
        return 0;
    }
    if (!usb && strcasecmp(word, "TERM") == 0)
    {
        (void)snprintf(why, cap, "TERM is for the USB console; here use CONNECT <system>\r\n");
        return -1;
    }
    if (strcasecmp(word, "WIFI") == 0 && strncasecmp(args, "SETUP", 5) == 0
        && (args[5] == '\0' || args[5] == ' ') && !usb)
    {
        /* The questions are answered on the USB text console (board_ask_wifi). */
        (void)snprintf(why, cap, "WIFI SETUP is for the USB console only\r\n");
        return -1;
    }
    if (strcasecmp(word, "WIFI") == 0 && strncasecmp(args, "SHOW", 4) == 0
        && (args[4] == '\0' || args[4] == ' '))
    {
        if (!usb)
        {
            /* Ronny, 2026-11-12: the password is shown on the USB console only. */
            (void)snprintf(why, cap, "WIFI SHOW is for the USB console only\r\n");
            return -1;
        }
        return 1;
    }
    if (admin)
    {
        return 1;
    }
    if (!in_list(word, FOR_USERS, sizeof FOR_USERS / sizeof FOR_USERS[0]))
    {
        (void)snprintf(why, cap, "not allowed\r\n");
        return -1;
    }
    if (strcasecmp(word, "WIFI") == 0 && *args != '\0' && strcasecmp(args, "STATUS") != 0
        && strcasecmp(args, "SCAN") != 0)
    {
        (void)snprintf(why, cap, "not allowed: WIFI, WIFI STATUS and WIFI SCAN only\r\n");
        return -1;
    }
    return 1;
}

int commands_shared_info(ConsoleCommandInfo *rows, int max, char *text, size_t text_cap)
{
    int count = 0;
    size_t used = 0;

    if (rows == NULL || text == NULL)
    {
        return 0;
    }
    for (int i = 0; i < NUM_COMMANDS && count < max; i++)
    {
        const command *c = &COMMANDS[i];
        const char *dash;
        int n;
        if (in_list(c->name, NOT_SHARED, sizeof NOT_SHARED / sizeof NOT_SHARED[0]))
        {
            continue;
        }
        n = snprintf(&text[used], text_cap - used, "%s\r\n", c->help);
        if (n < 0 || (size_t)n >= text_cap - used)
        {
            break;   /* no room: the rest are left out of HELP, still runnable */
        }
        rows[count].name = c->name;
        rows[count].level = in_list(c->name, FOR_USERS, sizeof FOR_USERS / sizeof FOR_USERS[0])
                                ? AUTH_LEVEL_USER : AUTH_LEVEL_ADMIN;
        dash = strstr(c->help, " - ");
        rows[count].summary = (dash != NULL) ? dash + 3 : c->help;
        rows[count].detail = &text[used];
        used = used + (size_t)n + 1u;   /* keep the zero */
        count++;
    }
    return count;
}

void commands_process(char *line)
{
    char *name = strtok(line, " ");
    char *args = strtok(NULL, "");

    if (name == NULL)
    {
        return;
    }
    /* strtok(line, " ") cuts only ONE space, so "WIFI  SHOW" or "CLOCK   OFF" would reach the
     * handler as " SHOW" and fail to match. commands_shared_check() ignores those spaces
     * (first_word), so the handler must too: a line the check approved has to do what it says.
     * Found by the PC test, 2026-12-19. Only LEADING spaces go: a trailing space can be part of
     * a WiFi name or password ("WIFI PASS abc "), so it is kept. */
    if (args != NULL)
    {
        while (*args == ' ')
        {
            args++;
        }
        if (*args == '\0')
        {
            args = NULL;
        }
    }
    for (int i = 0; i < NUM_COMMANDS; i++)
    {
        if (strcasecmp(name, COMMANDS[i].name) == 0)
        {
            COMMANDS[i].handler(args);
            return;
        }
    }
    console_out_printf("Unknown command '%s'. Type HELP for a list of commands.\r\n", name);
}
