/**************************************************************************
** GW_CONSOLE - the login and the XMSG> command line, libxmsg's console  **
**                                                                       **
** Built after libxmsg examples/host_tad_telnet/host_tad_telnet.c, which **
** runs the same console on a PC.                                        **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#include "gw_console.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <time.h>

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>

#include <libxmsg/console/console.h>
#include <libxmsg/console/console_tad.h>
#include <libxmsg/xrout/xrout_names_walk.h>

#include "file_console.h"
#include "ftp_server.h"
#include "sintran_accounts.h"
#include <libxmsg/xrout/xrout_walk.h>

#include "libhdlc/esp32s2/spi_tx_task.h"

#include "commands.h"
#include "console_out.h"
#include "console_task.h"
#include "names.h"
#include "node_task.h"
#include "settings.h"
#include "telnet_task.h"
#include "term.h"
#include "users.h"
#include "../common/board.h"

#ifndef XMSGGW_VERSION
#define XMSGGW_VERSION "0.3.5"
#endif

/** Console places: telnet users and SINTRAN callers together, one term.cpp
 *  slot each (place i = slot i). */
#define PLACES TERM_TELNET_SLOTS

/** @brief What the console side knows of one place's onward session. */
typedef struct
{
    bool asked;          /* onward_open was called; an end must be reported */
    bool running_told;   /* RUNNING reported */
    bool echo_known;
    bool echo;           /* the last echo wish reported */
} place_state;

/** @brief One telnet connection's line. */
typedef struct
{
    int conn;            /* telnet_task.h index */
    ConsoleSession *s;   /* NULL until opened, and after close / loss */
    bool closed;         /* the core closed it */
} telnet_line;

static ConsoleHost s_host;
static ConsoleSession *s_sessions = NULL;  /* PLACES, PSRAM */
static ConsoleTadLine *s_tad = NULL;       /* GW_CONSOLE_TAD_LINES, PSRAM */
static telnet_line s_tel[TELNET_TASK_USERS];
static place_state s_place[PLACES];
static bool s_ask_node[PLACES];   /* tel_logged_in asked this place for the node number */
static AuthUser *s_users = NULL;           /* USERS_MAX, PSRAM: USERS and DELUSER */
static char s_banner[192];
static bool s_ok = false;

static XroutWalk *s_walk = NULL;           /* LIST, PSRAM */
static XroutNamesWalk *s_nwalk = NULL;     /* NAMES, PSRAM */
static int s_walk_place = -1;              /* who the running LIST is for */
static int s_nwalk_place = -1;             /* who the running NAMES is for */
static XmsgNode *s_node = NULL;            /* set on each pass; the services need it */
/* The node task's time for this pass. The walks must start on the same
 * clock the node ticks them with: a millis() read later than the pass's
 * own time made the timeout sum go below zero and LIST ended at once
 * with "the host did not answer" (2026-11-10, first live run). */
static uint32_t s_now = 0;

/* The USB text console as one more place (console_task.h): logged in as admin,
 * no password - whoever holds the cable owns the board. */
static ConsoleSession *s_usb = NULL;
/* A USB command that left a question open (WIFI SETUP, ../common/board.h): its
 * prompt is held back until the question is answered, so "XMSG# " never sits
 * under "Network: " (Ronny, 2026-11-14). */
static ConsoleSession *s_ask_wait = NULL;
static size_t s_job_off = 0;      /* bytes of the finished command's text already printed */

/* The console's list of commands (libxmsg cli/cli.h) is the core's table, then these three:
 * the file commands (file_console.h), this file's own (GW_TABLE, below) and the gateway's
 * (commands.h). Each needs a place in the list; a place is two pointers. */
static CliNode s_file_node;
static CliNode s_gw_node;
static CliNode s_commands_node;

/* ------------------------------------------------------------- users */

static int users_get(void *ctx, size_t index, AuthUser *out)
{
    (void)ctx;
    int n = users_read(s_users, USERS_MAX);
    if ((int)index >= n)
    {
        return -1;
    }
    *out = s_users[index];
    return 0;
}

static int users_remove(void *ctx, const char *name)
{
    (void)ctx;
    int n = users_read(s_users, USERS_MAX);
    for (int i = 0; i < n; i++)
    {
        if (strcmp(s_users[i].name, name) == 0)
        {
            s_users[i] = s_users[n - 1];
            return users_write(s_users, n - 1);
        }
    }
    return -1;
}

/* ---------------------------------------------------------- services */

/** @brief A system name to its number: ALIAS by hand first, then the host's names. */
static int svc_resolve(void *ctx, const char *system, uint16_t *number)
{
    (void)ctx;
    if (settings_alias(system, number) == 0 || names_lookup(system, number) == 0)
    {
        return 0;
    }
    return -1;
}

/** @brief svc_resolve for the file commands (file_console.h). */
static int file_resolve(const char *name, uint16_t *number)
{
    return svc_resolve(NULL, name, number);
}

static int svc_open(void *ctx, int place, const char *system, uint16_t number,
                    const char *tad_user)
{
    (void)ctx;
    if (place < 0 || place >= PLACES)
    {
        return XMSG_EINVAL;
    }
    if (s_node == NULL)
    {
        return XMSG_ESTATE;   /* no node number stored: no link to open a session on */
    }
    if (term_open_to(place, system, number, tad_user) != 0)
    {
        return XMSG_ESTATE;
    }
    s_place[place].asked = true;
    s_place[place].running_told = false;
    s_place[place].echo_known = false;
    return XMSG_OK;
}

static int svc_write(void *ctx, int place, const uint8_t *bytes, size_t len)
{
    (void)ctx;
    /* One call is at most one TAD data letter (console.h): take bytes only
     * while nothing typed earlier is still waiting, so the asker cuts this
     * call's bytes alone, at the host's break characters (tad_asker.h). */
    return term_type_one(place, bytes, (int)len);
}

static void svc_escape(void *ctx, int place)
{
    (void)ctx;
    term_escape(place);
}

