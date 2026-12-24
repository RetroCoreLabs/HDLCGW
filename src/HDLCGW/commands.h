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

#include <stddef.h>

/**
 * @brief Parse and run one console line.
 *
 * The first word is the command (or a start of its name that fits only one), the rest
 * is passed to its handler. "?" and HELP ask for help. Prints a message for an unknown
 * command, with the closest name when there is one.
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

#endif /* COMMANDS_H */
