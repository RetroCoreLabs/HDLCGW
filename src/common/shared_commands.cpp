/**************************************************************************
** SHARED_COMMANDS - the text commands HDLCGW and XMSGGW both have        **
**                                                                        **
** See shared_commands.h. Taken from HDLCGW/commands.cpp and              **
** XMSGGW/commands.cpp, which each had a copy. Where the two had drifted  **
** apart, HDLCGW's behaviour is the one kept (Ronny 2026-12-25: XMSGGW's  **
** WiFi is to work the same as HDLCGW's): WIFI SSID and WIFI PASS join    **
** with the new value at once, WIFI JOIN waits and says whether it        **
** worked.                                                                **
**                                                                        **
** Two answers are read by the PC program (HdlcGatewayTest) and must      **
** keep their first words: "Baud rate set to" and "Log level".            **
**                                                                        **
** Ronny Hansen                                                           **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen          **
***************************************************************************/

#include "shared_commands.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "libhdlc/control_frame.h"
#include "libhdlc/esp32s2/spi_tx_task.h"

#include "board.h"
#include "cli_view.h"
#include "console_out.h"
#include "cores.h"
#include "host_input.h"
#include "wifi_station.h"

/* The firmware's table (shared_commands.h); a firmware that leaves it out does not link. */
static const shared_commands_config *const g_config = &SHARED_COMMANDS_CONFIG;

void shared_commands_help(const CliCall *call, const char *args)
{
    cli_help(call, args);
}

void shared_commands_advanced(const CliCall *call, const char *args)
{
    int on = cli_on_off(args);

    if (on == -2)
    {
        console_out_println("ADVANCED ON or ADVANCED OFF");
        cli_fail(call);
        return;
    }
    if (on >= 0)
    {
        cli_set_advanced(on == 1);
    }
    if (cli_advanced())
    {
        console_out_printf("View: full. HELP lists every command; %s show more. "
                           "ADVANCED OFF goes back.\r\n", g_config->advanced_more);
    }
    else
    {
        console_out_println("View: short. Every command works; HELP ALL lists them, "
                            "ADVANCED ON shows them by default.");
    }
}

void shared_commands_exit(const CliCall *call, const char *args)
{
    (void)call;
    (void)args;
    console_out_println("Leaving the text console...");
    /* The task that owns the port sees the change after this line and tells the host
     * (host_input.cpp). */
    g_console_mode = CONSOLE_FORWARDING;
}

void shared_commands_log(const CliCall *call, const char *args)
{
    static const char *const NAMES[] = { "OFF", "ERROR", "WARN", "INFO", "DEBUG", "TRACE" };

    if (args != NULL && *args != '\0')
    {
        char *end = NULL;
        unsigned long value = strtoul(args, &end, 10);
        if (end == args || *end != '\0' || value > CONTROL_FRAME_LOG_TRACE)
        {
            console_out_println("Usage: LOG [0..5]");
            cli_fail(call);
            return;
        }
        g_console_out_log_level = (uint8_t)value;
    }
    /* The PC program looks for "Log level" in this answer. */
    console_out_printf("Log level %u (%s)\r\n", (unsigned)g_console_out_log_level,
                       NAMES[g_console_out_log_level]);
}

void shared_commands_tz(const CliCall *call, const char *args)
{
    char tz[BOARD_TZ_SIZE];

    if (args != NULL && *args != '\0')
    {
        const char *use = (strcasecmp(args, "DEFAULT") == 0) ? "" : args;
        if (board_set_timezone(use) != 0)
        {
            console_out_printf("The zone could not be stored (at most %u characters).\r\n",
                               (unsigned)(BOARD_TZ_SIZE - 1u));
            cli_fail(call);
            return;
        }
    }
    board_timezone(tz, sizeof tz);
    console_out_printf("Time zone: %s\r\n", tz);
}

/* ------------------------------------------------------ the line */

