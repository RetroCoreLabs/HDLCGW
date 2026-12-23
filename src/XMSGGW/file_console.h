/**************************************************************************
** FILE_CONSOLE - LIST-FILES, FILE-STATISTICS and COPY-TERM on the       **
** gateway's console                                                     **
**                                                                       **
** Ronny's request (2026-11-11): the telnet console reads SINTRAN files  **
** on the machines behind the gateway, in SINTRAN's own syntax:          **
**                                                                       **
**   LIST-FILES D100(SYSTEM)                  every file of SYSTEM       **
**   LIST-FILES D100(SYSTEM(password)).:MODE  every MODE file            **
**   FILE-STAT  D100(SYSTEM).CHATVT:MODE      one file's statistics      **
**   COPY-TERM  D100(SYSTEM).CHATVT:MODE      the file shown on the      **
**                                            console, bit 7 cleared     **
**                                                                       **
** or with spaces: LIST-FILES D100 SYSTEM :MODE. Leave the user out and  **
** the gateway user's own SINTRAN account is used (the SINTRAN command,  **
** sintran_accounts.h), with its stored password.                        **
**                                                                       **
** The work is libcosmos' COSMOS file client (fa_client_list and         **
** fa_client_read); SINTRAN itself matches the filter (libxmsg checked   **
** "", "NAME:TYPE", ":SYMB" and ":MODE" live on D100, 2026-11-11). The   **
** answer arrives over XMSG, so the commands answer later: each row's    **
** function starts the work and calls console_command_begin (console.h). **
**                                                                       **
** Node task only. One command at a time for the whole gateway (one      **
** client); another user is told to try again.                           **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#ifndef FILE_CONSOLE_H
#define FILE_CONSOLE_H

#include <stddef.h>
#include <stdint.h>

#include <libxmsg.h>
#include <libxmsg/console/console.h>

/** @brief A machine name or number to its system number: 0, or -1 when unknown. */
typedef int (*file_console_resolve)(const char *name, uint16_t *number);

/** @brief Told when a user typed one of the file commands: the user's place. The gateway
 *         console drops a question it was waiting on (the node number after an admin login). */
typedef void (*file_console_typed)(int place);

/**
 * @brief Buffers (PSRAM). Once, before the tasks run.
 * @param resolve How a machine name is looked up (the same as CONNECT).
 * @param own     This gateway's own system number (refused as a target).
 * @param typed   Called when a user types a file command, or NULL.
 * @return 0 or -1.
 */
int file_console_init(file_console_resolve resolve, uint16_t own, file_console_typed typed);

/** @brief The user at `place` pressed escape or left. From ConsoleServices.command_cancel. */
void file_console_cancel(int place);

/** @brief Work for the node task: start an asked command, feed its output to the console. */
void file_console_pass(XmsgNode *node, ConsoleHost *host, uint32_t now);

/** @brief LIST-FILES, FILE-STAT and COPY-TERM as a table of the command engine (libxmsg
 *         cli/cli.h), for the console's list (console_host_add_commands): found, explained by
 *         HELP, completed by TAB and RUN from these rows, like every other command. Each
 *         row's function starts the work in the console's own task (the node task) and the
 *         answer follows over XMSG, fed to the user by file_console_pass(). The gateway user
 *         whose stored SINTRAN account is used is the session's. */
extern const CliTable FILE_CONSOLE_TABLE;

#endif /* FILE_CONSOLE_H */