static void svc_hangup(void *ctx, int place)
{
    (void)ctx;
    term_hangup(place);
}

static void walk_entry(void *ctx, const XroutRouteEntry *e)
{
    (void)ctx;
    if (s_walk_place >= 0)
    {
        console_list_entry(console_host_session(&s_host, s_walk_place), e);
    }
}

static void walk_done(void *ctx, int result, unsigned entries)
{
    (void)ctx;
    int p = s_walk_place;
    s_walk_place = -1;
    if (p >= 0)
    {
        console_list_done(console_host_session(&s_host, p), result, entries);
    }
}

/** @brief Whether any walk to the host is running (ours or the name-table refresh). */
static bool any_walk(void)
{
    return (s_walk != NULL && xrout_walk_is_busy(s_walk))
           || (s_nwalk != NULL && xrout_names_walk_is_busy(s_nwalk)) || names_busy();
}

static int svc_list(void *ctx, int place)
{
    (void)ctx;
    if (s_walk == NULL || s_node == NULL || any_walk())
    {
        return XMSG_EAGAIN;
    }
    int32_t peer = lapb_peer_node(&s_node->lapb);
    if (peer < 0)
    {
        return XMSG_ESTATE;
    }
    XroutWalkCallbacks cb = { NULL, walk_entry, walk_done };
    s_walk_place = place;
    /* The host's XMSG system number is taken to be its node number, as on
     * every captured machine (libxmsg xmsg_node.h, "Routing questions"). */
    int rc = xrout_walk_start(s_walk, s_node, (uint16_t)peer, (uint16_t)peer, 10000u, &cb,
                              s_now);
    if (rc != XMSG_OK)
    {
        s_walk_place = -1;
    }
    return rc;
}

static void svc_list_cancel(void *ctx, int place)
{
    (void)ctx;
    if (s_walk_place == place)
    {
        s_walk_place = -1;   /* no console_list_done for a user who left */
        (void)xrout_walk_cancel(s_walk);
    }
}

static void nwalk_row(void *ctx, const XroutNameRow *row)
{
    (void)ctx;
    if (s_nwalk_place >= 0)
    {
        console_names_row(console_host_session(&s_host, s_nwalk_place), row);
    }
}

static void nwalk_done(void *ctx, int result, unsigned rows)
{
    (void)ctx;
    int p = s_nwalk_place;
    s_nwalk_place = -1;
    if (p >= 0)
    {
        console_names_done(console_host_session(&s_host, p), result, rows);
    }
}

/** @brief NAMES [system]: `system` 0 is plain NAMES, the host we are linked to;
 *         otherwise the number the console resolved (as CONNECT does). The asked
 *         system's number goes in BOTH places: the SINTRAN header's destination node and
 *         the XROUT system field. The neighbour then relays the question on, and the
 *         replies come back from that system. This is what SINTRAN's own XMSG-COMMAND
 *         LIST-NAMES does: captured 2026-11-10, D102 asking D101 through D100 (header
 *         dst 0x0065, sub-header system 0x0065). Addressing the header to the neighbour
 *         with the far system only in the sub-header made D100 refuse with XEIMA. */
static int svc_names(void *ctx, int place, uint16_t system)
{
    (void)ctx;
    if (s_nwalk == NULL || s_node == NULL || any_walk())
    {
        return XMSG_EAGAIN;
    }
    int32_t peer = lapb_peer_node(&s_node->lapb);
    if (peer < 0)
    {
        return XMSG_ESTATE;
    }
    uint16_t target = (system != 0u) ? system : (uint16_t)peer;
    XroutNamesWalkCallbacks cb = { NULL, nwalk_row, nwalk_done };
    s_nwalk_place = place;
    int rc = xrout_names_walk_start(s_nwalk, s_node, target, target, 10000u, &cb,
                                    s_now);
    if (rc != XMSG_OK)
    {
        s_nwalk_place = -1;
    }
    return rc;
}

static void svc_names_cancel(void *ctx, int place)
{
    (void)ctx;
    if (s_nwalk_place == place)
    {
        s_nwalk_place = -1;
        (void)xrout_names_walk_cancel(s_nwalk);
    }
}

static void svc_link_info(void *ctx, TermLinkInfo *li)
{
    node_status st;
    (void)ctx;
    node_task_get_status(&st);
    memset(li, 0, sizeof *li);
    li->own_node = st.own_node;
    li->own_system = st.own_node;
    li->peer_node_learned = st.peer_node;
    /* XMSGGW has no configured peer: it takes the node the link learns. */
    li->peer_node_cfg = (st.peer_node > 0) ? (uint16_t)st.peer_node : 0u;
    li->peer_system = NULL;
    li->link_up = st.up;
    li->link_ready = st.ready;
    li->transport = "HDLC line (ESP32-S2)";
    /* The rate the line really runs at; board_rate() is 0 when none is stored. */
    li->line_bps = spi_tx_task_bit_rate();
    li->line_is_tcp = false;
    li->frames_in = st.frames_in;
    li->frames_out = st.frames_out;
    li->datagrams_in = st.datagrams_in;
    li->datagrams_out = st.datagrams_out;
    li->uptime_s = millis() / 1000u;
}

/* board_print_restart() and board_print_memory() hand their text to a function
 * with no context pointer, so INFO collects it here. INFO runs in the node
 * task only (console.h), one at a time, so one static place is enough. */
static char *s_info_buf = NULL;
static size_t s_info_cap = 0;
static size_t s_info_used = 0;

/** @brief Append one line to the text INFO is building; what does not fit is dropped. */
static void info_collect(const char *text)
{
    size_t n;
    if (s_info_buf == NULL || s_info_used + 1u >= s_info_cap)
    {
        return;
    }
    n = strlen(text);
    if (n > s_info_cap - s_info_used - 1u)
    {
        return;   /* a whole line or none: never half of one */
    }
    memcpy(&s_info_buf[s_info_used], text, n + 1u);
    s_info_used += n;
}

