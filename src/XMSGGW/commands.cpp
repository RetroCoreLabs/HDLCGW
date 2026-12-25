/**************************************************************************
** COMMANDS - text commands, typed or sent in a COMMAND control frame    **
**                                                                       **
** This file holds XMSGGW's command TABLE and the handlers the rows name. **
** Finding a command, sub-commands, HELP, "?", shortened words and the   **
** "did you mean" answer are done by the command engine in libxmsg       **
** (libxmsg/cli/cli.h), from the table alone. To add a command: write    **
** its handler and add one row to the table near the END of this file.   **
**                                                                       **
** The table is one of four in the telnet and USB console's list         **
** (gw_console.cpp adds it). There the console finds a row and checks    **
** the rights its marks ask for, and the console task runs it through    **
** commands_run(), with the rights of the user who typed the line.       **
**                                                                       **
** The commands are HDLCGW's for what applies to a gateway that runs its **
** own node (HELP, STATUS, BAUD, CLOCK, TASK, INFO, STAT, LOG, RESET,    **
** INSPECT, EXIT), plus NODE, LINK, TERM and ALIAS. HDLCGW's             **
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

#include "../common/console_out.h"
#include "../common/wifi_station.h"
#include "console_task.h"
#include "gw_console.h"
#include "node_task.h"
#include "names.h"
#include "settings.h"
#include "telnet_task.h"
#include "../common/usb_tx_task.h"
#include "users.h"
#include "../common/board.h"
#include "libxmsg/cli/cli.h"
#include "../common/cli_view.h"
#include "../common/shared_commands.h"
#include "../common/update.h"
#include "../common/host_lines.h"
#include "libhdlc/control_frame.h"

/**
 * @brief The engine's print function: through console_out, which prints on the USB text
 *        console, collects REPLY frames inside a control command, or is caught for the
 *        console task's job (console_out_capture_begin).
 * @param[in] ctx   Unused.
 * @param[in] text  NUL-terminated text.
 */
static void out_print(void *ctx, const char *text)
{
    (void)ctx;
    console_out_print(text);
}

/** @brief A call with only the print function set, for code that has no call of its own. */
/* Set by a command that was NOT carried out (cli_fail(&OUT_CALL) next to the text that says
 * why, and the engine for a line no command fits). commands_run() clears it before the line;
 * commands_process() returns it, and a COMMAND control frame's reply carries it as its ERROR
 * flag. */
static bool g_line_failed = false;

static const CliCall OUT_CALL = { NULL, NULL, out_print, 0, &g_line_failed };

/** @brief Whether the line being run was typed in the full view (commands_run sets it): the
 *         view belongs to the user who typed the line, and each telnet user has their own. */
static bool g_run_full = false;

/**
 * @brief INFO command: build, chip, memory, and what the node takes.
 * @param[in] args  Unused.
 */
static void handle_info(const CliCall *, const char *args)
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
 * @brief STAT RAW, and STAT for a program: every counter in the long-standing layout. A
 *        program that asks through a COMMAND control frame always gets this text, whatever
 *        the view, so what it reads never moves. New counters are added at the end only.
 * @param[in] args  Unused.
 */
static void stat_raw(const CliCall *, const char *args)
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
                       (unsigned)host_input_usb_rx_bytes(),
                       (unsigned)host_input_usb_rx_dropped(),
                       (unsigned)host_input_dropped(),
                       (unsigned)host_input_overlong(), (unsigned)usb_tx_task_dropped());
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

/* The same counters as stat_raw(), laid out for a person, the way HDLCGW does it: one group
 * per part of the gateway, one counter per line with its name in words. STAT LINE, LINK, USB,
 * WIFI and TASK print one group; STAT ALL every one. Adding a counter: add it to stat_raw()
 * (at the end only, programs read that text) AND to its group here. */

/** @brief STAT: the frame counts both ways. @param[in] args  Unused. */
static void stat_frames(const CliCall *, const char *args)
{
    node_status st;

    (void)args;
    node_task_get_status(&st);
    console_out_println("Frames           good      bad        bytes");
    console_out_printf("  sent        %7u        -  %11u\r\n", (unsigned)st.frames_out, (unsigned)st.bytes_out);
    console_out_printf("  received    %7u  %7u  %11u\r\n", (unsigned)st.frames_in,
                       (unsigned)(st.bad_crc + st.odd_bits + st.too_long), (unsigned)st.bytes_in);
}

