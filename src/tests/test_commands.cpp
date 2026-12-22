/* PC test of commands.cpp, the firmware file, unchanged: the text commands of XMSGGW (USB console
 * and the shared list the telnet console offers).
 *
 * Real here: commands.cpp, settings.cpp (NVS stand-in underneath), term.cpp, names.cpp.
 * Stand-ins (this file): the line tasks (SPI rate and clock, node status), the board file
 * (stored rate, time zone, WiFi), the telnet and USB task counters, and the restart calls, each
 * recording what the command asked of it. Every command goes in through commands_process() or
 * commands_shared_check(), as the console does, and the test reads the text the user would see. */
#include <stdio.h>
#include <string.h>

#include <Arduino.h>
#include <libxmsg.h>

#include "commands.h"
#include "console_out.h"
#include "console_task.h"
#include "names.h"
#include "node_task.h"
#include "settings.h"
#include "telnet_task.h"
#include "term.h"
#include "usb_tx_task.h"
#include "users.h"
#include "../common/board.h"
#include "../common/cli_view.h"
#include "libhdlc/esp32s2/spi_rx_task.h"
#include "libhdlc/esp32s2/spi_tx_task.h"
#include "Preferences.h"
#include "freertos/semphr.h"
#include "fw_stubs.h"
#include "test_util.h"

const char *stub_console_text(void);
void stub_console_clear(void);

/* ---------------------------------------------------------------- stand-ins */
/* The line tasks, board file and telnet/USB counters are in stubs/fw_stubs.cpp (shared with the
 * gw_console test). These four belong to files this test does not build. */
bool gw_console_walk_busy(void) { return false; }
void gw_console_restart(void) { g_restarts++; }
void gw_console_restart_download(void) { g_restarts_download++; }
uint32_t users_last_hash_ms(void) { return 1234; }

/* ---------------------------------------------------------------- helpers */

/** Run one line as the USB console does and return what it printed. */
static const char *say(const char *line)
{
    char buf[256];
    snprintf(buf, sizeof buf, "%s", line);
    stub_console_clear();
    commands_process(buf);
    return stub_console_text();
}

static bool has(const char *hay, const char *needle) { return strstr(hay, needle) != NULL; }

/* ---------------------------------------------------------------- tests */

static void unknown_and_empty(void)
{
    CHECK(has(say("NOSUCH"), "Unknown command 'NOSUCH'"));
    CHECK_EQ(strlen(say("")), 0u);
    CHECK_EQ(strlen(say("   ")), 0u);
    CHECK(has(say("baud"), "Current baud rate"));   /* case ignored */
    cli_set_advanced(false);
    CHECK(has(say("Help"), "XMSGGW - the commands you need"));
    CHECK(has(say("HELP"), "  BAUD      Line speed"));
    CHECK(has(say("HELP"), "DOWNLOAD"));
    CHECK(!has(say("HELP"), "PARITY"));                 /* not on the short list */
    CHECK(has(say("HELP ALL"), "PARITY"));
    CHECK(has(say("HELP ALL"), "\r\nNode and link\r\n"));
    CHECK(has(say("HELP BAUD"), "BAUD [<bit/s>|MAX|DEFAULT]\r\n  Line speed"));
    CHECK(has(say("WIFI ?"), "  WIFI JOIN <name> <password>  Store both and join"));
    CHECK(has(say("TERM ?"), "  TERM CONNECT <system>  Open a session"));
    CHECK(has(say("?"), "First time: SETUP, NODE <n>, RESET, then STATUS."));
    CHECK(has(say("STATSU"), "Did you mean STATUS?"));
    CHECK(has(say("RES"), "Type RESET in full"));
    CHECK_EQ(g_restarts, 0);
}