static int svc_info_more(void *ctx, char *buf, size_t cap)
{
    (void)ctx;
    /* INFO runs in the node task, the FTP server in the telnet task: ftp_server_get_stats
     * copies a record the server keeps under a lock. */
    ftp_server_stats f;
    ftp_server_get_stats(&f);
    char on[96];
    if (!f.user_on)
    {
        (void)snprintf(on, sizeof on, "nobody on");
    }
    else
    {
        (void)snprintf(on, sizeof on, "%s from %s, on for %lu s",
                       (f.user[0] != '\0') ? f.user : "(not logged in yet)", f.remote,
                       (unsigned long)(f.on_ms / 1000u));
    }
    int n = snprintf(buf, cap,
                     "XMSGGW %s, built %s %s\r\n"
                     "FTP: %s\r\n"
                     "FTP since start: %lu connections (%lu turned away), %lu logins (%lu wrong), "
                     "%lu listings, %lu files\r\n",
                     XMSGGW_VERSION, __DATE__, __TIME__, on, (unsigned long)f.sessions,
                     (unsigned long)f.refused, (unsigned long)f.logins, (unsigned long)f.bad_logins,
                     (unsigned long)f.listings, (unsigned long)f.files);
    if (n < 0)
    {
        return 0;
    }
    if ((size_t)n >= cap)
    {
        return (int)cap - 1;
    }
    /* Why the board last started, how long it has run, and the RAM on the chip:
     * what is needed to watch a board that is reached over WiFi only (Ronny,
     * 2026-12-17). The USB INFO prints the same through the same two functions. */
    s_info_buf = buf;
    s_info_cap = cap;
    s_info_used = (size_t)n;
    board_print_restart(info_collect);
    board_print_memory(info_collect);
    s_info_buf = NULL;
    return (int)s_info_used;
}

/**
 * WHO's extra line: the FTP user, when one is connected. term_report_who() can only say "at
 * the prompt" or "connected to <system>" in its last column, which is wrong for FTP, so the
 * line is built here in the same columns (libxmsg term_report.c: "%c %4d %-16s %-27s %-12s"),
 * with "FTP" where the terminal number goes and libxmsg's own time format.
 */
static int svc_who_more(void *ctx, char *buf, size_t cap)
{
    (void)ctx;
    ftp_server_stats f;
    ftp_server_get_stats(&f);
    if (!f.user_on)
    {
        return 0;
    }
    char dur[16];
    if (term_report_duration(f.on_ms / 1000u, dur, sizeof dur) < 0)
    {
        return 0;
    }
    int n = snprintf(buf, cap, "  %4s %-16s %-27s %-12s FTP\r\n", "FTP",
                     (f.user[0] != '\0') ? f.user : "(login)", f.remote, dur);
    return (n < 0) ? 0 : ((size_t)n >= cap ? (int)cap - 1 : n);
}

/* --------------------------------------------- XMSGGW's own commands */

/* RESTART asked; the clients are told and closed at s_bye_at, the board restarts at
 * s_restart_at, later, so the closing handshake has gone out. volatile: set by the
 * USB task (RESET) as well as by the node task. */
static volatile bool s_restart = false;
static volatile bool s_bye_done = false;
static volatile bool s_download = false;   /* restart into the ROM download mode, not the program */
static volatile uint32_t s_bye_at = 0;
static volatile uint32_t s_restart_at = 0;

/** Time for the reply text to reach the user, then for the close to reach the client. */
#define RESTART_BYE_MS 500u
#define RESTART_AFTER_BYE_MS 800u

void gw_console_restart(void)
{
    uint32_t now = millis();
    if (!s_ok)
    {
        ESP.restart();   /* no console to say goodbye with */
    }
    if (s_restart)
    {
        return;   /* already on its way */
    }
    s_bye_done = false;
    s_bye_at = now + RESTART_BYE_MS;
    s_restart_at = now + RESTART_BYE_MS + RESTART_AFTER_BYE_MS;
    s_restart = true;
}

void gw_console_restart_download(void)
{
    if (!s_ok)
    {
        board_restart_into_download();   /* no console to say goodbye with */
    }
    s_download = true;
    gw_console_restart();
}

/**
 * @brief Tell every telnet user the board is restarting and close their
 *        connection: the telnet task flushes what is queued and stops the
 *        socket (telnet_task.cpp conn_pass), which sends the FIN.
 */
static void restart_goodbye(void)
{
    static const char bye[] = "\r\nXMSGGW: restarting now. Connection closed.\r\n";
    for (int i = 0; i < TELNET_TASK_USERS; i++)
    {
        if (telnet_conn_get_state(i) == TELNET_CONN_OPEN)
        {
            (void)telnet_conn_write(i, (const uint8_t *)bye, (int)sizeof bye - 1);
            telnet_conn_close(i);
        }
    }
}

/**
 * @brief Whether the command word of a line is `word` (case ignored).
 * @param[out] args  Set to the text after the word, spaces skipped.
 */
static bool word_is(const char *text, const char *word, const char **args)
{
    size_t n = strlen(word);
    while (*text == ' ')
    {
        text++;
    }
    if (strncasecmp(text, word, n) != 0 || (text[n] != '\0' && text[n] != ' '))
    {
        return false;
    }
    text += n;
    while (*text == ' ')
    {
        text++;
    }
    *args = text;
    return true;
}

/** @brief NODE [n] (admin): show or store our node number, used after RESTART. */
static void cmd_node(const char *args, char *out, size_t cap)
{
    node_status st;
    if (*args == '\0')
    {
        node_task_get_status(&st);
        (void)snprintf(out, cap, "stored node number %u, running as %u\r\n",
                       (unsigned)settings_node(), (unsigned)st.own_node);
        return;
    }
    char *end = NULL;
    unsigned long value = strtoul(args, &end, 10);
    while (*end == ' ')
    {
        end++;
    }
    if (end == args || *end != '\0' || value == 0 || value > 65535u)
    {
        (void)snprintf(out, cap, "NODE takes a number from 1 to 65535\r\n");
        return;
    }
    if (settings_set_node((uint16_t)value) != 0)
    {
        (void)snprintf(out, cap, "could not store the node number\r\n");
        return;
    }
    (void)snprintf(out, cap, "node number %lu stored; RESTART to use it\r\n", value);
}