void shared_commands_baud_help(const CliCall *call)
{
    /* Written through the call, not console_out: XMSGGW's telnet console asks for this text
     * in its own task (BAUD ?), and the answer must go to the user who asked. */
    cli_printf(call, "BAUD sets the clock this board SENDS on the line. The receive side follows\r\n"
                     "whatever clock the far end sends, so it needs no setting.\r\n"
                     "  BAUD            show the rate now\r\n");
    cli_printf(call, "  BAUD <bit/s>    any whole number from %u to %u, for example BAUD 307200\r\n",
               (unsigned)BOARD_RATE_MIN, (unsigned)BOARD_RATE_MAX);
    cli_printf(call, "  BAUD MAX        %u, the most the chip's clock divider gives\r\n",
               (unsigned)BOARD_RATE_MAX);
    cli_printf(call, "  BAUD DEFAULT    %u\r\n", (unsigned)BOARD_RATE_DEFAULT);
    cli_printf(call, "The design rate is 307200. The rate is stored and used by HDLCGW and XMSGGW alike.\r\n");
}

/* Transmit clock range (BOARD_RATE_MIN..BOARD_RATE_MAX, board.h): the same limits as
 * RC422Dev's setTXBaudRate(). The SPI master divides 80 MHz, so any value in the range is
 * reachable within a fraction of a percent; 983000 is the most the divider gives cleanly and
 * the design rate is 307200. The receive side follows the far end's clock. */

/**
 * @brief Set the transmit clock rate and store it for both firmwares (board.h), so it
 *        survives a restart and a switch to the other firmware.
 * @param[in] call  Takes "not carried out" when the rate could not be stored.
 * @param[in] rate  Bit rate.
 * @return true when the clock runs at the rate; false when it is out of range (said).
 */
static bool shared_commands_set_rate(const CliCall *call, uint32_t rate)
{
    if (rate < BOARD_RATE_MIN || rate > BOARD_RATE_MAX)
    {
        console_out_printf("Bit rate must be %u..%u.\r\n", (unsigned)BOARD_RATE_MIN,
                           (unsigned)BOARD_RATE_MAX);
        return false;
    }
    spi_tx_task_set_bit_rate(rate);
    if (board_set_rate(rate) != 0)
    {
        /* The clock runs at the new rate, but the next start will not have it: the command
         * was only half carried out, and a program must know. */
        console_out_println("Rate set, but could not be stored.");
        cli_fail(call);
    }
    return true;
}

void shared_commands_baud(const CliCall *call, const char *args)
{
    const char *word = "";
    uint32_t rate;

    if (args == NULL || *args == '\0')
    {
        console_out_printf("Current baud rate: %u\r\n", (unsigned)spi_tx_task_bit_rate());
        console_out_println("BAUD HELP lists the options.");
        return;
    }
    /* BAUD HELP and BAUD ? never get here: the engine answers them with
     * shared_commands_baud_help (the row's `explain`). */
    if (strcasecmp(args, "MAX") == 0)
    {
        rate = BOARD_RATE_MAX;
        word = "MAX ";
    }
    else if (strcasecmp(args, "DEFAULT") == 0)
    {
        rate = BOARD_RATE_DEFAULT;
        word = "DEFAULT ";
    }
    else
    {
        char *end = NULL;
        unsigned long value = strtoul(args, &end, 10);
        if (end == args || *end != '\0')
        {
            console_out_println("Not a number, MAX, DEFAULT or HELP.");
            shared_commands_baud_help(call);
            cli_fail(call);
            return;
        }
        rate = (uint32_t)value;
    }
    if (!shared_commands_set_rate(call, rate))
    {
        cli_fail(call);   /* shared_commands_set_rate said why */
        return;
    }
    /* The PC program looks for "Baud rate set to " and reads the number after it; with MAX
     * or DEFAULT the number is in brackets, as it always was. */
    if (*word != '\0')
    {
        console_out_printf("Baud rate set to %s(%u)\r\n", word, (unsigned)spi_tx_task_bit_rate());
    }
    else
    {
        console_out_printf("Baud rate set to %u\r\n", (unsigned)spi_tx_task_bit_rate());
    }
}

