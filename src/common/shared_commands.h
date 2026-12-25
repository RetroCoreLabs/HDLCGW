/**************************************************************************
** SHARED_COMMANDS - the text commands HDLCGW and XMSGGW both have        **
**                                                                        **
** One copy of the commands that do the same thing in both firmwares:     **
** BAUD, CLOCK, LOG, TZ, CORES, TASK, RESET, DOWNLOAD, FIRMWARE,          **
** ADVANCED, EXIT, SETUP and the WiFi sub-commands (JOIN, SETUP, SCAN,    **
** ON, OFF, CONNECT, SHOW, SSID, PASS). Until 2026-12-25 each firmware's  **
** commands.cpp had its own copy, with wording that had drifted apart.    **
**                                                                        **
** A firmware keeps its own table of commands (libxmsg cli/cli.h): the    **
** order and the group headings are its own. For a shared command it      **
** puts one of the SHARED_COMMANDS_ROW_* lines below in that table, so    **
** the help text is one copy too. The few things that differ are in a     **
** small table the firmware defines (SHARED_COMMANDS_CONFIG): how the board **
** is restarted (XMSGGW says goodbye to its telnet users first) and a     **
** few words.                                                             **
**                                                                        **
** The answers go out through common/console_out.h, as every command's    **
** do; "not carried out" is told through the call the engine hands the    **
** handler (cli_fail).                                                    **
**                                                                        **
** PC tests: the command suites of both firmwares run this file          **
** (tests/test_commands.cpp for XMSGGW, tests/test_hd_commands.cpp for    **
** HDLCGW).                                                               **
**                                                                        **
** Ronny Hansen                                                           **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen          **
***************************************************************************/

#ifndef SHARED_COMMANDS_H
#define SHARED_COMMANDS_H

#include <stdbool.h>
#include <stdint.h>

#include "libxmsg/cli/cli.h"

/** What differs between the firmwares in the shared commands. */
typedef struct
{
    /** Restart the board (RESET, FIRMWARE SWITCH). HDLCGW: at once. XMSGGW: its telnet users
     *  are told and closed first. */
    void (*restart)(void);
    /** Restart into the chip's download mode (DOWNLOAD). */
    void (*restart_download)(void);
    /** What runs beside the line driver, for the CORES text: "line" or "line and node". */
    const char *cores_line;
    /** What the full view adds to, for the ADVANCED text: "STATUS, STAT and INFO". */
    const char *advanced_more;
    /** What WIFI OFF answers (what is gone with the radio differs: frames stay on USB in
     *  HDLCGW, telnet and FTP are gone in XMSGGW). */
    const char *wifi_off_text;
} shared_commands_config;

/** The firmware's table: each firmware defines it once, in its commands.cpp. */
extern const shared_commands_config SHARED_COMMANDS_CONFIG;

/* The handlers, in the shape the command engine calls (cli.h CliHandler): the call says who
 * asks and takes "not carried out"; args is what follows the command word, or "" / NULL. */

/** @brief HELP: the list, or one command; the engine writes all of it from the rows. */
void shared_commands_help(const CliCall *call, const char *args);
/** @brief ADVANCED [ON|OFF]: the short or the full view (common/cli_view.h). */
void shared_commands_advanced(const CliCall *call, const char *args);
/** @brief EXIT: leave the USB text console, back to frames (common/host_input.h). */
void shared_commands_exit(const CliCall *call, const char *args);
/** @brief LOG [0..5]: show or set how much is logged to the PC program. */
void shared_commands_log(const CliCall *call, const char *args);
/** @brief TZ [<posix zone>|DEFAULT]: show or store the time zone. */
void shared_commands_tz(const CliCall *call, const char *args);
/** @brief BAUD [<bit/s>|MAX|DEFAULT|HELP]: show or set the transmit clock rate (stored). */
void shared_commands_baud(const CliCall *call, const char *args);
/** @brief What BAUD ? and BAUD HELP print (a row's `explain`). */
void shared_commands_baud_help(const CliCall *call);
/** @brief CLOCK [ON|OFF]: run or stop the transmit clock. */
void shared_commands_clock(const CliCall *call, const char *args);
/** @brief CORES [FLOAT|LINE1|LINE0|DEFAULT]: which core the tasks get (after RESET). */
void shared_commands_cores(const CliCall *call, const char *args);
/** @brief TASK: the running tasks, their free stack and CPU time. */
void shared_commands_task(const CliCall *call, const char *args);
/** @brief RESET: restart the board. */
void shared_commands_reset(const CliCall *call, const char *args);
/** @brief DOWNLOAD: restart into the download mode, for new firmware over USB. */
void shared_commands_download(const CliCall *call, const char *args);
/** @brief FIRMWARE [SWITCH]: show both firmware slots, or restart into the other one. */
void shared_commands_firmware(const CliCall *call, const char *args);
/** @brief WIFI JOIN <name> <password>: try the network; the station stores both and turns
 *         WiFi on once it has joined, and says the result when it is known (wifi_station_try). */