/**
 * @brief SINTRAN: the SINTRAN account a gateway user's FTP session works as
 *        (sintran_accounts.h). Admin only.
 *          SINTRAN                               list (passwords are never shown)
 *          SINTRAN <gateway-user> <sintran-user> [<password>]   set
 *          SINTRAN <gateway-user> -              remove
 */
static void cmd_sintran(const char *args, char *out, size_t cap)
{
    char gw[AUTH_NAME_MAX + 1u];
    char user[SINTRAN_ACCOUNT_FIELD_MAX + 2u];
    char pw[SINTRAN_ACCOUNT_FIELD_MAX + 2u];
    gw[0] = '\0';
    user[0] = '\0';
    pw[0] = '\0';
    /* Field widths: one more than allowed, so a too-long word is caught below. */
    int n = sscanf(args, "%32s %33s %33s", gw, user, pw);
    if (n <= 0)
    {
        int at = snprintf(out, cap, "  gateway user     SINTRAN user\r\n");
        if (at > 0 && (size_t)at < cap && sintran_accounts_list(&out[at], cap - (size_t)at) == 0)
        {
            (void)snprintf(out, cap,
                           "no SINTRAN accounts set; SINTRAN <gateway-user> <sintran-user> <password>\r\n");
        }
        return;
    }
    if (n == 2 && strcmp(user, "-") == 0)
    {
        if (sintran_account_remove(gw) == 0)
        {
            (void)snprintf(out, cap, "SINTRAN account of %s removed\r\n", gw);
        }
        else
        {
            (void)snprintf(out, cap, "%s has no SINTRAN account\r\n", gw);
        }
        return;
    }
    if (n < 2)
    {
        (void)snprintf(out, cap,
                       "SINTRAN <gateway-user> <sintran-user> <password> (the password may be left out),"
                       " or SINTRAN <gateway-user> -\r\n");
        return;
    }
    if (!sintran_account_field_ok(user) || (pw[0] != '\0' && !sintran_account_field_ok(pw)))
    {
        (void)snprintf(out, cap, "a SINTRAN user or password is 1 to %u characters, without spaces or ( ) . :\r\n",
                       (unsigned)SINTRAN_ACCOUNT_FIELD_MAX);
        memset(pw, 0, sizeof pw);
        return;
    }
    if (sintran_account_set(gw, user, pw) != 0)
    {
        (void)snprintf(out, cap, "could not store it (bad gateway user name, or the list is full)\r\n");
        memset(pw, 0, sizeof pw);
        return;
    }
    (void)snprintf(out, cap, "%s works as SINTRAN user %s (%s)\r\n", gw, user,
                   (pw[0] != '\0') ? "password set" : "no password");
    memset(pw, 0, sizeof pw);
}

/* ------------------------------------------------ this file's own commands */

/**
 * @brief A command of this file was typed: the node-number question asked after an admin
 *        login (tel_logged_in) is dropped, so a number typed later is not taken as its answer.
 * @param[in] call  The console session is call->ctx.
 */
static void question_dropped(const CliCall *call)
{
    const ConsoleSession *who = (const ConsoleSession *)call->ctx;

    if (who != NULL && who->place >= 0 && who->place < PLACES)
    {
        s_ask_node[who->place] = false;
    }
}

/**
 * @brief NODE [<n>]: show or store our node number. Runs in the console's own task.
 * @param[in] call  The console session is call->ctx; the answer goes through the call.
 * @param[in] args  The number, or NULL.
 */
static void row_node(const CliCall *call, const char *args)
{
    const ConsoleSession *who = (const ConsoleSession *)call->ctx;
    char out[200];

    out[0] = '\0';
    question_dropped(call);
    console_out_log(CONTROL_FRAME_LOG_INFO, "Console place %d: NODE %s", who->place,
                    (args != NULL) ? args : "");
    cmd_node((args != NULL) ? args : "", out, sizeof out);
    cli_printf(call, "%s", out);
}

/**
 * @brief RESTART: restart the gateway.
 * @param[in] call  The console session is call->ctx.
 * @param[in] args  Unused.
 */
static void row_restart(const CliCall *call, const char *args)
{
    const ConsoleSession *who = (const ConsoleSession *)call->ctx;

    (void)args;
    question_dropped(call);
    console_out_log(CONTROL_FRAME_LOG_INFO, "Console place %d: RESTART", who->place);
    cli_printf(call, "restarting; every session ends\r\n");
    gw_console_restart();
}

/**
 * @brief FIRMWARE: what each firmware slot holds and which one runs. Every user may look.
 * @param[in] call  Where the answer goes.
 * @param[in] args  Unused (SWITCH is a row of its own).
 */
static void row_firmware(const CliCall *call, const char *args)
{
    char out[256];

    (void)args;
    out[0] = '\0';
    question_dropped(call);
    board_firmware_report(out, sizeof out);
    cli_printf(call, "%s", out);
}

/**
 * @brief FIRMWARE SWITCH: restart into HDLCGW (the administrator, typed in full).
 * @param[in] call  The console session is call->ctx.
 * @param[in] args  Unused.
 */
static void row_firmware_switch(const CliCall *call, const char *args)
{
    const ConsoleSession *who = (const ConsoleSession *)call->ctx;
    char out[256];

    (void)args;
    out[0] = '\0';
    question_dropped(call);
    console_out_log(CONTROL_FRAME_LOG_INFO, "Console place %d: FIRMWARE SWITCH", who->place);
    if (board_firmware_switch(out, sizeof out) == 0)
    {
        cli_printf(call, "%s", out);
        gw_console_restart();
        return;
    }
    cli_printf(call, "%s", out);
}