/** @brief STAT LINE: the synchronous line, both directions. @param[in] args  Unused. */
static void stat_line(const CliCall *, const char *args)
{
    node_status st;
    spi_rx_task_stats rx;

    (void)args;
    node_task_get_status(&st);
    spi_rx_task_get_stats(&rx);
    cli_heading(&OUT_CALL, "Line");
    cli_field(&OUT_CALL, "Transmit clock", "%u bit/s, %s", (unsigned)spi_tx_task_bit_rate(),
              spi_tx_task_clock_enabled() ? "on" : "off");
    cli_field(&OUT_CALL, "Frames sent", "%u (%u bytes)", (unsigned)st.frames_out, (unsigned)st.bytes_out);
    cli_field(&OUT_CALL, "Send ring full", "%u %s", (unsigned)st.tx_full, cli_times((unsigned)st.tx_full));
    cli_field(&OUT_CALL, "Good frames received", "%u (%u bytes)", (unsigned)st.frames_in, (unsigned)st.bytes_in);
    cli_field(&OUT_CALL, "Bad check (FCS)", "%u", (unsigned)st.bad_crc);
    cli_field(&OUT_CALL, "Not a whole byte", "%u", (unsigned)st.odd_bits);
    cli_field(&OUT_CALL, "Too long, dropped", "%u", (unsigned)st.too_long);
    cli_field(&OUT_CALL, "Cut off by the sender", "%u", (unsigned)st.aborts);
    cli_field(&OUT_CALL, "Short runs ignored", "%u", (unsigned)st.short_frames);
    cli_field(&OUT_CALL, "Bytes received", "%u", (unsigned)rx.bytes);
    cli_field(&OUT_CALL, "FIFO overruns", "%u", (unsigned)rx.fifo_full);
    cli_field(&OUT_CALL, "DMA errors", "%u", (unsigned)rx.dma_errors);
    cli_field(&OUT_CALL, "Ring overflow", "%u", (unsigned)rx.overflow);
    cli_field(&OUT_CALL, "Longest gap between reads", "%u us", (unsigned)rx.pass_gap_max_us);
}

/** @brief STAT LINK: our node and the XMSG link to the far end. @param[in] args  Unused. */
static void stat_link(const CliCall *, const char *args)
{
    node_status st;

    (void)args;
    node_task_get_status(&st);
    cli_heading(&OUT_CALL, "Link");
    if (st.own_node == 0)
    {
        cli_field(&OUT_CALL, "Node", "not set (NODE <n>, then RESET)");
    }
    else
    {
        cli_field(&OUT_CALL, "Node", "%u", (unsigned)st.own_node);
    }
    cli_field(&OUT_CALL, "State", "%s%s (LAPB state %d)", st.up ? "up" : "down", st.ready ? ", ready" : "",
              st.lapb_state);
    if (st.peer_node < 0)
    {
        cli_field(&OUT_CALL, "Far end", "not known yet");
    }
    else
    {
        cli_field(&OUT_CALL, "Far end", "node %ld", (long)st.peer_node);
    }
    cli_field(&OUT_CALL, "XMSG datagrams", "%u in, %u out", (unsigned)st.datagrams_in,
              (unsigned)st.datagrams_out);
    cli_field(&OUT_CALL, "Bad headers", "%u", (unsigned)st.bad_headers);
    cli_field(&OUT_CALL, "Are-you-there, we asked", "%u (answered %u)", (unsigned)st.resyncs_asked,
              (unsigned)st.resyncs_done);
    cli_field(&OUT_CALL, "Are-you-there, asked of us", "%u", (unsigned)st.reach_in);
}

/** @brief STAT USB: the port to the PC. @param[in] args  Unused. */
static void stat_usb(const CliCall *, const char *args)
{
    (void)args;
    cli_heading(&OUT_CALL, "USB");
    cli_field(&OUT_CALL, "Bytes from the PC", "%u (%u dropped by the core, queue full)",
              (unsigned)host_input_usb_rx_bytes(), (unsigned)host_input_usb_rx_dropped());
    cli_field(&OUT_CALL, "Frames that were no command", "%u", (unsigned)host_input_dropped());
    cli_field(&OUT_CALL, "Too long, dropped", "%u", (unsigned)host_input_overlong());
    cli_field(&OUT_CALL, "Dropped on the way to the PC", "%u", (unsigned)usb_tx_task_dropped());
}

/** @brief STAT WIFI: the network and the telnet users. @param[in] args  Unused. */
static void stat_wifi(const CliCall *, const char *args)
{
    telnet_task_stats ts;

    (void)args;
    telnet_task_get_stats(&ts);
    cli_heading(&OUT_CALL, "WiFi and telnet");
    if (ts.wifi_up)
    {
        cli_field(&OUT_CALL, "Network", "joined, IP %u.%u.%u.%u, %d dBm", (unsigned)(ts.ip & 0xFFu),
                  (unsigned)((ts.ip >> 8u) & 0xFFu), (unsigned)((ts.ip >> 16u) & 0xFFu), (unsigned)(ts.ip >> 24u),
                  ts.rssi);
    }
    else
    {
        cli_field(&OUT_CALL, "Network", "%s", !ts.wifi_on ? "switched off (WIFI ON)"
                                              : (ts.settings_source < 0) ? "none stored" : "not joined");
    }
    cli_field(&OUT_CALL, "Joined", "%u %s", (unsigned)ts.wifi_connects, cli_times((unsigned)ts.wifi_connects));
    cli_field(&OUT_CALL, "Telnet users", "%u on now, %u so far, %u turned away", (unsigned)ts.users_on,
              (unsigned)ts.users, (unsigned)ts.refused);
    cli_field(&OUT_CALL, "Telnet bytes", "%u typed, %u shown", (unsigned)ts.bytes_from_user,
              (unsigned)ts.bytes_to_user);
}

/** @brief STAT TASK: the task that keeps the XMSG link: how busy it is and where each pass
 *         spends its time. @param[in] args  Unused. */