void shared_commands_clock(const CliCall *call, const char *args)
{
    if (args == NULL || *args == '\0')
    {
        console_out_printf("Transmit clock is %s\r\n", spi_tx_task_clock_enabled() ? "ON" : "OFF");
    }
    else if (strcasecmp(args, "ON") == 0)
    {
        spi_tx_task_set_clock_enabled(true);
        console_out_println("Transmit clock ON: idle ones are clocked out between frames.");
    }
    else if (strcasecmp(args, "OFF") == 0)
    {
        spi_tx_task_set_clock_enabled(false);
        console_out_println("Transmit clock OFF: line quiet, frames wait until CLOCK ON.");
    }
    else
    {
        console_out_println("Usage: CLOCK ON|OFF");
        cli_fail(call);
    }
}

/* ------------------------------------------------------ the board */

void shared_commands_cores(const CliCall *call, const char *args)
{
    if (args != NULL && *args != '\0')
    {
        int mode = (strcasecmp(args, "DEFAULT") == 0) ? -1 : cores_parse(args);
        if (mode == -1 && strcasecmp(args, "DEFAULT") != 0)
        {
            console_out_println("Usage: CORES [FLOAT|LINE1|LINE0|DEFAULT]");
            cli_fail(call);
            return;
        }
        if (board_set_cores(mode) != 0)
        {
            console_out_println("Could not store the core setting.");
            cli_fail(call);
            return;
        }
    }
    console_out_printf("Core setting %s, tasks of this run made with %s; this chip has %d core(s)%s.\r\n",
                       cores_name(board_cores()), cores_name(board_cores_active()),
                       (int)SOC_CPU_CORES_NUM,
                       (board_cores() != board_cores_active()) ? "; RESET to use the new setting" : "");
    console_out_printf("FLOAT: FreeRTOS chooses. LINE1: %s on core 1, the rest and WiFi on core 0.\r\n",
                       g_config->cores_line);
    console_out_printf("LINE0: %s on core 0, the rest on core 1. One-core chips ignore it.\r\n",
                       g_config->cores_line);
}

void shared_commands_task(const CliCall *call, const char *args)
{
    UBaseType_t count = uxTaskGetNumberOfTasks();
    TaskStatus_t *status = (TaskStatus_t *)malloc(count * sizeof(TaskStatus_t));

    (void)args;
    if (status == NULL)
    {
        console_out_println("Out of memory");
        cli_fail(call);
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

void shared_commands_reset(const CliCall *call, const char *args)
{
    (void)call;
    (void)args;
    console_out_println("Resetting...");
    console_out_flush();
    g_config->restart();
}

void shared_commands_download(const CliCall *call, const char *args)
{
    (void)call;
    (void)args;
    console_out_println("Restarting into the download mode; the board then shows as USB 303A:0002.");
    console_out_flush();
    g_config->restart_download();
}

void shared_commands_firmware(const CliCall *call, const char *args)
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
        cli_fail(call);
        return;
    }
    if (board_firmware_switch(text, sizeof text) != 0)
    {
        console_out_printf("%s", text);
        cli_fail(call);   /* board_firmware_switch said why */
        return;
    }
    console_out_printf("%s", text);
    console_out_flush();
    g_config->restart();
}

/* ------------------------------------------------------ WiFi */

/**
 * @brief Whether the radio is free for a scan. While WIFI JOIN is trying a network it is not:
 *        a scan stops the join in progress (board.cpp, scan_wait), so the trial would fail
 *        for a reason that has nothing to do with the name or the password (seen on the
 *        bench 2026-12-26: "The WiFi radio stayed busy for 5 s"). Says so and marks the
 *        command as failed.
 * @param[in] call  This run.
 * @return true when a scan may start.
 */
static bool wifi_radio_free(const CliCall *call)
{
    if (wifi_station_trying())
    {
        console_out_printf("WIFI JOIN is trying a network now. Give it up to %u s, then ask again.\r\n",
                           (unsigned)(WIFI_STATION_TRY_MS / 1000u));
        cli_fail(call);
        return false;
    }
    return true;
}

void shared_commands_wifi_setup(const CliCall *call, const char *args)
{
    (void)args;
    if (!wifi_radio_free(call))   /* the questions begin with a scan */
    {
        return;
    }
    if (!host_input_wifi_setup())
    {
        console_out_println("WIFI SETUP asks questions: open the USB text console "
                            "(ESC ESC ESC) and type it there.");
        cli_fail(call);
    }
}