/**
 * @brief SINTRAN: the SINTRAN account of each gateway user. Not logged: the line can carry a
 *        SINTRAN password.
 * @param[in] call  Where the answer goes.
 * @param[in] args  Nothing (list), or "<gateway-user> <sintran-user> [<password>]", or
 *                  "<gateway-user> -".
 */
static void row_sintran(const CliCall *call, const char *args)
{
    char out[512];

    out[0] = '\0';
    question_dropped(call);
    cmd_sintran((args != NULL) ? args : "", out, sizeof out);
    cli_printf(call, "%s", out);
}

static const char *const GW_GROUPS[] = { "Node and link", "Board", "Users", NULL };

static const CliCommand FIRMWARE_SUBS[] = {
    { "SWITCH", 0, CLI_ADMIN | CLI_EXACT, "", "Restart into HDLCGW; a restart within 10 s comes back", NULL,
      row_firmware_switch, NULL, NULL },
    CLI_END
};

/** This file's own commands: rows of the console's list, run in the console's own task. */
static const CliCommand GW_COMMANDS[] = {
    { "NODE", 0, CLI_ADMIN | CLI_SHORT, "[<n>]", "Show or store our node number (RESTART uses it)",
      "A number from 1 to 65535, the one the SINTRAN side knows this gateway by.\nExample: NODE 210",
      row_node, NULL, NULL },
    { "RESTART", 1, CLI_ADMIN | CLI_EXACT, "", "Restart the gateway; every session ends", NULL,
      row_restart, NULL, NULL },
    { "FIRMWARE", 1, 0, "", "What each firmware slot holds and which one runs", NULL,
      row_firmware, FIRMWARE_SUBS, NULL },
    { "SINTRAN", 2, CLI_ADMIN, "[<gateway-user> <sintran-user> [<password>]]",
      "The SINTRAN account of each gateway user",
      "SINTRAN alone lists them (passwords are never shown).\n"
      "SINTRAN <gateway-user> -   removes one.",
      row_sintran, NULL, NULL },
    CLI_END
};

static const CliTable GW_TABLE = { GW_COMMANDS, GW_GROUPS, false };

/**
 * @brief The application's own way to run a line (console.h services.command): the answer to
 *        the node-number question, a file command (its answer comes later, over XMSG), or a
 *        command of the gateway's table, which the console task runs.
 */
static int svc_command(void *ctx, int place, const char *line, AuthLevel level, char *out,
                       size_t cap)
{
    (void)ctx;
    /* The answer to tel_logged_in's question: a number right after an admin login. */
    if (place >= 0 && place < PLACES && s_ask_node[place])
    {
        uint16_t node = 0;
        int rc = board_parse_node(line, &node);
        s_ask_node[place] = false;
        if (rc == -1)
        {
            (void)snprintf(out, cap, "A node number is 1 to 65535; NODE <n> sets it later.\r\n");
            return 1;
        }
        if (rc == 0 && level == AUTH_LEVEL_ADMIN)
        {
            console_out_log(CONTROL_FRAME_LOG_INFO, "Console place %d: node number %u",
                            place, (unsigned)node);
            if (settings_set_node(node) != 0)
            {
                (void)snprintf(out, cap, "Could not store the node number.\r\n");
            }
            else
            {
                (void)snprintf(out, cap,
                               "Node number %u stored. RESTART starts the link with it.\r\n",
                               (unsigned)node);
            }
            return 1;
        }
        /* Not a number: an ordinary command, and the question is dropped. */
    }
    /* LIST-FILES / FILE-STAT / COPY-TERM: every logged-in user. Not logged: the line can
     * carry a SINTRAN password. */
    ConsoleSession *cs = console_host_session(&s_host, place);
    int file_rc = file_console_command(place, (cs != NULL) ? cs->user : "", line, out, cap);
    if (file_rc != 0)
    {
        return file_rc;
    }
    /* A command of the gateway's own table (commands.h). The console found its row and
     * checked the rights the row asks for; it runs in the console task, with the rights of
     * the user who typed it, so the answer comes later. */
    {
        ConsoleSession *who = console_host_session(&s_host, place);
        uint8_t rights = (uint8_t)(((level == AUTH_LEVEL_ADMIN) ? CLI_CALL_ADMIN : 0u)
                                   | ((s_usb != NULL && place == s_usb->place) ? CLI_CALL_LOCAL : 0u)
                                   | (console_session_full_view(who) ? CLI_CALL_FULL : 0u));
        if (!commands_has(line, rights))
        {
            return 0;
        }
        if (!console_task_job_post(place, line, rights))
        {
            (void)snprintf(out, cap, "Another console's command is still running; try again.\r\n");
            return 1;
        }
        s_job_off = 0;
        return 2;
    }
}

/** @brief The user stopped an application command (escape) or left. */
static void svc_command_cancel(void *ctx, int place)
{
    (void)ctx;
    file_console_cancel(place);
    console_task_job_cancel(place);
}

/* ---------------------------------------------------------- USB line */

static int usb_write(void *ctx, const uint8_t *bytes, size_t len)
{
    (void)ctx;
    console_out_text((const char *)bytes, (int)len);
    return (int)len;
}

/** @brief EXIT on the USB place: the port goes back to control frames. */
static void usb_close(void *ctx, ConsoleClose why)
{
    (void)ctx;
    (void)why;
    s_usb = NULL;   /* the session is the core's again (console.h) */
    console_task_usb_closed();
}

static void usb_describe(void *ctx, char *buf, size_t cap)
{
    (void)ctx;
    (void)snprintf(buf, cap, "cable");   /* WHO shows the kind "USB" before it */
}

