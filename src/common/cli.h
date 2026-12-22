/**************************************************************************
** CLI - the command engine of the text console, shared by both firmwares **
**                                                                       **
** HDLCGW and XMSGGW each have a table of commands. This file is the one **
** piece of code that reads such a table: it finds the command a line    **
** names, runs its handler, and writes every kind of help from the same  **
** rows. A firmware adds a command by adding one row; no dispatch code   **
** and no help text is written by hand anywhere else.                    **
**                                                                       **
** What the engine does for every table (Ronny, 2026-12-22):             **
**   - HELP               the short list, or every command by group in   **
**                        the full view (ADVANCED ON, cli_view.h)        **
**   - HELP ALL           every command, by group                        **
**   - HELP <command>     what one command takes, its sub-commands and   **
**     <command> ?        its long text; also HELP WIFI JOIN, WIFI JOIN ?**
**   - ?                  the same as HELP                               **
**   - a command may be shortened to any start of its name that fits     **
**     only one command (STATU, ADV). When it fits several, the engine   **
**     LISTS them (Cisco IOS only says "ambiguous"; Junos lists).        **
**   - a typo gets "Did you mean ...?" (never run, only suggested)       **
**   - a command marked CLI_EXACT (RESET, DOWNLOAD) must be typed in     **
**     full, so a shortened word never restarts a board by accident      **
**   - sub-commands (WIFI JOIN, TCP SERVER) are rows of a second table   **
**     the command's row points at                                       **
**                                                                       **
** Also here: two small helpers for tidy output, a heading and an        **
** aligned "label   value" line, so both firmwares' screens look alike.  **
**                                                                       **
** No Arduino or ESP code, so the PC tests build this file as it is.     **
** Everything is const tables in flash plus a few bytes of stack: the S2 **
** has no static RAM to spare (HDLCGW/CLAUDE.md).                        **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#ifndef CLI_H
#define CLI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Handler of one command or sub-command.
 * @param[in] args  The rest of the line with leading spaces removed, or NULL when nothing
 *                  follows. Trailing spaces are kept: they can belong to a WiFi password.
 */
typedef void (*cli_handler)(const char *args);

/** @brief Where the engine's text goes. The text carries its own CR LF. */
typedef void (*cli_print)(const char *text);

/** @name Row flags
 *  @{ */
#define CLI_SHORT   0x01u   /**< listed by HELP in the short view (the commands a newcomer needs) */
#define CLI_HIDDEN  0x02u   /**< works when typed in full, never listed (old spellings scripts send) */
#define CLI_EXACT   0x04u   /**< must be typed in full: a one-way command (RESET, DOWNLOAD, CLEAR) */
#define CLI_FREE    0x08u   /**< has sub-commands AND takes other words: a word that is no
                                 sub-command goes to the handler (REMOTE <host> <port>) */
#define CLI_LITERAL 0x10u   /**< the arguments are text as typed (a password): a lone "?" or
                                 "HELP" after it is an argument, not a request for help */
/** @} */

/** @brief One row of a command table: a command, or a sub-command of one. */
typedef struct cli_command
{
    const char *name;                 /**< the word, upper case; NULL ends a table */
    uint8_t group;                    /**< index into cli_table.groups (top-level rows only) */
    uint8_t flags;                    /**< CLI_* flags */
    const char *args;                 /**< what follows the name, "<bit/s>|MAX|DEFAULT", or "" */
    const char *summary;              /**< one line, what it does, plain words */
    const char *detail;               /**< more lines for HELP <command> ('\n' between), or NULL */
    cli_handler handler;              /**< what runs; gets the words after the name */
    const struct cli_command *subs;   /**< sub-commands, ended by a row with name NULL, or NULL */
    void (*explain)(void);            /**< prints help that needs numbers known only at run
                                           time (the BAUD limits of this chip), or NULL */
} cli_command;

/** @brief The end row of a table of cli_command. */
#define CLI_END { NULL, 0, 0, NULL, NULL, NULL, NULL, NULL, NULL }

/** @brief A firmware's command set. */
typedef struct
{
    const char *title;                /**< "HDLCGW": heads the help */
    const cli_command *commands;      /**< the rows, ended by CLI_END */
    const char *const *groups;        /**< group headings for the full list, ended by NULL */
    cli_print print;                  /**< where the text goes */
    const char *short_footer;         /**< last lines of the short HELP ('\n' between), or NULL */
} cli_table;

/**
 * @brief Run one console line against a table: find the command (and sub-command), answer
 *        a request for help, or run the handler. Prints the answer for an unknown, an
 *        unclear or a shortened one-way command. An empty line does nothing.
 * @param[in] table  The command set.
 * @param[in] line   The line as typed, NUL terminated. Not changed.
 */
void cli_run(const cli_table *table, const char *line);

/**
 * @brief Print help: the list, or one command.
 * @param[in] table  The command set.
 * @param[in] args   NULL or empty: the short list in the short view, every command in the
 *                   full view. "ALL": every command. Else the words of a command and its
 *                   sub-command ("WIFI", "WIFI JOIN").
 */
void cli_help(const cli_table *table, const char *args);

/**
 * @brief Find a top-level command the way cli_run does: the full name in any case, or a
 *        start of it (two characters or more) that fits one listed command only.
 * @param[in]  table    The command set.
 * @param[in]  word     The word; it ends at a space or at the NUL.
 * @param[out] matches  How many commands the word fits (0, 1, or more when unclear); may
 *                      be NULL.
 * @return The row when exactly one fits, else NULL.
 */
const cli_command *cli_find(const cli_table *table, const char *word, int *matches);

/**
 * @brief Read ON or OFF, any case, spaces after it allowed.
 * @param[in] args  The argument text, or NULL.
 * @retval 1   ON
 * @retval 0   OFF
 * @retval -1  nothing was given (NULL or only spaces)
 * @retval -2  something else
 */
int cli_on_off(const char *args);

/**
 * @brief Print a heading line for a block of cli_field lines.
 * @param[in] print  Where it goes.
 * @param[in] title  The heading, for example "Line".
 */
void cli_heading(cli_print print, const char *title);

/**
 * @brief Print one "  label                    value" line: the label padded to a fixed
 *        column so a block of them lines up. The value is printf text.
 * @param[in] print  Where it goes.
 * @param[in] label  What the value is, plain words.
 * @param[in] fmt    printf format of the value, then its arguments.
 */
void cli_field(cli_print print, const char *label, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

#endif /* CLI_H */