static void stat_task(const CliCall *, const char *args)
{
    static const char *const PART[NODE_SECTS] = { "Reading the line", "Terminal sessions", "Name table",
                                                  "Consoles", "File jobs", "Link timers and sending",
                                                  "Status numbers" };
    node_status st;
    uint32_t busy = 0;
    uint32_t tenth = 0;

    (void)args;
    node_task_get_status(&st);
    if (st.up_us > 0u)
    {
        busy = (uint32_t)((uint64_t)st.busy_us * 100u / st.up_us);
        tenth = (uint32_t)((uint64_t)st.busy_us * 1000u / st.up_us % 10u);
    }
    cli_heading(&OUT_CALL, "Link task");
    cli_field(&OUT_CALL, "Passes", "%u", (unsigned)st.passes);
    cli_field(&OUT_CALL, "Busy", "%u.%u%% of its time", (unsigned)busy, (unsigned)tenth);
    cli_field(&OUT_CALL, "Least stack free", "%u bytes", (unsigned)st.stack_free);
    /* A login runs the password hash in this task: while it runs the line is not served. */
    cli_field(&OUT_CALL, "Last password check", "%u ms (%u rounds)", (unsigned)users_last_hash_ms(),
              (unsigned)USERS_ITERATIONS);
    for (int k = 0; k < NODE_SECTS; k++)
    {
        cli_field(&OUT_CALL, PART[k], "%u us a pass, longest %u", (unsigned)st.sect_avg_us[k],
                  (unsigned)st.sect_max_us[k]);
    }
}

/** @brief STAT ALL: the frame counts and every group. @param[in] args  Unused. */
static void stat_all(const CliCall *, const char *args)
{
    stat_frames(NULL, args);
    stat_line(NULL, args);
    stat_link(NULL, args);
    stat_usb(NULL, args);
    stat_wifi(NULL, args);
    stat_task(NULL, args);
}

/**
 * @brief STAT alone. A program (COMMAND control frame) gets stat_raw(), always. A person
 *        gets the frame counts, with every group in the full view (the view of the user who
 *        typed the line) and a pointer to the groups in the short one.
 * @param[in] args  Unused (LINE, LINK, USB, WIFI, TASK, ALL and RAW are sub-command rows).
 */
static void handle_stat(const CliCall *, const char *args)
{
    if (console_out_in_reply())
    {
        stat_raw(NULL, args);
        return;
    }
    if (g_run_full)
    {
        stat_all(NULL, args);
        return;
    }
    stat_frames(NULL, args);
    console_out_println("More: STAT LINE, STAT LINK, STAT USB, STAT WIFI, STAT TASK, or STAT ALL. "
                        "STATUS gives the verdict.");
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
static void handle_inspect(const CliCall *, const char *args)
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
                cli_fail(&OUT_CALL);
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
 * @brief NODE command: show or store our node number.
 * @param[in] args  1..65535, or NULL to show.
 */
static void handle_node(const CliCall *, const char *args)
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
        cli_fail(&OUT_CALL);
        return;
    }
    if (settings_set_node((uint16_t)value) != 0)
    {
        console_out_println("Could not store the node number.");
        cli_fail(&OUT_CALL);
        return;
    }
    console_out_printf("Node number %u stored; RESET to use it.\r\n", (unsigned)value);
}

/** @brief LINK START: call the far end (SABM). @param[in] args  Unused. */
static void link_start(const CliCall *, const char *args)
{
    (void)args;
    node_task_request_start();
    console_out_println("Link start asked for.");
}

/** @brief LINK STOP: take the link down (DISC). @param[in] args  Unused. */
static void link_stop(const CliCall *, const char *args)
{
    (void)args;
    node_task_request_stop();
    console_out_println("Link stop asked for.");
}

/**
 * @brief LINK with no word: say what it takes (START and STOP are sub-command rows).
 * @param[in] args  Unused.
 */
static void handle_link(const CliCall *, const char *args)
{
    (void)args;
    console_out_println("Usage: LINK START|STOP");
    cli_fail(&OUT_CALL);
}

/**
 * @brief REACH command: queue a reachability request to the peer. The node
 *        task sends it on its next pass once the peer number is known.
 * @param[in] args  Unused.
 */