/** @brief Open, feed and lose the USB place (console_task.h). */
static void usb_pass(uint32_t now)
{
    uint8_t buf[64];
    int n;

    if (s_ask_wait != NULL && (s_ask_wait != s_usb || !board_ask_active()))
    {
        if (s_ask_wait == s_usb)
        {
            console_command_done(s_ask_wait);   /* the question is answered: prompt back */
        }
        s_ask_wait = NULL;
    }
    if (console_task_usb_take_lost() && s_usb != NULL)
    {
        ConsoleSession *s = s_usb;
        s_usb = NULL;
        s_ask_wait = NULL;
        console_line_lost(s);   /* hangs up any onward session */
    }
    if (console_task_usb_take_open() && s_usb == NULL)
    {
        ConsoleLine line;
        memset(&line, 0, sizeof line);
        line.ctx = NULL;
        line.caps = CONSOLE_LINE_TRUSTED_ADMIN;
        line.kind = "USB";
        line.write = usb_write;
        line.close = usb_close;
        line.describe = usb_describe;
        line.prompt = "XMSG# ";   /* Ronny, 2026-11-12: USB "XMSG#", telnet "XMSG>" */
        s_usb = console_host_open(&s_host, &line, now);
        if (s_usb == NULL)
        {
            console_out_print("Every console place is in use (WHO on telnet shows who).\r\n");
            console_task_usb_closed();
        }
    }
    if (s_usb == NULL)
    {
        while (console_task_usb_read(buf, (int)sizeof buf) > 0)
        {
            /* Keys typed while no place is open have nowhere to go. */
        }
        return;
    }
    while ((n = console_task_usb_read(buf, (int)sizeof buf)) > 0)
    {
        console_input(s_usb, buf, (size_t)n, now);
        if (s_usb == NULL)
        {
            return;   /* EXIT closed it */
        }
    }
}

/** @brief A shared command has finished in the console task: print its text. */
static void job_pass(void)
{
    int place = -1;
    const char *text = console_task_job_result(&place);
    ConsoleSession *s;
    int took;

    if (text == NULL)
    {
        return;
    }
    s = console_host_session(&s_host, place);
    took = (s != NULL) ? console_command_text(s, text + s_job_off) : -1;
    if (took < 0)
    {
        s_job_off = 0;   /* the user left or stopped it */
        console_task_job_release();
        return;
    }
    s_job_off = s_job_off + (size_t)took;
    if (text[s_job_off] == '\0')
    {
        s_job_off = 0;
        console_task_job_release();
        if (board_ask_active() && s == s_usb)
        {
            s_ask_wait = s;   /* usb_pass gives the prompt back when it is answered */
        }
        else
        {
            console_command_done(s);
        }
    }
    /* else the line is full: the rest goes on a later pass */
}

/* ------------------------------------------------------- telnet lines */

static int tel_write(void *ctx, const uint8_t *bytes, size_t len)
{
    telnet_line *t = (telnet_line *)ctx;
    return telnet_conn_write(t->conn, bytes, (int)len);
}

/**
 * @brief A telnet user has logged in. An admin on a gateway with no node
 *        number is asked for one (Ronny, 2026-11-12; ../common/board.h): the
 *        link cannot start without it. The next line, if it is a number, is
 *        the answer (svc_command); anything else is an ordinary command.
 *        The core prints the prompt after this.
 */
static void tel_logged_in(void *ctx, const char *user)
{
    static const char ask[] =
        "This gateway has no node number, so the XMSG link cannot start.\r\n"
        "Type the node number now (1 to 65535), or any command to skip.\r\n";
    telnet_line *t = (telnet_line *)ctx;
    (void)user;
    if (t->s == NULL || t->s->level != AUTH_LEVEL_ADMIN || settings_node() != 0u ||
        t->s->place < 0 || t->s->place >= PLACES)
    {
        return;
    }
    s_ask_node[t->s->place] = true;
    (void)telnet_conn_write(t->conn, (const uint8_t *)ask, (int)sizeof ask - 1);
}

static void tel_close(void *ctx, ConsoleClose why)
{
    telnet_line *t = (telnet_line *)ctx;
    (void)why;
    if (t->s != NULL && t->s->place >= 0 && t->s->place < PLACES)
    {
        s_ask_node[t->s->place] = false;
    }
    t->s = NULL;         /* the session is the core's again (console.h) */
    t->closed = true;
    telnet_conn_close(t->conn);
}

static void tel_describe(void *ctx, char *buf, size_t cap)
{
    telnet_line *t = (telnet_line *)ctx;
    char peer[32];
    telnet_conn_opened(t->conn, peer, sizeof peer);   /* only copies once OPEN */
    (void)snprintf(buf, cap, "%s", peer);
}

/** @brief New and lost telnet connections, and their typed bytes. */
/**
 * @brief Rebuild the welcome text every second, so a new connection is told
 *        the date and time and how long the board has run (Ronny, 2026-12-17).
 *        The console core keeps only the pointer to s_banner (cfg.banner), so
 *        the text is rewritten in place. The date comes from the clock the NTP
 *        client sets once WiFi has joined (telnet_task.cpp); until then the
 *        clock reads 1970, which is told as "not set" - a year before 2024 is
 *        the sign, since no board of this build existed earlier.
 * @param[in] force  Rebuild even when the second has not changed.
 */
static void banner_refresh(bool force)
{
    static uint32_t last_s = 0xFFFFFFFFu;
    uint32_t up = (uint32_t)(esp_timer_get_time() / 1000000LL);
    char when[40];
    char node[24];
    time_t t;

    if (!force && up == last_s)
    {
        return;
    }
    last_s = up;
    t = time(NULL);
    if (t > (time_t)1704067200)   /* 2024-01-01 00:00:00 UTC */
    {
        struct tm tmv;
        localtime_r(&t, &tmv);
        (void)strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &tmv);
    }
    else
    {
        (void)snprintf(when, sizeof when, "not set (no time from NTP yet)");
    }
    if (settings_node() != 0u)
    {
        (void)snprintf(node, sizeof node, "node %u", (unsigned)settings_node());
    }
    else
    {
        (void)snprintf(node, sizeof node, "no node number");
    }
    (void)snprintf(s_banner, sizeof s_banner,
                   "\r\nWelcome to XMSGGW %s, %s\r\nTime: %s\r\nUp: %lu d %02lu:%02lu:%02lu\r\n",
                   XMSGGW_VERSION, node, when, (unsigned long)(up / 86400u),
                   (unsigned long)((up / 3600u) % 24u), (unsigned long)((up / 60u) % 60u),
                   (unsigned long)(up % 60u));
}