void shared_commands_wifi_join(const CliCall *call, const char *args);
/** @brief SETUP / WIFI SETUP: the questions on the USB text console. */
void shared_commands_wifi_setup(const CliCall *call, const char *args);
/** @brief WIFI SCAN: list the networks the board can see. */
void shared_commands_wifi_scan(const CliCall *call, const char *args);
/** @brief WIFI ON: radio on, join now and after every reset. */
void shared_commands_wifi_on(const CliCall *call, const char *args);
/** @brief WIFI OFF: radio down, stored. */
void shared_commands_wifi_off(const CliCall *call, const char *args);
/** @brief WIFI CONNECT: drop the connection and join again now. */
void shared_commands_wifi_connect(const CliCall *call, const char *args);
/** @brief WIFI SHOW: the stored name and password (USB console only: the row says so). */
void shared_commands_wifi_show(const CliCall *call, const char *args);
/** @brief WIFI SSID <name>: store the network name and join with it. */
void shared_commands_wifi_ssid(const CliCall *call, const char *args);
/** @brief WIFI PASS <password>: store the password and join with it. */
void shared_commands_wifi_pass(const CliCall *call, const char *args);

/* ---- the rows: one line of a firmware's command table each (cli.h CliCommand) ----
 * `g` is the firmware's own group number for the row. The marks: CLI_SHORT = in the short
 * HELP; CLI_ADMIN = for the administrator only (on the USB port that is everybody);
 * CLI_LOCAL = runs on the USB console only; CLI_EXACT = must be typed in full. */
// clang-format off
#define SHARED_COMMANDS_ROW_SETUP(g) \
    { "SETUP", g, CLI_SHORT | CLI_ADMIN | CLI_LOCAL, "", \
      "Join a WiFi network step by step (pick it, type its password)", \
      "Scans, lists the networks with numbers, asks which one and for its password, then joins.\n" \
      "It asks questions, so it needs the USB text console.\n" \
      "In one line instead: WIFI JOIN <name> <password>", shared_commands_wifi_setup, NULL, NULL }
/* The summary is the firmware's: what the port carries after EXIT differs. */
#define SHARED_COMMANDS_ROW_EXIT(g, summary) \
    { "EXIT", g, CLI_SHORT, "", summary, NULL, shared_commands_exit, NULL, NULL }
#define SHARED_COMMANDS_ROW_BAUD(g) \
    { "BAUD", g, CLI_SHORT | CLI_ADMIN, "[<bit/s>|MAX|DEFAULT]", \
      "Show or set the speed this board sends at (stored, same in HDLCGW and XMSGGW)", NULL, \
      shared_commands_baud, NULL, shared_commands_baud_help }
#define SHARED_COMMANDS_ROW_CLOCK(g) \
    { "CLOCK", g, CLI_ADMIN, "[ON|OFF]", "Run or stop the transmit clock (OFF makes the line quiet)", \
      "With the clock off, frames wait until CLOCK ON.", shared_commands_clock, NULL, NULL }
#define SHARED_COMMANDS_ROW_LOG(g) \
    { "LOG", g, CLI_ADMIN, "[0..5]", "Log level: 0 off, 1 error, 2 warn, 3 info, 4 debug, 5 trace", \
      "The log goes to a program on the USB port that has asked for it (a LOG frame per line).", \
      shared_commands_log, NULL, NULL }
#define SHARED_COMMANDS_ROW_TASK(g) \
    { "TASK", g, 0, "", "The running tasks: state, priority, free stack, CPU time", NULL, \
      shared_commands_task, NULL, NULL }
#define SHARED_COMMANDS_ROW_TZ(g) \
    { "TZ", g, CLI_SHORT | CLI_ADMIN, "[<posix zone>|DEFAULT]", \
      "Time zone for the date and time (stored; default CET)", \
      "A POSIX zone text. Example: TZ CET-1CEST,M3.5.0,M10.5.0/3\n" \
      "The time itself comes from the network (NTP) once WiFi is up. Same in HDLCGW and XMSGGW.", \
      shared_commands_tz, NULL, NULL }