static void handle_reach(const CliCall *, const char *args)
{
    node_status st;

    (void)args;
    node_task_get_status(&st);
    if (!st.up || st.peer_node < 0)
    {
        console_out_println("The link is not up (or the peer is not known yet); nothing sent.");
        cli_fail(&OUT_CALL);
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
 * @brief TERM CONNECT <system>: open the USB console's terminal session.
 * @param[in] args  A system number or an alias, or NULL.
 */
static void term_cmd_connect(const CliCall *, const char *args)
{
    if (args == NULL || *args == '\0')
    {
        console_out_println("Usage: TERM CONNECT <system number or alias>, e.g. TERM CONNECT 100");
        cli_fail(&OUT_CALL);
    }
    else if (int rc = term_open(TERM_CONSOLE_SLOT, args, NULL); rc == -2)
    {
        console_out_printf("%s is not a system number, and not an alias (ALIAS lists them).\r\n",
                           args);
        cli_fail(&OUT_CALL);
    }
    else if (rc != 0)
    {
        console_out_println("Not started: a session is open, or the name is too long.");
        cli_fail(&OUT_CALL);
    }
    else
    {
        console_out_printf("Connect to %s asked for; TERM STATUS and TERM SHOW follow it.\r\n",
                           args);
    }
}

/**
 * @brief TERM TYPE <text>: type a line into the session; CR is added. No text types a
 *        bare CR.
 * @param[in] args  The text as typed, or NULL.
 */
static void term_cmd_type(const CliCall *, const char *args)
{
    const char *text = (args != NULL) ? args : "";
    uint8_t line[200];
    int len = (int)strlen(text);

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
        cli_fail(&OUT_CALL);
    }
    else
    {
        console_out_printf("%d of %d bytes queued (CR included).\r\n", took, len);
    }
}

/** @brief TERM SHOW: the host text since the last SHOW. @param[in] args  Unused. */
static void term_cmd_show(const CliCall *, const char *args)
{
    (void)args;
    term_show();
}

/** @brief TERM HANGUP: end the session. @param[in] args  Unused. */
static void term_cmd_hangup(const CliCall *, const char *args)
{
    (void)args;
    term_hangup(TERM_CONSOLE_SLOT);
    console_out_println("Hangup asked for.");
}

/**
 * @brief TERM and TERM STATUS: the state of the USB console's terminal session to a
 *        system on the peer. (CONNECT, TYPE, SHOW and HANGUP are sub-command rows.)
 * @param[in] args  Unused.
 */
static void handle_term(const CliCall *, const char *args)
{
    term_status ts;

    (void)args;
    term_get_status(TERM_CONSOLE_SLOT, &ts);
    console_out_printf("Session %s, error %d, %s; host text in %u bytes (lost %u), typed out "
                       "%u bytes, %d waiting\r\n",
                       ts.state, ts.error, ts.may_type ? "may type" : "may not type",
                       (unsigned)ts.bytes_in, (unsigned)ts.lost_in, (unsigned)ts.bytes_out,
                       ts.queued_out);
}

/**
 * @brief WIFI and WIFI STATUS: the network and the telnet port. Only WIFI SHOW prints the
 *        password (USB console only). The other WIFI words are sub-command rows.
 * @param[in] args  Unused.
 */
static void handle_wifi(const CliCall *, const char *args)
{
    telnet_task_stats ts;
    char ssid[BOARD_SSID_SIZE];
    char pass[BOARD_PASS_SIZE];
    int src = board_wifi(ssid, pass);

    (void)args;
    telnet_task_get_stats(&ts);
    memset(pass, 0, sizeof pass);
    if (!ts.wifi_on)
    {
        console_out_println("WiFi is OFF (WIFI ON turns it on): no telnet, no FTP, no clock "
                            "from the network");
    }
    else if (src < 0)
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
}

/** @brief ALIAS READ: read the host's name table again. @param[in] args  Unused. */
static void alias_read(const CliCall *, const char *args)
{
    (void)args;
    names_refresh();
    console_out_println("The host's name table is read again; ALIAS shows it.");
}

/** @brief ALIAS DEL <name>: remove a name set by hand. @param[in] args  The name, or NULL. */
static void alias_del(const CliCall *, const char *args)
{
    if (settings_alias_delete((args != NULL) ? args : "") == 0)
    {
        console_out_println("Deleted.");
    }
    else
    {
        console_out_println("No such alias.");
        cli_fail(&OUT_CALL);
    }
}

/**
 * @brief ALIAS: list or add the names CONNECT takes in place of a system number
 *        (settings.h says why the list is kept by hand). DEL and READ are sub-command rows.
 * @param[in] args  "" or "<name> <number>".
 */
static void handle_alias(const CliCall *, const char *args)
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
                cli_fail(&OUT_CALL);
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
    const char *space = strchr(args, ' ');
    size_t len = (space == NULL) ? 0u : (size_t)(space - args);
    char *end = NULL;
    unsigned long no = (space == NULL) ? 0ul : strtoul(space + 1, &end, 10);
    if (len == 0 || len > SETTINGS_ALIAS_NAME_MAX || end == space + 1 || no == 0
        || no > 65535ul)
    {
        console_out_println("Usage: ALIAS <name> <system number>, e.g. ALIAS D102 102");
        cli_fail(&OUT_CALL);
        return;
    }
    memcpy(name, args, len);
    name[len] = '\0';
    if (settings_alias_set(name, (uint16_t)no) != 0)
    {
        console_out_println("Not stored: a name of only digits, a full list, or a write error.");
        cli_fail(&OUT_CALL);
        return;
    }
    console_out_printf("%s = system %lu stored.\r\n", name, no);
}

/**
 * @brief TTYP command: show or store the terminal type sent when a session
 *        opens (settings.h). Sessions already open keep theirs.
 * @param[in] args  0..65535 decimal, or NULL to show.
 */
