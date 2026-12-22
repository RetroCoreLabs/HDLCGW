/**************************************************************************
** COMMANDS - text commands of the debug console                         **
**                                                                       **
** One line in, one handler out. The table of commands is in             **
** commands.cpp; the shared engine (../common/cli.h) finds the command,  **
** runs its handler and writes HELP from that table.                     **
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
 */
void commands_process(char *line);

#endif /* COMMANDS_H */