static void baud(void)
{
    g_line_rate = 38400;
    CHECK(has(say("BAUD"), "Current baud rate: 38400"));
    CHECK(has(say("BAUD HELP"), "BAUD MAX"));
    CHECK(has(say("BAUD ?"), "BAUD DEFAULT"));
    CHECK(has(say("BAUD help"), "design rate is 307200"));

    uint32_t calls = g_set_rate_calls;
    CHECK(has(say("BAUD 307200"), "Baud rate set to 307200"));
    CHECK_EQ(g_line_rate, 307200u);
    CHECK_EQ(g_board_rate, 307200u);                 /* stored too */
    CHECK_EQ(g_set_rate_calls, calls + 1);

    CHECK(has(say("BAUD 9600"), "Baud rate set to 9600"));        /* lowest */
    CHECK(has(say("BAUD 983000"), "Baud rate set to 983000"));    /* highest */
    CHECK(has(say("BAUD max"), "Baud rate set to 983000"));
    CHECK(has(say("BAUD DEFAULT"), "Baud rate set to 38400"));
    CHECK_EQ(g_line_rate, 38400u);

    /* Refused values change nothing on the line and nothing in storage. */
    g_line_rate = 307200;
    g_board_rate = 307200;
    calls = g_set_rate_calls;
    const char *bad[] = { "BAUD 9599", "BAUD 983001", "BAUD 0", "BAUD 4294967295",
                          "BAUD 99999999999999999999", "BAUD -5", "BAUD -307200" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
    {
        const char *t = say(bad[i]);
        CHECK(has(t, "Bit rate must be 9600..983000"));
        CHECK(!has(t, "Baud rate set"));
    }
    CHECK_EQ(g_line_rate, 307200u);
    CHECK_EQ(g_board_rate, 307200u);
    CHECK_EQ(g_set_rate_calls, calls);

    const char *notnum[] = { "BAUD 12abc", "BAUD abc", "BAUD 3.5", "BAUD 0x1000", "BAUD 307200 ",
                             "BAUD MAXX" };
    for (size_t i = 0; i < sizeof notnum / sizeof notnum[0]; i++)
    {
        const char *t = say(notnum[i]);
        CHECK(has(t, "Not a number, MAX, DEFAULT or HELP."));
        CHECK(has(t, "BAUD sets the clock"));       /* followed by the help */
    }
    CHECK_EQ(g_line_rate, 307200u);

    /* The rate is set on the line even when storing it fails, and the user is told both. */
    g_board_rate_rc = -1;
    const char *t = say("BAUD 76800");
    CHECK(has(t, "Rate set, but could not be stored."));
    CHECK(has(t, "Baud rate set to 76800"));
    CHECK_EQ(g_line_rate, 76800u);
    g_board_rate_rc = 0;
}

static void tz(void)
{
    g_tz[0] = '\0';
    CHECK(has(say("TZ"), "Time zone: CET-1CEST,M3.5.0,M10.5.0/3"));
    CHECK(has(say("TZ GMT0BST,M3.5.0/1,M10.5.0"), "Time zone: GMT0BST,M3.5.0/1,M10.5.0"));
    CHECK(has(say("TZ"), "Time zone: GMT0BST,M3.5.0/1,M10.5.0"));      /* it stays */
    CHECK(has(say("TZ default"), "Time zone: CET-1CEST,M3.5.0,M10.5.0/3"));
    CHECK_EQ(strlen(g_tz), 0u);                                          /* default = stored empty */

    /* A zone that does not fit is refused and the old one stays. */
    CHECK(has(say("TZ UTC0"), "Time zone: UTC0"));
    char longtz[160];
    memset(longtz, 'X', 63);
    longtz[63] = '\0';                                                   /* 63 chars: fits */
    char line[200];
    snprintf(line, sizeof line, "TZ %s", longtz);
    CHECK(has(say(line), longtz));
    memset(longtz, 'Y', 64);
    longtz[64] = '\0';                                                   /* 64 chars: too long */
    snprintf(line, sizeof line, "TZ %s", longtz);
    const char *t = say(line);
    CHECK(has(t, "could not be stored (at most 63 characters)"));
    CHECK(!has(t, "Time zone:"));
}

static void clock_cmd(void)
{
    g_clock_on = true;
    CHECK(has(say("CLOCK"), "Transmit clock is ON"));
    CHECK(has(say("CLOCK OFF"), "Transmit clock OFF"));
    CHECK(!g_clock_on);
    CHECK(has(say("CLOCK"), "Transmit clock is OFF"));
    CHECK(has(say("CLOCK on"), "Transmit clock ON."));
    CHECK(g_clock_on);
    CHECK(has(say("CLOCK MAYBE"), "Usage: CLOCK ON|OFF"));
    CHECK(g_clock_on);
}

static void cores_cmd(void)
{
    g_cores_stored = CORES_FLOAT;
    g_cores_active = CORES_FLOAT;
    const char *t = say("CORES");
    CHECK(has(t, "Core setting FLOAT, tasks of this run made with FLOAT; this chip has 2 core(s)."));
    CHECK(!has(t, "RESET to use"));
    t = say("CORES line1");
    CHECK_EQ(g_cores_stored, CORES_LINE1);
    CHECK(has(t, "Core setting LINE1, tasks of this run made with FLOAT"));
    CHECK(has(t, "RESET to use the new setting"));               /* stored, not yet in use */
    CHECK(has(say("CORES LINE0"), "Core setting LINE0"));
    CHECK_EQ(g_cores_stored, CORES_LINE0);
    CHECK(has(say("CORES DEFAULT"), "Core setting FLOAT"));
    CHECK_EQ(g_cores_stored, BOARD_CORES_DEFAULT);
    g_cores_stored = CORES_LINE1;
    const char *bad[] = { "CORES 1", "CORES BOTH", "CORES LINE", "CORES LINE2", "CORES LINE1 X" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
    {
        CHECK(has(say(bad[i]), "Usage: CORES [FLOAT|LINE1|LINE0|DEFAULT]"));
        CHECK_EQ(g_cores_stored, CORES_LINE1);                  /* a refusal changes nothing */
    }
    g_cores_active = g_cores_stored;
    CHECK(!has(say("CORES"), "RESET to use"));                  /* equal: no hint */
    g_cores_stored = CORES_FLOAT;
    g_cores_active = CORES_FLOAT;
}

static void log_cmd(void)
{
    g_console_out_log_level = 3;
    CHECK(has(say("LOG"), "Log level 3 (INFO)"));
    CHECK(has(say("LOG 0"), "Log level 0 (OFF)"));
    CHECK(has(say("LOG 5"), "Log level 5 (TRACE)"));
    CHECK_EQ(g_console_out_log_level, 5);
    const char *bad[] = { "LOG 6", "LOG x", "LOG -1", "LOG 3 ", "LOG 99999999999" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
    {
        CHECK(has(say(bad[i]), "Usage: LOG [0..5]"));
        CHECK_EQ(g_console_out_log_level, 5);       /* unchanged */
    }
}

static void node_cmd(void)
{
    g_node.own_node = 0;
    stub_nvs_erase_all();
    CHECK(has(say("NODE"), "Stored node number 0, running as 0 (0 = not set)"));
    CHECK(has(say("NODE 210"), "Node number 210 stored; RESET to use it."));
    CHECK_EQ(settings_node(), 210);
    g_node.own_node = 99;
    CHECK(has(say("NODE"), "Stored node number 210, running as 99"));
    const char *bad[] = { "NODE 0", "NODE 65536", "NODE abc", "NODE 12x", "NODE -1" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
    {
        CHECK(has(say(bad[i]), "NODE takes a number from 1 to 65535."));
        CHECK_EQ(settings_node(), 210);
    }
    CHECK(has(say("NODE 65535"), "Node number 65535 stored"));
    CHECK_EQ(settings_node(), 65535);
}

static void link_reach_cmds(void)
{
    CHECK(has(say("LINK START"), "Link start asked for."));
    CHECK_EQ(g_start, 1);
    CHECK(has(say("link stop"), "Link stop asked for."));
    CHECK_EQ(g_stop, 1);
    CHECK(has(say("LINK"), "Usage: LINK START|STOP"));
    CHECK(has(say("LINK RESTART"), "LINK has no 'RESTART'. Did you mean LINK START? It takes: START, STOP."));
    CHECK_EQ(g_start, 1);
    CHECK_EQ(g_stop, 1);

    g_node.up = false;
    g_node.peer_node = -1;
    CHECK(has(say("REACH"), "The link is not up"));
    CHECK_EQ(g_reach, 0);
    g_node.up = true;
    g_node.peer_node = -1;
    CHECK(has(say("REACH"), "The link is not up"));          /* up, peer not known yet */
    CHECK_EQ(g_reach, 0);
    g_node.peer_node = 100;
    g_node.resyncs_asked = 2;
    g_node.resyncs_done = 1;
    CHECK(has(say("REACH"), "Reachability request to node 100 queued"));
    CHECK(has(stub_console_text(), "sent 2, answered 1"));
    CHECK_EQ(g_reach, 1);
}

static void ttyp_parity(void)
{
    stub_nvs_erase_all();
    CHECK(has(say("TTYP"), "Terminal type 0 for sessions"));
    CHECK(has(say("TTYP 93"), "Terminal type 93"));
    CHECK_EQ(settings_ttyp(), 93);
    CHECK(has(say("TTYP 65535"), "Terminal type 65535"));
    const char *bad[] = { "TTYP 65536", "TTYP x", "TTYP -1", "TTYP 7 " };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
    {
        CHECK(has(say(bad[i]), "Usage: TTYP [0..65535]"));
        CHECK_EQ(settings_ttyp(), 65535);
    }

    CHECK(has(say("PARITY"), "with even parity"));
    CHECK(has(say("PARITY OFF"), "without parity"));
    CHECK(!settings_parity());
    CHECK(has(say("parity on"), "with even parity"));
    CHECK(settings_parity());
    CHECK(has(say("PARITY MAYBE"), "Usage: PARITY [ON|OFF]"));
    CHECK(settings_parity());
}

static void alias_cmd(void)
{
    stub_nvs_erase_all();
    CHECK_EQ(names_init(), 0);
    CHECK(has(say("ALIAS"), "Set by hand: none."));
    CHECK(has(stub_console_text(), "From the host's name table"));
    CHECK(has(say("ALIAS D102 102"), "D102 = system 102 stored."));
    uint16_t sys = 0;
    CHECK_EQ(settings_alias("D102", &sys), 0);
    CHECK_EQ(sys, 102);
    CHECK(has(say("ALIAS"), "Set by hand:"));
    CHECK(has(stub_console_text(), "D102"));
    CHECK(has(say("ALIAS D102 103"), "D102 = system 103 stored."));    /* replaces */
    CHECK_EQ(settings_alias("D102", &sys), 0);
    CHECK_EQ(sys, 103);
    CHECK(has(say("ALIAS DEL D102"), "Deleted."));
    CHECK(has(say("ALIAS DEL D102"), "No such alias."));
    CHECK(has(say("ALIAS READ"), "read again"));

    const char *usage[] = { "ALIAS D102", "ALIAS D102 0", "ALIAS D102 65536", "ALIAS D102 abc",
                            "ALIAS  102", "ALIAS ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFG 5" };
    for (size_t i = 0; i < sizeof usage / sizeof usage[0]; i++)
    {
        CHECK(has(say(usage[i]), "Usage: ALIAS <name> <system number>"));
    }
    CHECK(has(say("ALIAS 102 5"), "Not stored"));       /* a name of only digits */
    CHECK_EQ(settings_alias("102", &sys), -1);
}

static void wifi_cmd(void)
{
    g_ssid[0] = '\0';
    g_pass[0] = '\0';
    memset(&g_tel, 0, sizeof g_tel);
    CHECK(has(say("WIFI"), "WiFi: no network stored"));
    CHECK(has(say("WIFI SSID HackerCorp_2G"), "Network name stored"));
    CHECK(has(say("WIFI PASS secret123"), "Password stored (not shown)"));
    CHECK(!has(stub_console_text(), "secret123"));
    CHECK(has(say("WIFI STATUS"), "WiFi network HackerCorp_2G (shared with HDLCGW), not joined"));
    CHECK(!has(stub_console_text(), "secret123"));
    g_tel.wifi_up = true;
    g_tel.ip = (172u << 24) | (1u << 16) | (168u << 8) | 192u;   /* 192.168.1.172, low byte first */
    g_tel.rssi = -63;
    CHECK(has(say("WIFI"), "joined, ip 192.168.1.172, rssi -63 dBm"));
    CHECK(has(say("WIFI SSID "), "Not stored: 1 to 32 characters."));
    CHECK(has(say("WIFI SSID"), "Not stored: 1 to 32 characters."));
    char longn[64];
    memset(longn, 'N', 33);
    longn[33] = '\0';
    char line[100];
    snprintf(line, sizeof line, "WIFI SSID %s", longn);
    CHECK(has(say(line), "Not stored: 1 to 32 characters."));
    CHECK(has(say("WIFI PASS"), "Password stored"));                 /* open network: empty */
    CHECK_EQ(strlen(g_pass), 0u);
    CHECK(has(say("WIFI PASSWORD x"), "WIFI has no 'PASSWORD'"));    /* not PASS + space */
    CHECK(has(say("WIFI SCAN"), "SCAN-LIST"));
    CHECK(has(say("WIFI SHOW"), "SHOW-WIFI"));
    CHECK(has(say("WIFI CONNECT"), "Joining the network again"));
    CHECK_EQ(g_reconnect, 1);
    g_wifi_setup_ok = false;
    CHECK(has(say("WIFI SETUP"), "WIFI SETUP asks questions"));
    g_wifi_setup_ok = true;
    CHECK(strlen(say("WIFI SETUP")) == 0);
    CHECK(has(say("WIFI NONSENSE"), "WIFI has no 'NONSENSE'. It takes: JOIN, SETUP, SCAN, STATUS"));
}

static void term_cmd(void)
{
    CHECK_EQ(term_init(), 0);
    CHECK(has(say("TERM"), "Session none"));                         /* no argument = status */
    CHECK(has(say("TERM CONNECT"), "Usage: TERM CONNECT"));
    CHECK(has(say("TERM CONNECT   "), "Usage: TERM CONNECT"));
    CHECK(has(say("TERM CONNECT 0"), "is not a system number, and not an alias"));
    CHECK(has(say("TERM CONNECT NOSUCH"), "NOSUCH is not a system number"));
    CHECK(has(say("TERM TYPE hello"), "No session open."));
    CHECK(has(say("TERM CONNECT 100"), "Connect to 100 asked for"));
    CHECK(has(say("TERM CONNECT 101"), "Not started: a session is open"));
    CHECK(has(say("TERM STATUS"), "Session"));
    CHECK(has(say("TERM SHOW"), "[0 bytes of host text]"));
    CHECK(has(say("TERM HANGUP"), "Hangup asked for."));
    CHECK(has(say("TERM FLY"), "TERM has no 'FLY'. It takes: CONNECT, TYPE, SHOW, STATUS, HANGUP."));
}

static void info_stat_task(void)
{
    memset(&g_node, 0, sizeof g_node);
    CHECK(has(say("STAT"), "Node: not set (NODE <n>, then RESET)"));
    g_node.own_node = 102;
    g_node.up = true;
    g_node.ready = true;
    g_node.peer_node = 100;
    g_node.lapb_state = 3;
    g_node.frames_in = 12;
    g_line_rate = 307200;
    const char *t = say("STAT");
    CHECK(has(t, "Node 102, LAPB state 3, up, ready, peer 100"));
    CHECK(has(t, "Line 307200 bit/s, clock "));
    CHECK(has(t, "received 12 good frames"));
    CHECK(has(t, "receive: bytes 77"));
    CHECK(has(t, "Password hash (2000 rounds): last run 1234 ms"));
    CHECK(has(t, "USB: in 11 bytes, core dropped 22, host frames not control 33, too long 44; out dropped 5"));
    g_node.passes = 1000;
    g_node.up_us = 2000000;
    g_node.busy_us = 680000;                          /* 34.0% of the time */
    g_node.sect_avg_us[NODE_SECT_TICK] = 120;
    g_node.sect_max_us[NODE_SECT_TICK] = 4500;
    g_node.sect_avg_us[NODE_SECT_STATUS] = 90;
    t = say("STAT");
    CHECK(has(t, "Node task: 1000 passes, busy 34.0% of its time"));
    CHECK(has(t, "tick     120 / 4500"));
    CHECK(has(t, "status   90 / 0"));
    CHECK(has(t, "decode   0 / 0"));
    g_node.up_us = 0;                                 /* just started: no division by zero */
    CHECK(has(say("STAT"), "busy 0.0%"));
    g_node.up = false;
    g_node.ready = false;
    g_node.peer_node = -1;
    CHECK(has(say("STAT"), "Node 102, LAPB state 3, down, peer -1"));

    g_node.node_bytes = 4321;
    t = say("INFO");
    CHECK(has(t, "XMSGGW "));
    CHECK(has(t, "restart-info"));
    CHECK(has(t, "hardware-info"));
    CHECK(has(t, "XMSG node: 4321 bytes of static RAM"));

    t = say("TASK");
    CHECK(has(t, "Task Name"));
    CHECK(has(t, "Node"));
    CHECK(has(t, "IDLE"));
    CHECK(has(t, "Total run us 14000"));
}

static void restart_cmds(void)
{
    CHECK(has(say("RESET"), "Resetting..."));
    CHECK_EQ(g_restarts, 1);
    CHECK(has(say("DOWNLOAD"), "Restarting into the download mode"));
    CHECK_EQ(g_restarts_download, 1);
    CHECK_EQ(g_restarts, 1);                         /* download is not a plain restart */
    CHECK(has(say("FIRMWARE"), "slots-report"));
    CHECK_EQ(g_restarts, 1);
    CHECK(has(say("FIRMWARE SWITCH"), "switching"));
    CHECK_EQ(g_restarts, 2);
    CHECK(has(say("FIRMWARE NOW"), "Usage: FIRMWARE [SWITCH]"));
    CHECK_EQ(g_restarts, 2);
    g_console_mode = CONSOLE_DEBUG;
    CHECK(has(say("EXIT"), "Leaving the text console"));
    CHECK_EQ(g_console_mode, CONSOLE_FORWARDING);
}

/** commands_shared_check: who may run what, and from where. */
static void shared_rules(void)
{
    char why[128];
    /* [line, admin, usb, expected] */
    struct Row { const char *line; bool admin; bool usb; int want; const char *text; };
    static const Row rows[] = {
        { "BAUD 307200", true,  false, 1,  NULL },
        { "BAUD 307200", false, false, -1, "not allowed" },
        { "baud 307200", false, true,  -1, "not allowed" },
        { "  BAUD",      false, true,  -1, "not allowed" },      /* leading spaces */
        { "STAT",        false, false, 1,  NULL },
        { "stat",        false, false, 1,  NULL },
        { "TASK",        false, false, 1,  NULL },
        { "INSPECT",     false, true,  1,  NULL },
        { "TERM CONNECT 100", true, false, -1, "USB console" },   /* admin on telnet: refused */
        { "TERM CONNECT 100", true, true,  1,  NULL },
        { "TERM CONNECT 100", false, true, -1, "not allowed" },
        { "WIFI",        false, false, 1,  NULL },
        { "WIFI STATUS", false, false, 1,  NULL },
        { "WIFI SCAN",   false, false, 1,  NULL },
        { "WIFI SSID x", false, false, -1, "WIFI, WIFI STATUS and WIFI SCAN only" },
        { "WIFI CONNECT",false, false, -1, "WIFI, WIFI STATUS and WIFI SCAN only" },
        { "WIFI SSID x", true,  false, 1,  NULL },
        { "WIFI SHOW",   true,  false, -1, "WIFI SHOW is for the USB console only" },
        { "WIFI SHOW",   false, false, -1, "WIFI SHOW is for the USB console only" },
        { "WIFI SHOW",   true,  true,  1,  NULL },
        { "WIFI  SHOW",  true,  false, -1, "WIFI SHOW is for the USB console only" },  /* 2 spaces */
        { "wifi show",   true,  false, -1, "WIFI SHOW is for the USB console only" },
        { "WIFI SHOWX",  true,  false, 1,  NULL },                 /* not SHOW: normal admin rule */
        { "WIFI SETUP",  true,  false, -1, "WIFI SETUP is for the USB console only" },
        { "WIFI SETUP",  true,  true,  1,  NULL },
        { "WIFI  setup", true,  false, -1, "WIFI SETUP is for the USB console only" },
        { "RESET",       true,  false, 1,  NULL },
        { "RESET",       false, false, -1, "not allowed" },
        { "DOWNLOAD",    false, true,  -1, "not allowed" },
        { "DOWNLOAD",    true,  false, 1,  NULL },
        { "TZ",          false, false, -1, "not allowed" },
        /* Not in this list: the console core or gw_console.cpp answers them. */
        { "HELP",        true,  true,  0,  NULL },
        { "INFO",        false, false, 0,  NULL },
        { "EXIT",        true,  true,  0,  NULL },
        { "NODE 5",      true,  true,  0,  NULL },
        { "FIRMWARE",    true,  true,  0,  NULL },
        { "NOSUCH",      true,  true,  0,  NULL },
        { "",            true,  true,  0,  NULL },
        { "   ",         true,  true,  0,  NULL },
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++)
    {
        int got = commands_shared_check(rows[i].line, rows[i].admin, rows[i].usb, why, sizeof why);
        if (got != rows[i].want)
        {
            printf("  row %u: \"%s\" admin=%d usb=%d\n", (unsigned)i, rows[i].line,
                   rows[i].admin, rows[i].usb);
        }
        CHECK_EQ(got, rows[i].want);
        if (rows[i].text != NULL)
        {
            CHECK(has(why, rows[i].text));
            size_t n = strlen(why);
            CHECK(n >= 2 && why[n - 2] == '\r' && why[n - 1] == '\n');   /* CR LF ended */
        }
        else
        {
            CHECK_EQ(strlen(why), 0u);
        }
    }
    CHECK_EQ(commands_shared_check(NULL, true, true, why, sizeof why), 0);
    CHECK_EQ(commands_shared_check("BAUD", true, true, NULL, 10), 0);
    CHECK_EQ(commands_shared_check("BAUD", true, true, why, 0), 0);

    /* A refusal text that does not fit is cut, not overrun. */
    char guard[24];
    memset(guard, 0xA5, sizeof guard);
    (void)commands_shared_check("WIFI SHOW", true, false, guard, 8);
    CHECK(strlen(guard) < 8);
    for (int i = 8; i < 24; i++) CHECK_EQ((unsigned char)guard[i], 0xA5);
}

static void shared_info(void)
{
    ConsoleCommandInfo rows[32];
    static char text[4096];
    int n = commands_shared_info(rows, 32, text, sizeof text);
    CHECK(n > 10);
    bool saw_baud = false, saw_stat = false;
    for (int i = 0; i < n; i++)
    {
        CHECK(strcasecmp(rows[i].name, "HELP") != 0);
        CHECK(strcasecmp(rows[i].name, "INFO") != 0);
        CHECK(strcasecmp(rows[i].name, "EXIT") != 0);
        CHECK(strcasecmp(rows[i].name, "NODE") != 0);
        CHECK(strcasecmp(rows[i].name, "FIRMWARE") != 0);
        CHECK(rows[i].summary != NULL && rows[i].detail != NULL);
        if (strcmp(rows[i].name, "BAUD") == 0)
        {
            saw_baud = true;
            CHECK_EQ(rows[i].level, AUTH_LEVEL_ADMIN);
            CHECK(has(rows[i].summary, "Line speed"));
            CHECK(!has(rows[i].summary, " - "));              /* summary is the part after " - " */
            CHECK(has(rows[i].detail, "BAUD [<bit/s>|MAX|DEFAULT] - Line speed"));
        }
        if (strcmp(rows[i].name, "STAT") == 0)
        {
            saw_stat = true;
            CHECK_EQ(rows[i].level, AUTH_LEVEL_USER);
        }
    }
    CHECK(saw_baud);
    CHECK(saw_stat);
    CHECK_EQ(commands_shared_info(NULL, 32, text, sizeof text), 0);
    CHECK_EQ(commands_shared_info(rows, 32, NULL, sizeof text), 0);
    CHECK_EQ(commands_shared_info(rows, 3, text, sizeof text), 3);   /* room for 3 rows */

    /* Little text room: fewer rows, no overrun. */
    static char guard[200];
    memset(guard, 0xA5, sizeof guard);
    int m = commands_shared_info(rows, 32, guard, 100);
    CHECK(m < n);
    for (int i = 100; i < 200; i++) CHECK_EQ((unsigned char)guard[i], 0xA5);
}

/** Two spaces between the command and its argument: the shared check ignores them (first_word
 *  skips spaces), so commands_process must too, or a line the check approved does something else. */
static void extra_spaces(void)
{
    g_line_rate = 38400;
    CHECK(has(say("BAUD  307200"), "Baud rate set to 307200"));
    CHECK(has(say("WIFI  SHOW"), "SHOW-WIFI"));
    CHECK(has(say("CLOCK   OFF"), "Transmit clock OFF"));
    CHECK(has(say("LOG  2"), "Log level 2"));
    CHECK(has(say("TZ  UTC0"), "Time zone: UTC0"));
    CHECK(has(say("  BAUD 9600"), "Baud rate set to 9600"));          /* leading spaces */
    CHECK(has(say("BAUD   "), "Current baud rate"));                  /* only spaces = no argument */
    /* One space separates the name; everything after it is the name, spaces too (a WiFi name or
     * password may end in a space). */
    CHECK(has(say("WIFI SSID two  spaces "), "Network name stored"));
    CHECK_EQ(strcmp(g_ssid, "two  spaces "), 0);
}

/* STATUS, ADVANCED and WIFI JOIN: the same words and the same shape as HDLCGW (2026-12-22). */
static void status_and_views(void)
{
    stub_nvs_erase_all();
    cli_set_advanced(false);
    memset(&g_node, 0, sizeof g_node);
    memset(&g_tel, 0, sizeof g_tel);
    g_node.peer_node = -1;
    g_ssid[0] = '\0';
    g_clock_on = true;
    g_line_rate = 307200;

    /* Nothing set up: no node number is the problem named on the last line. */
    const char *s = say("STATUS");
    CHECK(has(s, "Line     WAIT     307200 bit/s, no frame from the far end yet"));
    CHECK(has(s, "Link     PROBLEM  no node number stored"));
    CHECK(has(s, "WiFi     off"));
    CHECK(has(s, "Board    OK"));
    CHECK(has(s, "Look at: Link - no node number stored"));

    /* A node number, the far end not answering: waiting, and that is not a fault. */
    g_node.own_node = 210;
    s = say("STATUS");
    CHECK(has(s, "Link     WAIT     node 210, calling the far end"));
    CHECK(has(s, "Healthy."));
    g_node.up = true;
    CHECK(has(say("STATUS"), "node 210, connected, getting ready"));
    g_node.ready = true;
    g_node.peer_node = 100;
    g_node.frames_in = 9;
    g_node.frames_out = 8;
    g_node.datagrams_in = 4;
    g_node.datagrams_out = 3;
    s = say("STATUS");
    CHECK(has(s, "Line     OK       307200 bit/s, 9 frames in, 8 out, 0 bad"));
    CHECK(has(s, "Link     OK       node 210, up with node 100, 4 datagrams in, 3 out"));

    /* A bad frame is a problem; the clock stopped on purpose is off. */
    g_node.bad_crc = 2;
    s = say("STATUS");
    CHECK(has(s, "Line     PROBLEM  2 bad frames in"));
    CHECK(has(s, "Look at: Line - 2 bad frames in"));
    g_node.bad_crc = 0;
    g_clock_on = false;
    CHECK(has(say("STATUS"), "Line     off"));
    g_clock_on = true;

    /* WiFi: a stored network that is not up yet waits; joined is OK with the address. */
    snprintf(g_ssid, sizeof g_ssid, "Net");
    CHECK(has(say("STATUS"), "WiFi     WAIT     joining Net ..."));
    g_tel.wifi_up = true;
    g_tel.ip = (172u << 24) | (1u << 16) | (168u << 8) | 192u;
    g_tel.rssi = -63;
    g_tel.users_on = 2;
    CHECK(has(say("STATUS"), "WiFi     OK       Net, IP 192.168.1.172, -63 dBm, 2 telnet users on"));

    /* The full view adds a second line under a row; the short view does not. */
    CHECK(!has(say("STATUS"), "reachability:"));
    CHECK(has(say("ADVANCED ON"), "View: full"));
    s = say("STATUS");
    CHECK(has(s, "\r\n                  reachability: we asked 0"));
    CHECK(has(s, "bad: FCS 0, odd bits 0"));
    CHECK(has(say("HELP"), "PARITY"));
    CHECK(has(say("ADVANCED OFF"), "View: short"));
    CHECK(has(say("ADVANCED MAYBE"), "ADVANCED ON or ADVANCED OFF"));

    /* WIFI JOIN stores both and joins; it does not wait. */
    int before = g_reconnect;
    s = say("WIFI JOIN Home secret pw ");
    CHECK(has(s, "Joining \"Home\""));
    CHECK(!has(s, "secret"));
    CHECK_EQ(strcmp(g_ssid, "Home"), 0);
    CHECK_EQ(strcmp(g_pass, "secret pw "), 0);
    CHECK_EQ(g_reconnect, before + 1);
    CHECK(has(say("WIFI JOIN"), "WIFI JOIN <name> <password>"));
    /* A name longer than a name may be is refused whole, not cut with its tail as password. */
    CHECK(has(say("WIFI JOIN ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFGH pw"), "the name must be 1 to 32 characters"));
    CHECK_EQ(strcmp(g_ssid, "Home"), 0);
    CHECK_EQ(g_reconnect, before + 1);

    /* The telnet console: STATUS is for every user, ADVANCED for the admin, SETUP (it asks
     * questions) for the USB console only. */
    char why[64];
    CHECK_EQ(commands_shared_check("STATUS", false, false, why, sizeof why), 1);
    CHECK_EQ(commands_shared_check("ADVANCED ON", true, false, why, sizeof why), 1);
    CHECK_EQ(commands_shared_check("ADVANCED ON", false, false, why, sizeof why), -1);
    CHECK_EQ(commands_shared_check("SETUP", true, false, why, sizeof why), -1);
    CHECK(has(why, "SETUP is for the USB console only"));
    CHECK_EQ(commands_shared_check("SETUP", true, true, why, sizeof why), 1);
    /* A shortened word has exactly the rights of the full one, no more: the rules go by the
     * command found. */
    CHECK_EQ(commands_shared_check("STATU", false, false, why, sizeof why), 1);
    CHECK_EQ(commands_shared_check("CLOC OFF", false, false, why, sizeof why), -1);   /* CLOCK: admin */
    CHECK_EQ(commands_shared_check("TER CONNECT 100", true, false, why, sizeof why), -1);
    CHECK(has(why, "TERM is for the USB console"));
    CHECK_EQ(commands_shared_check("FIRMW", true, true, why, sizeof why), 0);        /* not of this list */
    CHECK_EQ(commands_shared_check("ST", true, true, why, sizeof why), 0);           /* fits two: unknown */
    CHECK_EQ(commands_shared_check("WIFI SH", false, false, why, sizeof why), -1);   /* user: look only */
    /* For the admin off USB a shortened SHOW passes the check and is stopped by the engine,
     * which runs SHOW and SETUP only when typed in full. */
    CHECK_EQ(commands_shared_check("WIFI SH", true, false, why, sizeof why), 1);
    CHECK(has(say("WIFI SH"), "Type SHOW in full"));
    CHECK(!has(stub_console_text(), "SHOW-WIFI"));
    CHECK(has(say("WIFI SETU"), "Type SETUP in full"));
}

int main(void)
{
    printf("[commands]\n");
    unknown_and_empty();
    baud();
    tz();
    clock_cmd();
    cores_cmd();
    log_cmd();
    node_cmd();
    link_reach_cmds();
    ttyp_parity();
    alias_cmd();
    wifi_cmd();
    term_cmd();
    info_stat_task();
    restart_cmds();
    shared_rules();
    shared_info();
    extra_spaces();
    status_and_views();
    CHECK_EQ(stub_sem_held_count(), 0);
    CHECK_EQ(stub_nvs_open_handles(), 0);
    TEST_DONE();
}