static void handle_ttyp(const CliCall *, const char *args)
{
    if (args != NULL && *args != '\0')
    {
        char *end = NULL;
        unsigned long v = strtoul(args, &end, 10);
        if (end == args || *end != '\0' || v > 65535u)
        {
            console_out_println("Usage: TTYP [0..65535]");
            cli_fail(&OUT_CALL);
            return;
        }
        if (settings_set_ttyp((uint16_t)v) != 0)
        {
            console_out_println("Could not store the terminal type.");
            cli_fail(&OUT_CALL);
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
static void handle_parity(const CliCall *, const char *args)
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
            cli_fail(&OUT_CALL);
            return;
        }
        if (settings_set_parity(on) != 0)
        {
            console_out_println("Could not store the parity choice.");
            cli_fail(&OUT_CALL);
            return;
        }
    }
    console_out_printf("Typed bytes %s parity for sessions opened from now on.\r\n",
                       settings_parity() ? "with even" : "without");
}

/* ---------------------------------------------------------------- STATUS */

/**
 * @brief In the full view, print a second line under a STATUS row, lined up under the
 *        row's text (label 8 + state 8 + the two spaces between, cli_view.cpp).
 * @param[in] text  The line, plain words and counters.
 */
static void status_more(const char *text)
{
    if (g_run_full)
    {
        console_out_printf("%18s%s\r\n", "", text);
    }
}

/**
 * @brief The Line row of STATUS: the clock, the frames both ways and the errors.
 * @param[in] st  The node task's status.
 */
static void status_line_row(const node_status *st)
{
    char text[160];
    spi_rx_task_stats rx;
    unsigned bad = (unsigned)(st->bad_crc + st->odd_bits + st->too_long);
    unsigned errors;

    spi_rx_task_get_stats(&rx);
    errors = (unsigned)(rx.fifo_full + rx.dma_errors + rx.overflow);
    if (!spi_tx_task_clock_enabled())
    {
        cli_status_line(console_out_print, "Line", CLI_STATE_OFF, "transmit clock stopped (CLOCK ON starts it)");
    }
    else if (bad > 0 || errors > 0)
    {
        snprintf(text, sizeof text, "%u bad frames in, %u receive errors (STAT has the detail)", bad, errors);
        cli_status_line(console_out_print, "Line", CLI_STATE_PROBLEM, text);
    }
    else if (st->frames_in == 0)
    {
        snprintf(text, sizeof text, "%u bit/s, no frame from the far end yet", (unsigned)spi_tx_task_bit_rate());
        cli_status_line(console_out_print, "Line", CLI_STATE_WAIT, text);
    }
    else
    {
        snprintf(text, sizeof text, "%u bit/s, %u frames in, %u out, 0 bad", (unsigned)spi_tx_task_bit_rate(),
                 (unsigned)st->frames_in, (unsigned)st->frames_out);
        cli_status_line(console_out_print, "Line", CLI_STATE_OK, text);
    }
    snprintf(text, sizeof text, "bad: FCS %u, odd bits %u, too long %u, aborts %u; send ring full %u %s",
             (unsigned)st->bad_crc, (unsigned)st->odd_bits, (unsigned)st->too_long, (unsigned)st->aborts,
             (unsigned)st->tx_full, cli_times((unsigned)st->tx_full));
    status_more(text);
}

/**
 * @brief The Link row of STATUS: our node and the XMSG link to the far end.
 * @param[in] st  The node task's status.
 */
static void status_link_row(const node_status *st)
{
    char text[160];

    if (st->own_node == 0)
    {
        cli_status_line(console_out_print, "Link", CLI_STATE_PROBLEM, "no node number stored (NODE <n>, then RESET)");
        return;
    }
    if (st->ready)
    {
        snprintf(text, sizeof text, "node %u, up with node %ld, %u datagrams in, %u out", (unsigned)st->own_node,
                 (long)st->peer_node, (unsigned)st->datagrams_in, (unsigned)st->datagrams_out);
        cli_status_line(console_out_print, "Link", CLI_STATE_OK, text);
    }
    else if (st->up)
    {
        snprintf(text, sizeof text, "node %u, connected, getting ready", (unsigned)st->own_node);
        cli_status_line(console_out_print, "Link", CLI_STATE_WAIT, text);
    }
    else
    {
        snprintf(text, sizeof text, "node %u, calling the far end, no answer yet", (unsigned)st->own_node);
        cli_status_line(console_out_print, "Link", CLI_STATE_WAIT, text);
    }
    snprintf(text, sizeof text, "reachability: we asked %u, answered %u, the far end asked us %u; bad headers %u",
             (unsigned)st->resyncs_asked, (unsigned)st->resyncs_done, (unsigned)st->reach_in,
             (unsigned)st->bad_headers);
    status_more(text);
}