static void telnet_pass(uint32_t now)
{
    for (int i = 0; i < TELNET_TASK_USERS; i++)
    {
        telnet_line *t = &s_tel[i];
        telnet_conn_state st = telnet_conn_get_state(i);
        if (st == TELNET_CONN_NEW)
        {
            ConsoleLine line;
            memset(&line, 0, sizeof line);
            t->conn = i;
            t->closed = false;
            telnet_conn_opened(i, NULL, 0);
            line.ctx = t;
            /* 7-bit text: users come in from TDV terminals in Norwegian
             * 7-bit too, where [ ] show as letters (Ronny, 2026-11-10). */
            line.caps = CONSOLE_LINE_7BIT;
            line.kind = "telnet";
            line.write = tel_write;
            line.close = tel_close;
            line.logged_in = tel_logged_in;
            line.describe = tel_describe;
            t->s = console_host_open(&s_host, &line, now);
            if (t->s == NULL && !t->closed)
            {
                static const char full[] = "\r\nXMSGGW: every place is in use. Try again later.\r\n";
                (void)telnet_conn_write(i, (const uint8_t *)full, (int)sizeof full - 1);
                telnet_conn_close(i);
                t->closed = true;
            }
        }
        else if (st == TELNET_CONN_OPEN && t->s != NULL)
        {
            uint8_t buf[128];
            int n = telnet_conn_read(i, buf, (int)sizeof buf);
            if (n > 0)
            {
                console_input(t->s, buf, (size_t)n, now);
            }
        }
        else if (st == TELNET_CONN_GONE)
        {
            if (t->s != NULL)
            {
                console_line_lost(t->s);   /* hangs up any onward session */
                t->s = NULL;
            }
            telnet_conn_release(i);
        }
    }
}

/* ---------------------------------------------------------- TAD lines */

static int tad_incoming(void *ctx, const TadResponderCaller *who)
{
    uint16_t used = 0;
    uint16_t total = 0;
    (void)ctx;
    console_host_counts(&s_host, &used, &total);
    if (used >= total)
    {
        console_out_log(CONTROL_FRAME_LOG_WARN,
                        "SINTRAN caller from system %u refused: every place in use",
                        (unsigned)who->system);
        return 4; /* XRNSP: no free seat (tad_responder.h) */
    }
    console_out_log(CONTROL_FRAME_LOG_INFO, "SINTRAN caller from system %u port 0x%04X",
                    (unsigned)who->system, (unsigned)who->port);
    return 0;
}

static void tad_status(void *ctx, uint16_t *in_use, uint16_t *total)
{
    (void)ctx;
    console_host_counts(&s_host, in_use, total);
}

/** @brief The console side of each SINTRAN caller's line. */
static void tad_pass(uint32_t now)
{
    for (int k = 0; k < GW_CONSOLE_TAD_LINES; k++)
    {
        ConsoleTadLine *t = &s_tad[k];
        if (console_tad_needs_session(t))
        {
            ConsoleLine line;
            ConsoleSession *s;
            console_tad_line(t, &line);
            s = console_host_open(&s_host, &line, now);
            console_tad_attach(t, s);
            if (s == NULL && line.close != NULL && t->session == NULL && !t->close_wanted)
            {
                static const char full[] = "\r\nXMSGGW: every place is in use\r\n";
                (void)line.write(line.ctx, (const uint8_t *)full, sizeof full - 1);
                line.close(line.ctx, CONSOLE_CLOSE_EXIT);
            }
        }
        (void)console_tad_deliver(t, now);
        (void)console_tad_release(t);
        console_tad_pump(t, now);
    }
}

/* ---------------------------------------------------- onward sessions */

/** @brief Pass each place's onward session news to the console. */
static void onward_pass(void)
{
    for (int i = 0; i < PLACES; i++)
    {
        place_state *p = &s_place[i];
        if (!p->asked)
        {
            continue;
        }
        ConsoleSession *s = console_host_session(&s_host, i);
        term_status ts;
        uint8_t buf[256];
        int n;
        while ((n = term_read(i, buf, (int)sizeof buf)) > 0)
        {
            console_onward_text(s, buf, (size_t)n);
        }
        term_get_status(i, &ts);
        if (!p->running_told && ts.open && strcmp(ts.state, "running") == 0)
        {
            p->running_told = true;
            console_onward_state(s, CONSOLE_ONWARD_RUNNING, 0);
        }
        if (p->running_told && ts.open && (!p->echo_known || p->echo != ts.echo))
        {
            p->echo_known = true;
            p->echo = ts.echo;
            console_onward_echo(s, ts.echo);
        }
        if (!ts.open)   /* open covers "asked for, not started yet" too */
        {
            p->asked = false;
            console_onward_state(s, (ts.error != 0) ? CONSOLE_ONWARD_FAILED : CONSOLE_ONWARD_CLOSED,
                                 ts.error);
        }
    }
}

/* -------------------------------------------------------------- public */

