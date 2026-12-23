/**************************************************************************
** CLI_VIEW - the short and the full view of the text console            **
**                                                                       **
** Both firmwares have many commands, and most are bench tools. A person **
** who opens the console for the first time cannot tell the few that     **
** matter from the rest (Ronny, 2026-12-21). This file holds the pieces  **
** both firmwares share so HDLCGW and XMSGGW read the same:              **
**                                                                       **
**   - the VIEW: short (the default after every start) or full           **
**     (ADVANCED ON). Not stored on purpose: a restart always gives the  **
**     friendly view. The view changes only what HELP lists and what a   **
**     bare STAT prints. EVERY command works in both views, so scripts   **
**     and the PC tool never break.                                      **
**   - the status line: "Label     OK     text", one per part of the     **
**     board, with the same four state words everywhere.                 **
**   - a check whether a command name is on a firmware's short list.     **
**                                                                       **
** No Arduino or ESP code here, so the PC tests build it as it is.       **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#ifndef CLI_VIEW_H
#define CLI_VIEW_H

#include <stdbool.h>
#include <stddef.h>

/** @brief The state of one part of the board, as STATUS shows it. */
typedef enum
{
    CLI_STATE_OK = 0,        /**< works */
    CLI_STATE_WAIT = 1,      /**< not there yet (no frame seen, not connected yet) */
    CLI_STATE_PROBLEM = 2,   /**< something is wrong and the user should look */
    CLI_STATE_OFF = 3        /**< switched off by the user: not a fault */
} cli_state;

/** @brief true when the full view is on (ADVANCED ON). */
bool cli_advanced(void);

/**
 * @brief Choose the view. Not stored: a restart goes back to the short view.
 * @param[in] on  true for the full view.
 */
void cli_set_advanced(bool on);

/**
 * @brief The word STATUS prints for a state: "OK", "WAIT", "PROBLEM" or "off".
 * @param[in] state  A cli_state; any other value gives "?".
 * @return A constant string.
 */
const char *cli_state_name(cli_state state);

/**
 * @brief Print one STATUS line: the label, the state word and the text, in
 *        columns, ended with CR LF. Also remembers the first PROBLEM line
 *        (see cli_status_end) so the last line of STATUS can name it.
 * @param[in] print  Where the line goes.
 * @param[in] label  Part of the board ("Line", "WiFi", "Remote", "Board").
 * @param[in] state  State of that part.
 * @param[in] text   What to show, plain words.
 */
void cli_status_line(void (*print)(const char *text), const char *label, cli_state state,
                     const char *text);

/**
 * @brief Print the last line of STATUS: "Healthy." when no line was a
 *        PROBLEM since cli_status_begin, else "Look at: <label> - <text>" for
 *        the first one.
 * @param[in] print  Where the line goes.
 */
void cli_status_end(void (*print)(const char *text));

/** @brief Start a STATUS: forget the problem the last one found. */
void cli_status_begin(void);

/**
 * @brief The word that follows a count in a sentence for a person:
 *        "time" for exactly one, "times" for every other count
 *        ("joined 1 time", "joined 0 times", "joined 2 times").
 *        Only for text a person reads; the lines a program reads keep
 *        their fixed wording.
 * @param[in] count  How many.
 * @return "time" or "times", a constant string.
 */
const char *cli_times(unsigned count);

/**
 * @brief Is name on a list of command names?
 * @param[in] name  The command word, any case.
 * @param[in] list  NULL-terminated array of names, upper case.
 * @return true when found; false for NULL arguments.
 */
bool cli_on_list(const char *name, const char *const *list);

#endif /* CLI_VIEW_H */