/** @brief The WiFi row of STATUS: the network and the telnet users. */
static void status_wifi_row(void)
{
    char text[160];
    telnet_task_stats ts;
    char ssid[BOARD_SSID_SIZE];
    char pass[BOARD_PASS_SIZE];
    int src = board_wifi(ssid, pass);

    memset(pass, 0, sizeof pass);
    telnet_task_get_stats(&ts);
    if (!ts.wifi_on)
    {
        cli_status_line(console_out_print, "WiFi", CLI_STATE_OFF, "switched off (WIFI ON turns it on)");
        return;
    }
    if (src < 0)
    {
        cli_status_line(console_out_print, "WiFi", CLI_STATE_OFF, "no network stored (WIFI JOIN <name> <password> or SETUP)");
        return;
    }
    if (ts.wifi_up)
    {
        snprintf(text, sizeof text, "%s, IP %u.%u.%u.%u, %d dBm, %u telnet users on", ssid, (unsigned)(ts.ip & 0xFFu),
                 (unsigned)((ts.ip >> 8u) & 0xFFu), (unsigned)((ts.ip >> 16u) & 0xFFu), (unsigned)(ts.ip >> 24u),
                 ts.rssi, (unsigned)ts.users_on);
        cli_status_line(console_out_print, "WiFi", CLI_STATE_OK, text);
    }
    else
    {
        snprintf(text, sizeof text, "joining %s ...", ssid);
        cli_status_line(console_out_print, "WiFi", CLI_STATE_WAIT, text);
    }
    snprintf(text, sizeof text, "joined %u %s; telnet users so far %u, turned away %u", (unsigned)ts.wifi_connects,
             cli_times((unsigned)ts.wifi_connects), (unsigned)ts.users, (unsigned)ts.refused);
    status_more(text);
}

/** @brief The Board row of STATUS: up time and free memory. */
static void status_board_row(void)
{
    char text[96];
    uint32_t up = (uint32_t)(millis() / 1000u);

    snprintf(text, sizeof text, "up %uh %02um, %u KB heap free", (unsigned)(up / 3600u), (unsigned)((up / 60u) % 60u),
             (unsigned)(ESP.getFreeHeap() / 1024u));
    cli_status_line(console_out_print, "Board", CLI_STATE_OK, text);
}

/**
 * @brief STATUS command: one screen, four rows and a verdict, the same shape as HDLCGW's
 *        (../common/cli_view.h for the words). In the full view each row that has
 *        counters gets a second line.
 * @param[in] args  Unused.
 */
static void handle_status(const CliCall *, const char *args)
{
    node_status st;

    (void)args;
    node_task_get_status(&st);
    cli_status_begin();
    status_line_row(&st);
    status_link_row(&st);
    status_wifi_row();
    status_board_row();
    cli_status_end(console_out_print);
}

/* ------------------------------------------------------------ the table */

/** @brief The group headings of HELP ALL, in the order they are printed. */
enum
{
    G_START = 0,   /**< what a newcomer needs first */
    G_NODE,        /**< our node and the XMSG link */
    G_NET,         /**< WiFi, telnet and terminal sessions */
    G_LINE,        /**< the synchronous line */
    G_BOARD        /**< the board itself */
};

static const char *const GROUPS[] = { "Start here", "Node and link", "WiFi and terminals", "Line", "Board", NULL };

// clang-format off
/* Row: name, group, flags, arguments, summary, long help, handler, sub-commands, run-time help.
 * Keep a summary under about 62 characters so a HELP line fits 80 columns. The telnet
 * console's HELP shows the summary, and "NAME arguments - summary" plus the long help in
 * HELP <command>, written by the engine from these rows. */

static const CliCommand STAT_SUBS[] =
{
    { "LINE", 0, 0, "", "The line: frames, bad frames, overruns, gaps", NULL, stat_line, NULL, NULL },
    { "LINK", 0, 0, "", "Our node and the XMSG link to the far end", NULL, stat_link, NULL, NULL },
    { "USB",  0, 0, "", "The port to the PC", NULL, stat_usb, NULL, NULL },
    { "WIFI", 0, 0, "", "The network and the telnet users", NULL, stat_wifi, NULL, NULL },
    { "TASK", 0, 0, "", "The link task: how busy, and where its time goes", NULL, stat_task, NULL, NULL },
    { "ALL",  0, 0, "", "The frame counts and every group", NULL, stat_all, NULL, NULL },
    { "RAW",  0, 0, "", "The long-standing layout that programs read", NULL, stat_raw, NULL, NULL },
    CLI_END
};

static const CliCommand LINK_SUBS[] =
{
    { "START", 0, 0, "", "Call the far end (SABM) and bring the link up", NULL, link_start, NULL, NULL },
    { "STOP",  0, 0, "", "Take the link down (DISC)", NULL, link_stop, NULL, NULL },
    CLI_END
};

/* Rights are marks on the rows, read by the engine for every console place: CLI_ADMIN rows do
 * not exist for an ordinary user (who may look: WIFI, WIFI STATUS, WIFI SCAN); CLI_LOCAL rows
 * run on the USB console only (SHOW prints the password, Ronny 2026-11-12; SETUP asks
 * questions that are answered there). SHOW and SETUP must also be typed in full. */
static const CliCommand WIFI_SUBS[] =
{
    SHARED_COMMANDS_WIFI_ROWS_FIRST,
    { "STATUS",  0, 0,           "",           "The network, the IP address and the telnet users", NULL, handle_wifi, NULL, NULL },
    SHARED_COMMANDS_WIFI_ROWS_REST("Turn WiFi off: radio down, no telnet, no FTP",
                                   "Typed by a telnet user this cuts that user off too; WIFI ON then needs the USB console."),
    CLI_END
};