void shared_commands_wifi_scan(const CliCall *call, const char *args)
{
    (void)args;
    if (!wifi_radio_free(call))
    {
        return;
    }
    /* The scan takes seconds: its first line goes to the asker before the wait. */
    if (!board_wifi_scan(console_out_print, console_out_reply_push))
    {
        cli_fail(call);   /* the scan said why it could not be done */
    }
}

void shared_commands_wifi_show(const CliCall *call, const char *args)
{
    (void)call;
    (void)args;
    board_wifi_show(console_out_print);
}

void shared_commands_wifi_on(const CliCall *call, const char *args)
{
    (void)call;
    (void)args;
    wifi_station_set_enabled(true);
    console_out_println("WiFi ON: joining, and again after every reset.");
}

void shared_commands_wifi_off(const CliCall *call, const char *args)
{
    (void)call;
    (void)args;
    wifi_station_set_enabled(false);
    console_out_println(g_config->wifi_off_text);
}

void shared_commands_wifi_connect(const CliCall *call, const char *args)
{
    (void)call;
    (void)args;
    wifi_station_reconnect();
    console_out_println("Joining the network again; WIFI STATUS shows when it is up.");
}

/**
 * @brief Store a network name as typed: spaces at the ends are dropped (board_trim_ssid
 *        says why), 1 to 32 characters.
 * @param[in] typed  The name.
 * @return 0 when stored, -1 when it is not a name or could not be stored.
 */
static int shared_commands_store_ssid(const char *typed)
{
    char ssid[BOARD_SSID_SIZE];

    if (board_trim_ssid(typed, ssid, sizeof ssid) < 0)
    {
        return -1;
    }
    return board_set_wifi_ssid(ssid);
}

void shared_commands_wifi_ssid(const CliCall *call, const char *args)
{
    if (shared_commands_store_ssid((args != NULL) ? args : "") != 0)
    {
        console_out_println("Not stored: the name must be 1 to 32 characters.");
        cli_fail(call);
        return;
    }
    wifi_station_reconnect();   /* the station joins with it at once */
    console_out_println("Network name stored; joining with it now.");
}

void shared_commands_wifi_pass(const CliCall *call, const char *args)
{
    if (board_set_wifi_pass((args != NULL) ? args : "") != 0)
    {
        console_out_println("Not stored: the password is at most 64 characters.");
        cli_fail(call);
        return;
    }
    wifi_station_reconnect();
    console_out_println("Password stored (not shown); joining with it now.");
}

void shared_commands_wifi_join(const CliCall *call, const char *args)
{
    char name[BOARD_SSID_SIZE];
    size_t n = 0;
    int rc;

    if (args == NULL || *args == '\0')
    {
        console_out_println("WIFI JOIN <name> <password> (a name with spaces: use SETUP)");
        cli_fail(call);
        return;
    }
    /* The name is the first word (the command line comes without spaces in front). */
    while (args[n] != '\0' && args[n] != ' ' && n + 1u < sizeof name)
    {
        name[n] = args[n];
        n++;
    }
    name[n] = '\0';
    /* Longer than a name may be: refused here, or its tail would become the password. */
    if (n == 0 || (args[n] != '\0' && args[n] != ' '))
    {
        console_out_println("Not joined: the name must be 1 to 32 characters.");
        cli_fail(call);
        return;
    }
    args += n;
    while (*args == ' ')
    {
        args++;
    }
    /* Nothing is stored here: the station tries the network first and stores the name and
     * password only when it has joined (wifi_station_try), so a mistyped password never
     * replaces one that works. And nothing waits here: this task has the USB port (and in
     * HDLCGW the frames) to serve; the result comes from the station when it is known. */
    rc = wifi_station_try(name, args);
    if (rc == -2)
    {
        console_out_println("Not started: an earlier WIFI JOIN is still trying.");
        cli_fail(call);
        return;
    }
    if (rc != 0)
    {
        console_out_println("Not joined: the password is at most 64 characters.");
        cli_fail(call);
        return;
    }
    console_out_printf("Joining \"%s\" ... the result comes within %u s, and WIFI STATUS shows it.\r\n"
                       "What is stored now is kept until this network has joined.\r\n",
                       name, (unsigned)(WIFI_STATION_TRY_MS / 1000u));
}