int gw_console_init(void)
{
    ConsoleConfig cfg;
    node_status st;

    s_sessions = (ConsoleSession *)heap_caps_calloc(PLACES, sizeof(ConsoleSession),
                                                    MALLOC_CAP_SPIRAM);
    s_tad = (ConsoleTadLine *)heap_caps_calloc(GW_CONSOLE_TAD_LINES, sizeof(ConsoleTadLine),
                                               MALLOC_CAP_SPIRAM);
    s_users = (AuthUser *)heap_caps_calloc(USERS_MAX, sizeof(AuthUser), MALLOC_CAP_SPIRAM);
    s_walk = (XroutWalk *)heap_caps_calloc(1, sizeof(XroutWalk), MALLOC_CAP_SPIRAM);
    s_nwalk = (XroutNamesWalk *)heap_caps_calloc(1, sizeof(XroutNamesWalk), MALLOC_CAP_SPIRAM);
    if (s_sessions == NULL || s_tad == NULL || s_users == NULL || s_walk == NULL
        || s_nwalk == NULL)
    {
        console_out_log(CONTROL_FRAME_LOG_ERROR, "No PSRAM for the console");
        return -1;
    }
    if (file_console_init(file_resolve, settings_node()) != 0)
    {
        console_out_log(CONTROL_FRAME_LOG_ERROR, "No PSRAM for the file commands");
        return -1;
    }
    if (users_init() != 0)
    {
        console_out_log(CONTROL_FRAME_LOG_ERROR, "The user list could not be read or written");
        return -1;
    }

    console_config_default(&cfg);
    cfg.mode = CONSOLE_MODE_PROMPT;
    cfg.prompt = "XMSG> ";   /* Ronny, 2026-11-12; was "XMSGGW> " */
    node_task_get_status(&st);
    banner_refresh(true);
    cfg.banner = s_banner;
    /* "<user>@xmsggw" when it fits 16 characters, else the name alone
     * (Ronny, 2026-11-10; not "@d101": D101 is shown as the system). */
    cfg.tad_user_suffix = "xmsggw";
    cfg.iterations = USERS_ITERATIONS;
    cfg.store = *users_store();
    cfg.rng = *users_random();
    cfg.users.get = users_get;
    cfg.users.remove = users_remove;
    cfg.services.resolve = svc_resolve;
    cfg.services.onward_open = svc_open;
    cfg.services.onward_write = svc_write;
    cfg.services.onward_escape = svc_escape;
    cfg.services.onward_hangup = svc_hangup;
    cfg.services.list_start = svc_list;
    cfg.services.list_cancel = svc_list_cancel;
    cfg.services.names_start = svc_names;
    cfg.services.names_cancel = svc_names_cancel;
    cfg.services.link_info = svc_link_info;
    cfg.services.info_more = svc_info_more;
    cfg.services.who_more = svc_who_more;
    cfg.services.command = svc_command;
    cfg.services.command_cancel = svc_command_cancel;
    cfg.help_title = "XMSGGW";
    cfg.help_footer = "HELP <command>, or <command> ?   explains one command, with an example\n"
                      "ADVANCED ON                      plain HELP then lists every command\n"
                      "First time: SETUP, NODE <n>, RESTART, then STATUS.";
    cfg.local_name = "the USB console";
    if (console_host_init(&s_host, &cfg, s_sessions, PLACES) != 0)
    {
        console_out_log(CONTROL_FRAME_LOG_ERROR, "console_host_init failed");
        return -1;
    }
    /* The order is the order HELP lists them in, and an earlier row hides a later one of the
     * same name (the core's HELP, INFO, EXIT and ADVANCED, this file's NODE and FIRMWARE). */
    console_host_add_commands(&s_host, &s_file_node, &FILE_CONSOLE_TABLE);
    console_host_add_commands(&s_host, &s_gw_node, &GW_TABLE);
    console_host_add_commands(&s_host, &s_commands_node, &COMMANDS_TABLE);

    for (int k = 0; k < GW_CONSOLE_TAD_LINES; k++)
    {
        ConsoleTadConfig tc;
        console_tad_config_default(&tc);
        tc.incoming = tad_incoming;
        tc.status = tad_status;
        /* Each responder its own logical unit, 0x0300 + n as captured
         * hosts do (tad_responder.h: meaning inferred, not decoded). */
        tc.responder.logical_unit = (uint16_t)(0x0300u + (uint16_t)k);
        (void)console_tad_init(&s_tad[k], &tc);
    }
    for (int i = 0; i < TELNET_TASK_USERS; i++)
    {
        s_tel[i].conn = i;
    }
    s_ok = true;
    return 0;
}

void gw_console_letter(XmsgNode *node, const XmsgDatagram *dg, uint32_t now)
{
    if (!s_ok)
    {
        return;
    }
    for (int k = 0; k < GW_CONSOLE_TAD_LINES; k++)
    {
        int rc = console_tad_offer(&s_tad[k], node, dg, now);
        if (rc != XMSG_EAGAIN)
        {
            return; /* handled, not a TAD letter, or an error the line has logged */
        }
    }
    if (tad_responder_is_status_query(dg))
    {
        uint16_t used = 0;
        uint16_t total = 0;
        console_host_counts(&s_host, &used, &total);
        (void)tad_responder_status_reply(node, dg, used, (uint16_t)(total - used), now);
        return;
    }
    console_out_log(CONTROL_FRAME_LOG_WARN, "SINTRAN caller refused: all %d lines busy",
                    GW_CONSOLE_TAD_LINES);
    (void)tad_responder_refuse(node, dg, 4u, now);
}

void gw_console_pass(XmsgNode *node, uint32_t now)
{
    if (!s_ok)
    {
        return;
    }
    s_node = node;
    s_now = now;
    banner_refresh(false);
    telnet_pass(now);
    usb_pass(now);
    tad_pass(now);
    onward_pass();
    file_console_pass(node, &s_host, now);
    job_pass();
    console_host_poll(&s_host, now);
    if (s_restart && !s_bye_done && (int32_t)(now - s_bye_at) >= 0)
    {
        s_bye_done = true;
        restart_goodbye();
    }
    if (s_restart && (int32_t)(now - s_restart_at) >= 0)
    {
        console_out_flush();
        if (s_download)
        {
            board_restart_into_download();
        }
        ESP.restart();
    }
}

bool gw_console_walk_busy(void)
{
    return (s_walk != NULL && xrout_walk_is_busy(s_walk))
           || (s_nwalk != NULL && xrout_names_walk_is_busy(s_nwalk));
}