static const CliCommand TERM_SUBS[] =
{
    { "CONNECT", 0, 0,           "<system>", "Open a session to a system number or alias", "Example: TERM CONNECT 100", term_cmd_connect, NULL, NULL },
    { "TYPE",    0, CLI_LITERAL, "<text>",   "Type a line into the session (CR is added)", NULL, term_cmd_type, NULL, NULL },
    { "SHOW",    0, 0,           "",         "Print the host's text since the last SHOW", NULL, term_cmd_show, NULL, NULL },
    { "STATUS",  0, 0,           "",         "The state of the session and its byte counts", NULL, handle_term, NULL, NULL },
    { "HANGUP",  0, 0,           "",         "End the session", NULL, term_cmd_hangup, NULL, NULL },
    CLI_END
};

static const CliCommand ALIAS_SUBS[] =
{
    { "DEL",  0, 0, "<name>", "Remove a name set by hand", NULL, alias_del, NULL, NULL },
    { "READ", 0, 0, "",       "Read the host's name table again", NULL, alias_read, NULL, NULL },
    CLI_END
};

/* What differs in the commands HDLCGW and XMSGGW share (../common/shared_commands.h): a
 * restart tells the telnet users and closes them first (gw_console.cpp). */
const shared_commands_config SHARED_COMMANDS_CONFIG = {
    gw_console_restart,
    gw_console_restart_download,
    "line and node",
    "STATUS and STAT",
    "WiFi OFF: radio down. Telnet and FTP are gone until WIFI ON; the USB console stays.",
};

static const CliCommand COMMANDS[] =
{
    /* Start here */
    SHARED_COMMANDS_ROW_SETUP(G_START),
    { "STATUS",   G_START, CLI_SHORT, "", "Health on one screen: line, link, WiFi, board",
      "Each row ends in OK, WAIT, PROBLEM or off (off: switched off by you, not a fault).\n"
      "The last line says Healthy, or names the first problem.\n"
      "In the full view (ADVANCED ON) the rows get a second line of counters.\n"
      "STAT has every counter.",
      handle_status, NULL, NULL },
    { "HELP",     G_START, CLI_SHORT, "[ALL|<command>]", "This list; HELP <command> or <command> ? explains one",
      "HELP ALL lists every command by group.\n"
      "HELP WIFI JOIN (or WIFI JOIN ?) explains a sub-command.\n"
      "A command can be shortened to a start that fits only one: STATU, ADV.\n"
      "RESET and DOWNLOAD must be typed in full.",
      shared_commands_help, NULL, NULL },
    SHARED_COMMANDS_ROW_ADVANCED(G_START, "Full view: HELP lists all, STATUS shows more"),
    SHARED_COMMANDS_ROW_EXIT(G_START, "Leave the text console, back to control frames"),

    /* Node and link */
    { "NODE",     G_NODE, CLI_SHORT | CLI_ADMIN, "[n]", "Show or store our node number (used after RESET)",
      "A number from 1 to 65535, the one the SINTRAN side knows this gateway by.\nExample: NODE 210",
      handle_node, NULL, NULL },
    { "LINK",     G_NODE, CLI_SHORT | CLI_ADMIN, "START|STOP", "Start the XMSG link to the far end, or take it down", NULL,
      handle_link, LINK_SUBS, NULL },
    { "REACH",    G_NODE, CLI_ADMIN, "", "Ask the far end whether it is there; STAT shows the answer", NULL, handle_reach, NULL, NULL },
    { "STAT",     G_NODE, 0, "", "Counters: frames, line, link, USB, WiFi, the link task (STAT ?)",
      "STAT alone: the frame counts; in the full view (ADVANCED ON) every group as well.\n"
      "A program that asks through a command frame always gets the STAT RAW text.",
      handle_stat, STAT_SUBS, NULL },
    { "ALIAS",    G_NODE, CLI_FREE | CLI_ADMIN, "[<name> <system number>]", "Extra system names CONNECT knows",
      "ALIAS alone lists the names set by hand and the ones from the host's name table.\n"
      "Example: ALIAS D102 102",
      handle_alias, ALIAS_SUBS, NULL },

    /* WiFi and terminals */
    { "WIFI",     G_NET, CLI_SHORT, "", "The WiFi network: JOIN, SCAN, STATUS and more (WIFI ?)",
      "WIFI alone shows the state. The settings are shared with HDLCGW.\n"
      "The radio is 2.4 GHz only: a 5 GHz network is never seen.\n"
      "Example: WIFI JOIN HomeNet my-password",
      handle_wifi, WIFI_SUBS, NULL },
    { "TERM",     G_NET, CLI_ADMIN | CLI_LOCAL, "", "A terminal session to a SINTRAN system, from the USB console",
      "TERM alone shows the state of the session.",
      handle_term, TERM_SUBS, NULL },
    { "TTYP",     G_NET, CLI_ADMIN, "[n]", "Terminal type for new sessions (0 default, 93 = TDV 2200)", NULL, handle_ttyp, NULL, NULL },
    { "PARITY",   G_NET, CLI_ADMIN, "[ON|OFF]", "Even parity on typed keys for new sessions (ON default)", NULL, handle_parity, NULL, NULL },

    /* Line */
    SHARED_COMMANDS_ROW_BAUD(G_LINE),
    SHARED_COMMANDS_ROW_CLOCK(G_LINE),
    { "INSPECT",  G_LINE, 0, "[BAD [0..3]]", "The last frame, or one of the 4 newest bad frames, in hex", NULL, handle_inspect, NULL, NULL },
    SHARED_COMMANDS_ROW_LOG(G_LINE),

    /* Board */
    { "INFO",     G_BOARD, CLI_SHORT, "", "Build, restart reason, clock, chip and memory", NULL, handle_info, NULL, NULL },
    SHARED_COMMANDS_ROW_TZ(G_BOARD),
    SHARED_COMMANDS_ROW_RESET(G_BOARD, "Every telnet session ends."),
    SHARED_COMMANDS_ROW_DOWNLOAD(G_BOARD),
    SHARED_COMMANDS_ROW_FIRMWARE(G_BOARD, "Show both firmware slots, or restart into HDLCGW"),
    { "UPDATE",   G_BOARD, 0, "", UPDATE_SUMMARY, UPDATE_DETAIL, update_show, UPDATE_SUBS, NULL },
    SHARED_COMMANDS_ROW_CORES(G_BOARD),
    SHARED_COMMANDS_ROW_TASK(G_BOARD),
    CLI_END
};
// clang-format on

