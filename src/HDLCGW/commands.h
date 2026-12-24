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

#endif /* COMMANDS_H */
