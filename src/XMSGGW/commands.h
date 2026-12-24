/**************************************************************************
** COMMANDS - text commands of the debug console                         **
**                                                                       **
** One line in, one handler out. The table of commands is in             **
** commands.cpp; the command engine in libxmsg (libxmsg/cli/cli.h)      **
** finds the command, runs its handler and writes HELP from that table.  **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/
#ifndef COMMANDS_H
#define COMMANDS_H

#include <stdbool.h>
#include <stddef.h>

#include <libxmsg.h>
#include <libxmsg/console/console.h>
#include "libxmsg/cli/cli.h"

/**
 * @brief Parse and run one console line.
 *
 * The first word is the command, the rest is passed to its handler. Prints
 * a message for an unknown command.
 *
 * @param[in,out] line  NUL-terminated line. Not changed.
 * @return true when the line was carried out (or asked for help, or was empty); false when it
 *         was not: no such command, a wrong argument, something refused, a thing that did not
 *         work. The text says why to a person; a COMMAND control frame's reply carries this
 *         as its ERROR flag, so a program need not read the text (libhdlc control-frames.md).
 */
bool commands_process(char *line);

/**
 * @brief The text of a STATE_REPLY control frame: what the firmware is doing now, as
 *        "key=value\n" lines. First the keys every firmware has (common/host_lines.h), then
 *        this firmware's own (README, "State").
 * @param[out] text  Receives the lines. Not zero-terminated.
 * @param[in]  cap   Room in text.
 * @return Bytes written. A line that does not fit is left out whole.
 */
size_t commands_state_text(char *text, size_t cap);

/**
 * @brief The gateway's own commands (STATUS, WIFI, BAUD, LINK ...) as one table of the command
 *        engine in libxmsg (cli/cli.h). gw_console.cpp adds it to the telnet console's list,
 *        after the console core's table (CONNECT, LIST, HELP, INFO, EXIT ...), the file
 *        commands and its own NODE, RESTART, FIRMWARE and SINTRAN; a row of an earlier table
 *        hides a row of the same name here. One list for the USB and telnet consoles (Ronny,
 *        2026-11-12).
 *
 *        Rights are marks on the rows: an ordinary user may run STATUS, STAT, INSPECT, TASK
 *        and WIFI [STATUS|SCAN]; everything else is the administrator's (CLI_ADMIN). TERM (a
 *        terminal session printed on the USB port), SETUP and WIFI SETUP (they ask questions)
 *        and WIFI SHOW (the password) run on the USB console only (CLI_LOCAL).
 *
 *        The table is `posted`: the console only finds its rows, and the console task runs
 *        them (commands_run), so a slow command never holds up the XMSG link.
 */
extern const CliTable COMMANDS_TABLE;

/**
 * @brief Whether a line names a command of COMMANDS_TABLE by its FULL name, for a caller with
 *        these rights. gw_console.cpp asks before it posts a line to the console task.
 * @param[in] line    The line; the first word counts.
 * @param[in] rights  CLI_CALL_* of who typed it.
 * @return true when it is one of this table's commands.
 */
bool commands_has(const char *line, uint8_t rights);

/**
 * @brief Run a line against this file's commands, for a caller with these rights. The text
 *        goes through console_out. Console task only.
 * @param[in] line    The line.
 * @param[in] rights  CLI_CALL_* of who typed it (administrator, on the USB console, full view).
 */
void commands_run(const char *line, uint8_t rights);

#endif /* COMMANDS_H */
