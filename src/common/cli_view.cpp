/**************************************************************************
** CLI_VIEW - the short and the full view of the text console            **
**                                                                       **
** See cli_view.h for why this exists. The view is one flag in RAM,      **
** read and written from the console task only, so it needs no lock.     **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#include "cli_view.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

static bool g_advanced = false;           /* the short view after every start */
static bool g_have_problem = false;       /* a PROBLEM line was printed in this STATUS */
static char g_problem[96];                /* "<label> - <text>" of the first one */

bool cli_advanced(void)
{
    return g_advanced;
}

void cli_set_advanced(bool on)
{
    g_advanced = on;
}

const char *cli_state_name(cli_state state)
{
    switch (state)
    {
    case CLI_STATE_OK:
        return "OK";
    case CLI_STATE_WAIT:
        return "WAIT";
    case CLI_STATE_PROBLEM:
        return "PROBLEM";
    case CLI_STATE_OFF:
        return "off";
    default:
        return "?";
    }
}

void cli_status_begin(void)
{
    g_have_problem = false;
    g_problem[0] = '\0';
}

void cli_status_line(void (*print)(const char *text), const char *label, cli_state state,
                     const char *text)
{
    char line[160];

    if (label == NULL)
    {
        label = "";
    }
    if (text == NULL)
    {
        text = "";
    }
    if (state == CLI_STATE_PROBLEM && !g_have_problem)
    {
        g_have_problem = true;
        (void)snprintf(g_problem, sizeof g_problem, "%s - %s", label, text);
    }
    if (print == NULL)
    {
        return;
    }
    (void)snprintf(line, sizeof line, "%-8s %-8s %s\r\n", label, cli_state_name(state), text);
    print(line);
}

void cli_status_end(void (*print)(const char *text))
{
    char line[128];

    if (print == NULL)
    {
        return;
    }
    if (g_have_problem)
    {
        (void)snprintf(line, sizeof line, "Look at: %s\r\n", g_problem);
        print(line);
    }
    else
    {
        print("Healthy.\r\n");
    }
}

const char *cli_times(unsigned count)
{
    return count == 1u ? "time" : "times";
}

bool cli_on_list(const char *name, const char *const *list)
{
    if (name == NULL || list == NULL)
    {
        return false;
    }
    for (int i = 0; list[i] != NULL; i++)
    {
        if (strcasecmp(name, list[i]) == 0)
        {
            return true;
        }
    }
    return false;
}