/* The detail is the firmware's: what else ends with the restart (NULL: nothing to add). */
#define SHARED_COMMANDS_ROW_RESET(g, detail) \
    { "RESET", g, CLI_SHORT | CLI_EXACT | CLI_ADMIN, "", "Restart the board", detail, \
      shared_commands_reset, NULL, NULL }
#define SHARED_COMMANDS_ROW_DOWNLOAD(g) \
    { "DOWNLOAD", g, CLI_SHORT | CLI_EXACT | CLI_ADMIN, "", \
      "Restart ready for new firmware over USB, no button needed", \
      "The board then shows as USB 303A:0002 until new firmware is written and it is reset.", \
      shared_commands_download, NULL, NULL }
/* The summary names the other firmware, so it is the firmware's. */
#define SHARED_COMMANDS_ROW_FIRMWARE(g, summary) \
    { "FIRMWARE", g, 0, "[SWITCH]", summary, NULL, shared_commands_firmware, NULL, NULL }
#define SHARED_COMMANDS_ROW_CORES(g) \
    { "CORES", g, CLI_ADMIN, "[FLOAT|LINE1|LINE0|DEFAULT]", \
      "Which CPU core the tasks run on (two-core chips)", \
      "A new setting is used after RESET. CORES alone explains each choice.", \
      shared_commands_cores, NULL, NULL }
/* The summary and the detail say what the full view adds in this firmware. */
#define SHARED_COMMANDS_ROW_ADVANCED(g, summary) \
    { "ADVANCED", g, CLI_SHORT | CLI_ADMIN, "[ON|OFF]", summary, \
      "Every command works in both views; the view only changes what is shown.\n" \
      "Not stored: after a restart the board is in the short view again.", \
      shared_commands_advanced, NULL, NULL }

/* The WiFi sub-commands, in two parts so a firmware can put its own STATUS row between them
 * (and more rows after). The texts of OFF say what is gone with the radio in that firmware. */
#define SHARED_COMMANDS_WIFI_ROWS_FIRST \
    { "JOIN", 0, CLI_ADMIN, "<name> <password>", "Try a network; stored and switched on once it has joined", \
      "The answer comes at once; the result (joined or not) follows within 15 s, and WIFI STATUS\n" \
      "shows it. What was stored is kept until the new network has joined, so a mistyped\n" \
      "password never replaces one that works.\n" \
      "A name with spaces cannot be typed here: use SETUP.\nLeave the password out for an open network.", \
      shared_commands_wifi_join, NULL, NULL }, \
    { "SETUP", 0, CLI_EXACT | CLI_ADMIN | CLI_LOCAL, "", "Scan, pick a network by number, type its password", \
      NULL, shared_commands_wifi_setup, NULL, NULL }, \
    { "SCAN", 0, 0, "", "List the networks the board can see (2.4 GHz only)", NULL, \
      shared_commands_wifi_scan, NULL, NULL }
#define SHARED_COMMANDS_WIFI_ROWS_REST(off_summary, off_detail) \
    { "ON", 0, CLI_ADMIN, "", "Turn WiFi on: join now and after every reset", NULL, \
      shared_commands_wifi_on, NULL, NULL }, \
    { "OFF", 0, CLI_ADMIN, "", off_summary, off_detail, shared_commands_wifi_off, NULL, NULL }, \
    { "CONNECT", 0, CLI_ADMIN, "", "Drop the connection and join again now", NULL, \
      shared_commands_wifi_connect, NULL, NULL }, \
    { "SHOW", 0, CLI_EXACT | CLI_ADMIN | CLI_LOCAL, "", \
      "Show the stored name and password (USB console only)", NULL, shared_commands_wifi_show, NULL, NULL }, \
    { "SSID", 0, CLI_ADMIN, "<name>", "Store the network name (1 to 32 characters) and join with it", \
      NULL, shared_commands_wifi_ssid, NULL, NULL }, \
    { "PASS", 0, CLI_LITERAL | CLI_ADMIN, "<password>", \
      "Store the password (up to 64; none: open network) and join with it", NULL, \
      shared_commands_wifi_pass, NULL, NULL }
// clang-format on

#endif /* SHARED_COMMANDS_H */