/**
 * @brief The gateway's own commands as one table (commands.h). It is `posted`: in the telnet
 *        console's list the task that keeps the XMSG link only FINDS these rows; the console
 *        task runs them (console_task.h, the job), so a slow one never holds up the line.
 */
const CliTable COMMANDS_TABLE = { COMMANDS, GROUPS, true };

/** @brief The table's place in this file's own list (the console has a place of its own for
 *         it in ITS list, gw_console.cpp: one place can be in one list only). */
static CliNode g_own_node = { &COMMANDS_TABLE, NULL };

/** @brief A list of this one table: what a COMMAND control frame from the PC program reaches,
 *         and what the console task runs a posted line against. */
static const CliSet OWN_SET = {
    "XMSGGW",
    "HELP <command>, or <command> ?   explains one command, with an example\n"
    "ADVANCED ON                      adds the fault-finding commands\n"
    "First time: SETUP, NODE <n>, RESET, then STATUS.",
    "the USB console",
    &g_own_node,
};

bool commands_has(const char *line, uint8_t rights)
{
    CliCall call = { &OWN_SET, NULL, NULL, rights, NULL };
    const CliCommand *c;
    size_t len = 0;

    if (line == NULL)
    {
        return false;
    }
    while (*line == ' ')
    {
        line++;
    }
    while (line[len] != '\0' && line[len] != ' ')
    {
        len++;
    }
    /* The FULL name only. The console hands over a command it found with its words in full,
     * and it also offers every line that fits no command at all: a short form here would be
     * such a line (one that was unclear in the console's longer list), and must not run. */
    c = cli_find(&call, line, NULL);
    return c != NULL && strlen(c->name) == len;
}

void commands_run(const char *line, uint8_t rights)
{
    CliCall call = { &OWN_SET, NULL, out_print, rights, &g_line_failed };

    g_run_full = (rights & CLI_CALL_FULL) != 0u;
    g_line_failed = false;
    (void)cli_run(&call, line);
}

size_t commands_state_text(char *text, size_t cap)
{
    telnet_task_stats ts;
    node_status st;
    host_state s;
    char ssid[BOARD_SSID_SIZE];
    char pass[BOARD_PASS_SIZE];
    char ip[20] = "";
    size_t n;
    int stored = board_wifi(ssid, pass);

    memset(pass, 0, sizeof pass);   /* the password is not part of the state */
    telnet_task_get_stats(&ts);
    node_task_get_status(&st);
    if (ts.wifi_up)
    {
        (void)snprintf(ip, sizeof ip, "%u.%u.%u.%u", (unsigned)(ts.ip & 0xFFu),
                       (unsigned)((ts.ip >> 8u) & 0xFFu), (unsigned)((ts.ip >> 16u) & 0xFFu),
                       (unsigned)(ts.ip >> 24u));
    }
    s.wifi_on = ts.wifi_on;
    s.ssid = (stored == 0) ? ssid : "";
    s.wifi_state = ts.wifi_state;
    s.ip = ip;
    s.rssi = ts.wifi_up ? ts.rssi : 0;
    s.hostname = ts.hostname;
    s.baud = spi_tx_task_bit_rate();
    s.log_level = g_console_out_log_level;
    s.wifi_reason = ts.wifi_reason;
    n = host_state_text(&s, text, cap);

    /* XMSGGW's own: the XMSG node on the line and the people on telnet. */
    n = control_frame_line_int(text, cap, n, "node", (long)st.own_node);
    n = control_frame_line(text, cap, n, "link", st.up ? "up" : "down");
    if (st.peer_node >= 0)
    {
        n = control_frame_line_int(text, cap, n, "peer", (long)st.peer_node);
    }
    else
    {
        n = control_frame_line(text, cap, n, "peer", "");
    }
    n = control_frame_line_int(text, cap, n, "users", (long)ts.users_on);
    return n;
}

bool commands_process(char *line)
{
    /* A COMMAND control frame: the PC program on the USB cable is the administrator on the
     * local console. Its view is the one this list's own ADVANCED row set. */
    commands_run(line, (uint8_t)(CLI_CALL_ADMIN | CLI_CALL_LOCAL | (cli_advanced() ? CLI_CALL_FULL : 0u)));
    return !g_line_failed;
}
