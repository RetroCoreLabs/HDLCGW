/* PC test of commands.cpp, the firmware file, unchanged: the text commands of XMSGGW (USB console
 * and the shared list the telnet console offers).
 *
 * Real here: commands.cpp, settings.cpp (NVS stand-in underneath), term.cpp, names.cpp.
 * Stand-ins (this file): the line tasks (SPI rate and clock, node status), the board file
 * (stored rate, time zone, WiFi), the telnet and USB task counters, and the restart calls, each
 * recording what the command asked of it. Every command goes in through commands_process() (a
 * COMMAND control frame) or commands_run() with a user's rights (a line posted from a console
 * place), and the test reads the text the user would see. */
#include <stdio.h>
#include <string>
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
#include "../common/host_lines.h"
#include "test_util.h"

const char *stub_console_text(void);
void stub_console_clear(void);
extern int stub_console_pushes;        /* console_out_reply_push() calls */
extern size_t stub_console_pushed_len; /* text printed when it was last called */
extern bool stub_console_in_reply;   /* true: the command came in a COMMAND control frame */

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

/* Run one line and say whether it was carried out: what a COMMAND control frame's reply
 * carries as its ERROR flag (commands.h). */
static bool carried_out(const char *line)
{
    char buf[256];
    snprintf(buf, sizeof buf, "%s", line);
    stub_console_clear();
    return commands_process(buf);
}

/* ---------------------------------------------------------------- tests */

static void unknown_and_empty(void)
{
    CHECK(has(say("NOSUCH"), "Unknown command 'NOSUCH'"));
    CHECK_EQ(strlen(say("")), 0u);
    CHECK_EQ(strlen(say("   ")), 0u);
    CHECK(has(say("baud"), "Current baud rate"));   /* case ignored */
    cli_set_advanced(false);
    CHECK(has(say("Help"), "XMSGGW - the commands you need"));
    CHECK(has(say("HELP"), "  BAUD      Show or set the speed"));
    CHECK(has(say("HELP"), "DOWNLOAD"));
    CHECK(!has(say("HELP"), "PARITY"));                 /* not on the short list */
    CHECK(has(say("HELP ALL"), "PARITY"));
    CHECK(has(say("HELP ALL"), "\r\nNode and link\r\n"));
    CHECK(has(say("HELP BAUD"), "BAUD [<bit/s>|MAX|DEFAULT]\r\n  Show or set the speed"));
    CHECK(has(say("WIFI ?"), "  WIFI JOIN <name> <password>  Try a network; stored and switched on once it has joined"));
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
    CHECK(has(say("BAUD max"), "Baud rate set to MAX (983000)"));
    CHECK(has(say("BAUD DEFAULT"), "Baud rate set to DEFAULT (38400)"));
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
    CHECK(has(say("CLOCK on"), "Transmit clock ON: idle ones are clocked out between frames."));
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
    g_tel.wifi_on = true;                    /* the switch: on where it was never set */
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

    /* The switch, the same two words as HDLCGW: OFF is stored through the shared station
     * and every display says so instead of "not joined"; ON brings it back. */
    g_wifi_switch_sets = 0;
    CHECK(has(say("WIFI OFF"), "WiFi OFF: radio down. Telnet and FTP are gone until WIFI ON"));
    CHECK_EQ(g_wifi_switch_sets, 1);
    CHECK(!g_tel.wifi_on);
    g_tel.wifi_up = false;
    CHECK(has(say("WIFI"), "WiFi is OFF (WIFI ON turns it on)"));
    CHECK(!has(stub_console_text(), "not joined"));
    CHECK(has(say("STATUS"), "WiFi     off      switched off (WIFI ON turns it on)"));
    CHECK(has(say("STAT WIFI"), "  Network                      switched off (WIFI ON)\r\n"));
    CHECK(has(say("WIFI ON"), "WiFi ON: joining, and again after every reset."));
    CHECK_EQ(g_wifi_switch_sets, 2);
    CHECK(g_tel.wifi_on);
    CHECK(has(say("WIFI ?"), "ON "));
    g_tel.wifi_up = true;
    CHECK(has(say("WIFI SSID "), "Not stored: the name must be 1 to 32 characters."));
    CHECK(has(say("WIFI SSID"), "Not stored: the name must be 1 to 32 characters."));
    char longn[64];
    memset(longn, 'N', 33);
    longn[33] = '\0';
    char line[100];
    snprintf(line, sizeof line, "WIFI SSID %s", longn);
    CHECK(has(say(line), "Not stored: the name must be 1 to 32 characters."));
    CHECK(has(say("WIFI PASS"), "Password stored"));                 /* open network: empty */
    CHECK_EQ(strlen(g_pass), 0u);
    CHECK(has(say("WIFI PASSWORD x"), "WIFI has no 'PASSWORD'"));    /* not PASS + space */
    /* The scan's first line is sent to the asker before the seconds of listening. */
    {
        int pushes = stub_console_pushes;
        CHECK(has(say("WIFI SCAN"), "SCAN-BEGINS\r\nSCAN-LIST"));
        CHECK_EQ(stub_console_pushes, pushes + 1);
        CHECK_EQ(stub_console_pushed_len, strlen("SCAN-BEGINS\r\n"));
    }
    CHECK(has(say("WIFI SHOW"), "SHOW-WIFI"));
    /* A new name or password is used at once, as in HDLCGW: the station joins again. */
    g_reconnect = 0;
    CHECK(has(say("WIFI SSID Other_Net"), "Network name stored; joining with it now."));
    CHECK_EQ(g_reconnect, 1);
    CHECK(has(say("WIFI PASS other-pw"), "Password stored (not shown); joining with it now."));
    CHECK_EQ(g_reconnect, 2);
    CHECK(!has(stub_console_text(), "other-pw"));
    CHECK(has(say("WIFI SSID"), "Not stored"));                      /* refused: nothing joins */
    CHECK_EQ(g_reconnect, 2);
    CHECK(has(say("WIFI CONNECT"), "Joining the network again"));
    CHECK_EQ(g_reconnect, 3);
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
    /* STAT RAW: the long-standing text, every counter. */
    memset(&g_node, 0, sizeof g_node);
    CHECK(has(say("STAT RAW"), "Node: not set (NODE <n>, then RESET)"));
    g_node.own_node = 102;
    g_node.up = true;
    g_node.ready = true;
    g_node.peer_node = 100;
    g_node.lapb_state = 3;
    g_node.frames_in = 12;
    g_line_rate = 307200;
    const char *t = say("STAT RAW");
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
    t = say("STAT RAW");
    CHECK(has(t, "Node task: 1000 passes, busy 34.0% of its time"));
    CHECK(has(t, "tick     120 / 4500"));
    CHECK(has(t, "status   90 / 0"));
    CHECK(has(t, "decode   0 / 0"));
    std::string raw = t;

    /* A program (a COMMAND control frame) ALWAYS gets that text for a plain STAT, whatever
     * the view: what it reads never moves. */
    stub_console_in_reply = true;
    CHECK(raw == say("STAT"));
    say("ADVANCED ON");
    CHECK(raw == say("STAT"));
    say("ADVANCED OFF");
    stub_console_in_reply = false;

    /* A person, short view: the frame counts and where the rest is. */
    g_node.frames_out = 9;
    g_node.bytes_out = 400;
    g_node.bytes_in = 500;
    g_node.bad_crc = 2;
    g_node.too_long = 1;
    t = say("STAT");
    CHECK(has(t, "Frames           good      bad        bytes\r\n"));
    CHECK(has(t, "  sent              9        -          400\r\n"));
    CHECK(has(t, "  received         12        3          500\r\n"));
    CHECK(has(t, "More: STAT LINE, STAT LINK, STAT USB, STAT WIFI, STAT TASK, or STAT ALL."));
    CHECK(!has(t, "Bad check (FCS)") && !has(t, "Password hash"));

    /* One group each, a counter per line with its name in words. */
    g_node.tx_full = 1;
    t = say("STAT LINE");
    CHECK(has(t, "Line\r\n  Transmit clock               307200 bit/s, on\r\n"));
    CHECK(has(t, "  Send ring full               1 time\r\n"));
    CHECK(has(t, "  Bad check (FCS)              2\r\n"));
    CHECK(has(t, "  Bytes received               77\r\n"));
    CHECK(!has(t, "XMSG datagrams"));
    g_node.tx_full = 0;
    g_node.datagrams_in = 7;
    g_node.datagrams_out = 8;
    t = say("stat link");
    CHECK(has(t, "Link\r\n  Node                         102\r\n"));
    CHECK(has(t, "  State                        up, ready (LAPB state 3)\r\n"));
    CHECK(has(t, "  Far end                      node 100\r\n"));
    CHECK(has(t, "  XMSG datagrams               7 in, 8 out\r\n"));
    t = say("STAT USB");
    CHECK(has(t, "USB\r\n  Bytes from the PC            11 (22 dropped by the core, queue full)\r\n"));
    CHECK(has(t, "  Dropped on the way to the PC 5\r\n"));
    memset(&g_tel, 0, sizeof g_tel);
    g_tel.wifi_on = true;
    g_tel.settings_source = -1;
    CHECK(has(say("STAT WIFI"), "  Network                      none stored\r\n"));
    g_tel.settings_source = 0;
    CHECK(has(say("STAT WIFI"), "  Network                      not joined\r\n"));
    g_tel.wifi_up = true;
    g_tel.ip = (172u << 24) | (1u << 16) | (168u << 8) | 192u;
    g_tel.rssi = -63;
    g_tel.wifi_connects = 1;
    g_tel.users_on = 2;
    g_tel.users = 5;
    t = say("STAT WIFI");
    CHECK(has(t, "WiFi and telnet\r\n  Network                      joined, IP 192.168.1.172, -63 dBm\r\n"));
    CHECK(has(t, "  Joined                       1 time\r\n"));
    CHECK(has(t, "  Telnet users                 2 on now, 5 so far, 0 turned away\r\n"));
    memset(&g_tel, 0, sizeof g_tel);
    t = say("STAT TASK");
    CHECK(has(t, "Link task\r\n  Passes                       1000\r\n"));
    CHECK(has(t, "  Busy                         34.0% of its time\r\n"));
    CHECK(has(t, "  Last password check          1234 ms (2000 rounds)\r\n"));
    CHECK(has(t, "  Link timers and sending      120 us a pass, longest 4500\r\n"));
    CHECK(has(t, "  Status numbers               90 us a pass, longest 0\r\n"));

    /* STAT ALL is every group; the full view makes a plain STAT the same. */
    std::string all = say("STAT ALL");
    CHECK(has(all.c_str(), "Frames  ") && has(all.c_str(), "Line\r\n") && has(all.c_str(), "Link\r\n")
          && has(all.c_str(), "USB\r\n") && has(all.c_str(), "WiFi and telnet\r\n")
          && has(all.c_str(), "Link task\r\n"));
    say("ADVANCED ON");
    CHECK(all == say("STAT"));
    say("ADVANCED OFF");
    CHECK(!(all == say("STAT")));
    /* The groups are listed by STAT ?, and a wrong one is answered with them. */
    t = say("STAT ?");
    CHECK(has(t, "STAT LINE") && has(t, "STAT TASK") && has(t, "STAT RAW"));
    CHECK(has(say("STAT NOPE"), "STAT has no 'NOPE'. It takes: LINE, LINK, USB, WIFI, TASK, ALL, RAW."));
    g_node.bad_crc = 0;
    g_node.too_long = 0;

    g_node.up_us = 0;                                 /* just started: no division by zero */
    CHECK(has(say("STAT RAW"), "busy 0.0%"));
    CHECK(has(say("STAT TASK"), "  Busy                         0.0% of its time\r\n"));
    g_node.up = false;
    g_node.ready = false;
    g_node.peer_node = -1;
    CHECK(has(say("STAT RAW"), "Node 102, LAPB state 3, down, peer -1"));
    t = say("STAT LINK");
    CHECK(has(t, "  State                        down (LAPB state 3)\r\n"));
    CHECK(has(t, "  Far end                      not known yet\r\n"));

    g_node.node_bytes = 4321;
    t = say("INFO");
    CHECK(has(t, "XMSGGW "));
    CHECK(has(t, "restart-info"));
    CHECK(has(t, "hardware-info"));
    CHECK(has(t, "XMSG node: 4321 bytes of static RAM"));

    /* No memory for the list of tasks: said, and not carried out. */
    stub_task_count = 0xFFFFFFFFu;
    CHECK(!carried_out("TASK"));
    CHECK(has(stub_console_text(), "Out of memory"));
    stub_task_count = 2;
    /* The words that differ between the firmwares (shared_commands.h): XMSGGW's own. */
    CHECK(has(say("CORES"), "LINE1: line and node on core 1, the rest and WiFi on core 0."));
    CHECK(has(say("CORES"), "LINE0: line and node on core 0, the rest on core 1."));
    CHECK(has(say("ADVANCED ON"), "View: full. HELP lists every command; STATUS and STAT show more."));
    CHECK(has(say("ADVANCED OFF"), "View: short."));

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
    /* UPDATE: the rows both firmwares share (common/update.h; here a stand-in that says which
     * row ran, the real file is tested in test_update.cpp). */
    CHECK(has(say("UPDATE"), "update-shown"));
    CHECK(has(say("UPDATE CHECK"), "update-check"));
    CHECK(has(say("update get"), "update-get"));
    CHECK(has(say("HELP UPDATE"), "UPDATE CHECK asks GitHub what the newest release is."));
    CHECK(has(say("UPDATE NOW"), "UPDATE has no 'NOW'."));
    CHECK_EQ(g_restarts, 2);
    g_console_mode = CONSOLE_DEBUG;
    CHECK(has(say("EXIT"), "Leaving the text console"));
    CHECK_EQ(g_console_mode, CONSOLE_FORWARDING);
}

/** Run one line as the console task runs a line posted from a console place: with the rights
 *  of the user who typed it. */
static const char *say_as(uint8_t rights, const char *line)
{
    stub_console_clear();
    commands_run(line, rights);
    return stub_console_text();
}

/* The rights are marks on the table rows, read by the engine (libxmsg cli/cli.h) for every
 * console place. An ordinary user may look (STATUS, STAT, INSPECT, TASK, WIFI, WIFI STATUS,
 * WIFI SCAN); the rest does not exist for them. TERM, SETUP, WIFI SETUP and WIFI SHOW run on
 * the USB console only. */
static void shared_rules(void)
{
    enum { RUNS, UNKNOWN, NO_SUB, USB_ONLY };
    const uint8_t USER = 0;
    const uint8_t ADMIN = CLI_CALL_ADMIN;
    const uint8_t ADMIN_USB = CLI_CALL_ADMIN | CLI_CALL_LOCAL;
    static const struct
    {
        const char *line;
        int who;       /* 0 user on telnet, 1 admin on telnet, 2 admin on the USB console */
        int want;
    } rows[] = {
        /* Every user may look. */
        { "STAT", 0, RUNS }, { "STATUS", 0, RUNS }, { "INSPECT", 0, RUNS }, { "TASK", 0, RUNS },
        { "WIFI", 0, RUNS }, { "WIFI STATUS", 0, RUNS }, { "WIFI SCAN", 0, RUNS }, { "WIFI ?", 0, RUNS },
        { "statu", 0, RUNS },                      /* a short form has the rights of the full name */
        /* The administrator's commands do not exist for a user, typed in full or short. */
        { "BAUD", 0, UNKNOWN }, { "BAUD 9600", 0, UNKNOWN }, { "CLOCK OFF", 0, UNKNOWN }, { "CLOC OFF", 0, UNKNOWN },
        { "LOG 3", 0, UNKNOWN }, { "TZ", 0, UNKNOWN }, { "LINK START", 0, UNKNOWN }, { "RESET", 0, UNKNOWN },
        { "DOWNLOAD", 0, UNKNOWN }, { "TERM", 0, UNKNOWN }, { "SETUP", 0, UNKNOWN }, { "ALIAS D1 1", 0, UNKNOWN },
        { "CORES", 0, UNKNOWN }, { "TTYP 93", 0, UNKNOWN }, { "PARITY OFF", 0, UNKNOWN }, { "REACH", 0, UNKNOWN },
        /* A user's WIFI has no changing sub-commands. */
        { "WIFI JOIN Net pw", 0, NO_SUB }, { "WIFI SSID x", 0, NO_SUB }, { "WIFI PASS x", 0, NO_SUB },
        { "WIFI CONNECT", 0, NO_SUB }, { "WIFI SHOW", 0, NO_SUB }, { "WIFI SETUP", 0, NO_SUB },
        /* The administrator on telnet: everything but what is for the USB console. */
        { "BAUD", 1, RUNS }, { "TZ", 1, RUNS }, { "WIFI SSID Home", 1, RUNS },
        { "TERM", 1, USB_ONLY }, { "TERM CONNECT 100", 1, USB_ONLY }, { "SETUP", 1, USB_ONLY },
        { "WIFI SHOW", 1, USB_ONLY }, { "WIFI SETUP", 1, USB_ONLY },
        /* On the USB console they run. */
        { "TERM", 2, RUNS }, { "WIFI SHOW", 2, RUNS },
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++)
    {
        uint8_t rights = (rows[i].who == 0) ? USER : (rows[i].who == 1) ? ADMIN : ADMIN_USB;
        const char *out = say_as(rights, rows[i].line);
        bool unknown = has(out, "Unknown command");
        bool no_sub = has(out, "WIFI has no");
        bool usb_only = has(out, "is for the USB console only.\r\n");
        int got = unknown ? UNKNOWN : no_sub ? NO_SUB : usb_only ? USB_ONLY : RUNS;
        if (got != rows[i].want)
        {
            printf("  row %u: \"%s\" who=%d -> %s\n", (unsigned)i, rows[i].line, rows[i].who, out);
        }
        CHECK_EQ(got, rows[i].want);
    }
    /* The password is printed on the USB console and nowhere else. */
    CHECK(has(say_as(ADMIN_USB, "WIFI SHOW"), "SHOW-WIFI"));
    CHECK(!has(say_as(ADMIN, "WIFI SHOW"), "SHOW-WIFI"));
    CHECK(has(say_as(ADMIN, "WIFI SHOW"), "WIFI SHOW is for the USB console only."));
    CHECK(has(say_as(ADMIN, "TERM"), "TERM is for the USB console only."));
    /* Help is for everybody who can see the row, and a user's WIFI help lists what a user has. */
    CHECK(has(say_as(ADMIN, "SETUP ?"), "Join a WiFi network step by step"));
    CHECK(has(say_as(USER, "WIFI ?"), "WIFI SCAN"));
    CHECK(!has(say_as(USER, "WIFI ?"), "WIFI JOIN <name>"));
    CHECK(!has(say_as(USER, "HELP ALL"), "BAUD"));
    CHECK(has(say_as(ADMIN, "HELP ALL"), "BAUD"));

    /* commands_has: what gw_console.cpp asks before it posts a line to the console task. The
     * FULL name only: the console hands a found command over with its words in full, and also
     * offers lines that fit no command, which a short form here would be. */
    CHECK(commands_has("BAUD", ADMIN));
    CHECK(commands_has("  BAUD 9600", ADMIN));
    CHECK(commands_has("baud", ADMIN));
    CHECK(!commands_has("BAU", ADMIN));
    CHECK(!commands_has("LI", ADMIN));            /* LINK here, but unclear in the console's list */
    CHECK(!commands_has("BAUD", USER));
    CHECK(commands_has("STATUS", USER));
    CHECK(commands_has("WIFI JOIN a b", USER));  /* the row is the user's; JOIN is refused when run */
    CHECK(!commands_has("NOSUCH", ADMIN_USB));
    CHECK(!commands_has("", ADMIN_USB));
    CHECK(!commands_has("   ", ADMIN_USB));
    CHECK(!commands_has(NULL, ADMIN_USB));
    CHECK(!commands_has("210", ADMIN_USB));
}

/* The table the console's list gets: marked so the console only FINDS its rows (the console
 * task runs them), every row with its texts, and the rights marks where they belong. */
static void shared_table(void)
{
    bool saw_baud = false, saw_stat = false, saw_term = false;
    int count = 0;

    CHECK(COMMANDS_TABLE.posted);
    CHECK(COMMANDS_TABLE.groups != NULL);
    for (const CliCommand *c = COMMANDS_TABLE.commands; c->name != NULL; c++)
    {
        count++;
        CHECK(c->summary != NULL && c->args != NULL && c->handler != NULL);
        if (strcmp(c->name, "BAUD") == 0)
        {
            saw_baud = true;
            CHECK((c->flags & CLI_ADMIN) != 0u);
            CHECK(c->explain != NULL);                 /* the limits of this chip */
            CHECK(has(c->summary, "Show or set the speed"));
        }
        if (strcmp(c->name, "STAT") == 0)
        {
            saw_stat = true;
            CHECK((c->flags & CLI_ADMIN) == 0u);
        }
        if (strcmp(c->name, "TERM") == 0)
        {
            saw_term = true;
            CHECK((c->flags & (CLI_ADMIN | CLI_LOCAL)) == (CLI_ADMIN | CLI_LOCAL));
        }
    }
    CHECK(count > 20);
    CHECK(saw_baud && saw_stat && saw_term);
}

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
    /* One space separates the name; everything after it is the name, spaces inside it too.
     * Spaces at its ends are typing slips and are dropped, as in HDLCGW and in the setup
     * questions (board_trim_ssid). */
    CHECK(has(say("WIFI SSID two  spaces "), "Network name stored"));
    CHECK_EQ(strcmp(g_ssid, "two  spaces"), 0);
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
    g_tel.wifi_on = true;
    snprintf(g_ssid, sizeof g_ssid, "Net");
    CHECK(has(say("STATUS"), "WiFi     WAIT     joining Net ..."));
    /* While WIFI JOIN tries another network, that one is named: in STATUS, in WIFI and in
     * the state a program reads. */
    g_wifi_trying = true;
    snprintf(g_wifi_try_ssid, BOARD_SSID_SIZE, "Trial");
    CHECK(has(say("STATUS"), "WiFi     WAIT     joining Trial ..."));
    CHECK(has(say("WIFI"), "WiFi network Trial (shared with HDLCGW), not joined"));
    {
        char state[600];
        (void)commands_state_text(state, sizeof state);
        CHECK(has(state, "ssid=Trial"));
    }
    /* And the radio is the trial's: no scan and no setup questions (they begin with a scan)
     * until it is over. Both are marked as not carried out. */
    {
        int pushes = stub_console_pushes;
        CHECK(has(say("WIFI SCAN"), "WIFI JOIN is trying a network now. Give it up to 15 s, then ask again."));
        CHECK(!has(say("WIFI SCAN"), "SCAN-LIST"));
        CHECK_EQ(stub_console_pushes, pushes);
        CHECK(!carried_out("WIFI SCAN"));
        CHECK(has(say("WIFI SETUP"), "WIFI JOIN is trying a network now."));
        CHECK(!carried_out("WIFI SETUP"));
    }
    g_wifi_trying = false;
    CHECK(carried_out("WIFI SCAN"));
    CHECK(has(say("WIFI"), "WiFi network Net (shared with HDLCGW), not joined"));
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
    /* A count of one reads "1 time", every other count "times". */
    CHECK(has(s, "joined 0 times; telnet users so far"));
    CHECK(has(s, "send ring full 0 times"));
    g_tel.wifi_connects = 1;
    g_node.tx_full = 1;
    s = say("STATUS");
    CHECK(has(s, "joined 1 time; telnet users so far"));
    CHECK(has(s, "send ring full 1 time\r\n"));
    g_tel.wifi_connects = 0;
    g_node.tx_full = 0;
    CHECK(has(say("HELP"), "PARITY"));
    CHECK(has(say("ADVANCED OFF"), "View: short"));
    CHECK(has(say("ADVANCED MAYBE"), "ADVANCED ON or ADVANCED OFF"));

    /* WIFI JOIN asks the station to try the network and answers at once. It stores nothing
     * itself and switches nothing: the station does that once the network has joined. */
    int before = g_reconnect;
    int tries = g_wifi_tries;
    int switch_sets = g_wifi_switch_sets;
    snprintf(g_ssid, sizeof g_ssid, "%s", "Old");
    snprintf(g_pass, sizeof g_pass, "%s", "old pw");
    CHECK(carried_out("WIFI JOIN Home secret pw "));
    s = stub_console_text();
    CHECK(has(s, "Joining \"Home\" ... the result comes within 15 s"));
    CHECK(has(s, "kept until this network has joined"));
    CHECK(!has(s, "secret"));
    CHECK_EQ(g_wifi_tries, tries + 1);
    CHECK_EQ(strcmp(g_wifi_try_ssid, "Home"), 0);
    CHECK_EQ(strcmp(g_wifi_try_pass, "secret pw "), 0);   /* everything after the name, spaces too */
    CHECK_EQ(strcmp(g_ssid, "Old"), 0);                   /* what is stored is not touched */
    CHECK_EQ(strcmp(g_pass, "old pw"), 0);
    CHECK_EQ(g_reconnect, before);
    CHECK_EQ(g_wifi_switch_sets, switch_sets);
    CHECK(carried_out("WIFI JOIN   Open"));               /* no password: an open network */
    CHECK_EQ(strcmp(g_wifi_try_ssid, "Open"), 0);
    CHECK_EQ(strcmp(g_wifi_try_pass, ""), 0);
    CHECK(has(say("WIFI JOIN"), "WIFI JOIN <name> <password>"));
    /* A name longer than a name may be is refused whole, not cut with its tail as password. */
    CHECK(has(say("WIFI JOIN ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFGH pw"), "the name must be 1 to 32 characters"));
    CHECK(has(say("WIFI JOIN Home 01234567890123456789012345678901234567890123456789012345678901234"),
              "the password is at most 64 characters"));
    CHECK_EQ(g_wifi_tries, tries + 2);
    /* One at a time. */
    g_wifi_try_rc = -2;
    CHECK(!carried_out("WIFI JOIN Home pw"));
    CHECK(has(stub_console_text(), "an earlier WIFI JOIN is still trying"));
    g_wifi_try_rc = 0;
    CHECK_EQ(strcmp(g_ssid, "Old"), 0);
    CHECK_EQ(g_reconnect, before);

    /* SHOW and SETUP are stopped in a short form whoever asks. */
    CHECK(has(say("WIFI SH"), "Type SHOW in full"));
    CHECK(!has(stub_console_text(), "SHOW-WIFI"));
    CHECK(has(say("WIFI SETU"), "Type SETUP in full"));
}


/* What a STATE control frame is answered with: the keys both firmwares send, then XMSGGW's
 * own, each on a line of its own. The text is compared whole. */
static void the_state_text(void)
{
    char text[512];
    size_t n;

    /* A board just started: no network stored, no node number, the link down. */
    stub_nvs_erase_all();
    std::string ssid_before = g_ssid, pass_before = g_pass;   /* what earlier tests stored */
    g_ssid[0] = '\0';                        /* no network stored */
    g_pass[0] = '\0';
    memset(&g_tel, 0, sizeof g_tel);
    g_tel.wifi_state = HOST_WIFI_OFF;
    g_tel.hostname = "xmsggw";
    memset(&g_node, 0, sizeof g_node);
    g_node.peer_node = -1;
    g_line_rate = 38400;
    g_console_out_log_level = 0;
    n = commands_state_text(text, sizeof text);
    CHECK(std::string(text, n) ==
          "wifi=off\nssid=\nwifi_state=off\nip=\nrssi=0\nhostname=xmsggw\nbaud=38400\nlog=0\n"
          "wifi_reason=0\nnode=0\nlink=down\npeer=\nusers=0\n");

    /* A network stored and joined, the link up with node 100, two people on telnet. */
    (void)say("WIFI SSID Home net=5G");
    (void)say("WIFI PASS secretpw");
    g_tel.wifi_on = true;                   /* the switch, not "a network is stored" */
    g_tel.wifi_up = true;
    g_tel.wifi_state = HOST_WIFI_CONNECTED;
    g_tel.ip = 0x2801A8C0u;                 /* 192.168.1.40, first number in the low byte */
    g_tel.rssi = -58;
    g_tel.users_on = 2;
    g_node.own_node = 210;
    g_node.up = true;
    g_node.peer_node = 100;
    g_line_rate = 307200;
    g_console_out_log_level = 5;
    n = commands_state_text(text, sizeof text);
    std::string t(text, n);
    if (t != "wifi=on\nssid=Home net=5G\nwifi_state=connected\nip=192.168.1.40\nrssi=-58\n"
             "hostname=xmsggw\nbaud=307200\nlog=5\nwifi_reason=0\nnode=210\nlink=up\npeer=100\nusers=2\n")
    {
        printf("  state text: [%s]\n", t.c_str());
    }
    CHECK(t == "wifi=on\nssid=Home net=5G\nwifi_state=connected\nip=192.168.1.40\nrssi=-58\n"
               "hostname=xmsggw\nbaud=307200\nlog=5\nwifi_reason=0\nnode=210\nlink=up\npeer=100\nusers=2\n");
    CHECK(!has(t.c_str(), "secretpw"));      /* the password is never part of it */

    /* Stored but not joined: no address and no signal, also when old ones are in the counters. */
    g_tel.wifi_up = false;
    g_tel.wifi_state = HOST_WIFI_NO_SSID;
    g_tel.wifi_reason = 201;                 /* the network was not found */
    n = commands_state_text(text, sizeof text);
    t = std::string(text, n);
    CHECK(has(t.c_str(), "wifi=on\n"));
    CHECK(has(t.c_str(), "\nwifi_state=no_ssid\nip=\nrssi=0\n"));
    CHECK(has(t.c_str(), "\nwifi_reason=201\n"));

    /* A network stored but the switch off: wifi=off, and the name is still told. */
    g_tel.wifi_on = false;
    g_tel.wifi_state = HOST_WIFI_OFF;
    n = commands_state_text(text, sizeof text);
    t = std::string(text, n);
    CHECK(has(t.c_str(), "wifi=off\nssid=Home net=5G\nwifi_state=off\n"));
    g_tel.wifi_on = true;

    /* Little room: whole lines only. */
    memset(text, '#', sizeof text);
    n = commands_state_text(text, 10);
    CHECK(std::string(text, n) == "wifi=on\n");
    CHECK_EQ(text[10], '#');

    g_console_out_log_level = 3;   /* as the stand-ins start */
    memset(&g_tel, 0, sizeof g_tel);
    memset(&g_node, 0, sizeof g_node);
    g_node.peer_node = -1;
    snprintf(g_ssid, sizeof g_ssid, "%s", ssid_before.c_str());
    snprintf(g_pass, sizeof g_pass, "%s", pass_before.c_str());
}

/* Whether a line was carried out, for every row of the command table and every sub-command
 * row: at least one line that is carried out, and one line for each way the handler refuses.
 * The answer is what a COMMAND control frame's reply carries as its ERROR flag. The lines run in
 * the order written: ALIAS DEL deletes what the line before it stored, and the second
 * TERM CONNECT finds the first one's session. Not in the table, because nothing here can make
 * it happen: no memory for TASK's list or ALIAS's list, a node number, terminal type or parity
 * choice that cannot be stored, and TERM TYPE into an open session (a session is opened by the
 * task that keeps the link, which does not run here; test_term.cpp has it). */
static void outcome_of_every_command(void)
{
    /* What the stand-ins are set to before the line runs. */
    enum
    {
        PLAIN,            /* a board just started: no node number, the link down */
        NO_CONSOLE,       /* the text console is not open: nobody can answer SETUP's questions */
        LINK_UP,          /* the link is up and the far end is known */
        CORES_REFUSED,    /* the core setting cannot be stored */
        SSID_REFUSED,     /* the network name cannot be stored */
        JOIN_RUNNING,     /* the station is still trying an earlier WIFI JOIN */
        SWITCH_REFUSED,   /* the board file refuses to switch firmware */
        SCAN_FAILS,       /* the WiFi radio does not do the scan */
        RATE_NOT_STORED,  /* the board file cannot store the line rate */
        NO_STORE          /* the settings store takes no write */
    };
    static const struct
    {
        const char *line;
        bool carried_out;
        int with;
    } CASES[] = {
        /* Refusals that come from under the command. */
        { "WIFI SCAN", false, SCAN_FAILS },
        { "BAUD 307200", false, RATE_NOT_STORED },   /* the clock runs at it, but it is not stored */
        { "ALIAS DEL NOSUCH", false, PLAIN },
        { "NODE 210", false, NO_STORE }, { "TTYP 3", false, NO_STORE }, { "PARITY ON", false, NO_STORE },
        { "ALIAS D102 102", false, NO_STORE },
        /* The engine's own answers. */
        { "NOSUCH", false, PLAIN }, { "HELP", true, PLAIN }, { "", true, PLAIN }, { "BAUD ?", true, PLAIN },
        /* Start here */
        { "SETUP", true, PLAIN }, { "SETUP", false, NO_CONSOLE },
        { "STATUS", true, PLAIN },
        { "HELP ALL", true, PLAIN },
        { "ADVANCED", true, PLAIN }, { "ADVANCED ON", true, PLAIN }, { "ADVANCED OFF", true, PLAIN },
        { "ADVANCED MAYBE", false, PLAIN },
        { "EXIT", true, PLAIN },
        /* Node and link */
        { "NODE", true, PLAIN }, { "NODE 210", true, PLAIN }, { "NODE 0", false, PLAIN }, { "NODE abc", false, PLAIN },
        { "LINK START", true, PLAIN }, { "LINK STOP", true, PLAIN },
        { "LINK", false, PLAIN },                                          /* START or STOP is missing */
        { "LINK RESTART", false, PLAIN },
        { "REACH", true, LINK_UP }, { "REACH", false, PLAIN },
        { "STAT", true, PLAIN }, { "STAT LINE", true, PLAIN }, { "STAT LINK", true, PLAIN }, { "STAT USB", true, PLAIN },
        { "STAT WIFI", true, PLAIN }, { "STAT TASK", true, PLAIN }, { "STAT ALL", true, PLAIN }, { "STAT RAW", true, PLAIN },
        { "STAT NOPE", false, PLAIN },
        { "ALIAS", true, PLAIN }, { "ALIAS D102 102", true, PLAIN },
        { "ALIAS D102", false, PLAIN },                                    /* no system number */
        { "ALIAS 102 5", false, PLAIN },                                   /* a name of only digits is not stored */
        { "ALIAS DEL D102", true, PLAIN }, { "ALIAS READ", true, PLAIN },
        /* WiFi and terminals */
        { "WIFI", true, PLAIN },
        { "WIFI JOIN Home pw", true, PLAIN },
        { "WIFI JOIN", false, PLAIN },                                      /* no name */
        { "WIFI JOIN ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFGH pw", false, PLAIN }, /* the name is too long */
        { "WIFI JOIN Home pw", false, JOIN_RUNNING },                       /* an earlier one still tries */
        { "WIFI JOIN Home 01234567890123456789012345678901234567890123456789012345678901234", false, PLAIN },
        { "WIFI SETUP", true, PLAIN }, { "WIFI SETUP", false, NO_CONSOLE },
        { "WIFI SCAN", true, PLAIN }, { "WIFI STATUS", true, PLAIN }, { "WIFI CONNECT", true, PLAIN },
        { "WIFI SHOW", true, PLAIN },
        { "WIFI SSID Home", true, PLAIN }, { "WIFI SSID", false, PLAIN },
        { "WIFI PASS secret", true, PLAIN },
        { "WIFI PASS 01234567890123456789012345678901234567890123456789012345678901234", false, PLAIN },
        { "WIFI NONSENSE", false, PLAIN },
        { "TERM", true, PLAIN },
        { "TERM CONNECT", false, PLAIN }, { "TERM CONNECT NOSUCH", false, PLAIN },
        { "TERM CONNECT 100", true, PLAIN },
        { "TERM CONNECT 101", false, PLAIN },                               /* one is asked for already */
        { "TERM TYPE hello", false, PLAIN },                                /* no session is open */
        { "TERM SHOW", true, PLAIN }, { "TERM STATUS", true, PLAIN }, { "TERM HANGUP", true, PLAIN },
        { "TERM FLY", false, PLAIN },
        { "TTYP", true, PLAIN }, { "TTYP 93", true, PLAIN }, { "TTYP x", false, PLAIN }, { "TTYP 65536", false, PLAIN },
        { "PARITY", true, PLAIN }, { "PARITY OFF", true, PLAIN }, { "PARITY ON", true, PLAIN },
        { "PARITY MAYBE", false, PLAIN },
        /* Line */
        { "BAUD", true, PLAIN }, { "BAUD 307200", true, PLAIN }, { "BAUD MAX", true, PLAIN }, { "BAUD DEFAULT", true, PLAIN },
        { "BAUD HELP", true, PLAIN },
        { "BAUD abc", false, PLAIN }, { "BAUD 9599", false, PLAIN },
        { "CLOCK", true, PLAIN }, { "CLOCK OFF", true, PLAIN }, { "CLOCK ON", true, PLAIN }, { "CLOCK MAYBE", false, PLAIN },
        { "INSPECT", true, PLAIN }, { "INSPECT BAD", true, PLAIN },         /* nothing to show yet is an answer */
        { "INSPECT BAD 4", false, PLAIN }, { "INSPECT BAD x", false, PLAIN },
        { "LOG", true, PLAIN }, { "LOG 3", true, PLAIN }, { "LOG 6", false, PLAIN }, { "LOG x", false, PLAIN },
        /* Board */
        { "INFO", true, PLAIN },
        { "TZ", true, PLAIN }, { "TZ UTC0", true, PLAIN }, { "TZ DEFAULT", true, PLAIN },
        { "TZ YYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYYY", false, PLAIN },
        { "RESET", true, PLAIN },
        { "DOWNLOAD", true, PLAIN },
        { "FIRMWARE", true, PLAIN }, { "FIRMWARE SWITCH", true, PLAIN }, { "FIRMWARE NOW", false, PLAIN },
        { "FIRMWARE SWITCH", false, SWITCH_REFUSED },
        { "UPDATE", true, PLAIN }, { "UPDATE CHECK", true, PLAIN }, { "UPDATE GET", true, PLAIN },
        { "UPDATE NOW", false, PLAIN },
        { "CORES", true, PLAIN }, { "CORES LINE1", true, PLAIN }, { "CORES DEFAULT", true, PLAIN },
        { "CORES BOTH", false, PLAIN }, { "CORES LINE1", false, CORES_REFUSED },
        { "TASK", true, PLAIN },
    };
    /* What the lines change, kept to be put back. */
    uint32_t line_rate = g_line_rate, board_rate = g_board_rate, set_rate_calls = g_set_rate_calls;
    bool clock_on = g_clock_on;
    node_status node = g_node;
    telnet_task_stats tel = g_tel;
    int restarts = g_restarts, restarts_download = g_restarts_download;
    int start = g_start, stop = g_stop, reach = g_reach, reconnect = g_reconnect;
    int cores_stored = g_cores_stored, cores_active = g_cores_active;
    uint8_t log_level = g_console_out_log_level;
    console_mode mode = g_console_mode;
    char tz_text[BOARD_TZ_SIZE], ssid[BOARD_SSID_SIZE], pass[BOARD_PASS_SIZE];
    memcpy(tz_text, g_tz, sizeof tz_text);
    memcpy(ssid, g_ssid, sizeof ssid);
    memcpy(pass, g_pass, sizeof pass);

    stub_nvs_erase_all();
    cli_set_advanced(false);
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++)
    {
        memset(&g_node, 0, sizeof g_node);
        g_node.peer_node = -1;
        g_wifi_setup_ok = true;
        g_cores_rc = 0;
        g_wifi_ssid_rc = 0;
        g_firmware_switch_rc = 0;
        g_wifi_scan_ok = true;
        g_wifi_try_rc = 0;
        g_board_rate_rc = 0;
        stub_nvs_refuse_writes = false;
        switch (CASES[i].with)
        {
        case SCAN_FAILS:
            g_wifi_scan_ok = false;
            break;
        case RATE_NOT_STORED:
            g_board_rate_rc = -1;
            break;
        case NO_STORE:
            stub_nvs_refuse_writes = true;
            break;
        case NO_CONSOLE:
            g_wifi_setup_ok = false;
            break;
        case LINK_UP:
            g_node.up = true;
            g_node.peer_node = 100;
            break;
        case CORES_REFUSED:
            g_cores_rc = -1;
            break;
        case SSID_REFUSED:
            g_wifi_ssid_rc = -1;
            break;
        case JOIN_RUNNING:
            g_wifi_try_rc = -2;
            break;
        case SWITCH_REFUSED:
            g_firmware_switch_rc = -1;
            break;
        default:
            break;
        }

        bool got = carried_out(CASES[i].line);
        if (got != CASES[i].carried_out)
        {
            printf("  line '%s' (case %u, stand-ins %d): carried out=%d, expected %d (%s)\n", CASES[i].line,
                   (unsigned)i, CASES[i].with, (int)got, (int)CASES[i].carried_out, stub_console_text());
        }
        CHECK(got == CASES[i].carried_out);
    }

    /* Put back what the lines and this test changed. */
    g_wifi_setup_ok = true;
    g_cores_rc = 0;
    g_wifi_ssid_rc = 0;
    g_firmware_switch_rc = 0;
    g_wifi_scan_ok = true;
    g_board_rate_rc = 0;
    stub_nvs_refuse_writes = false;
    g_line_rate = line_rate;
    g_board_rate = board_rate;
    g_set_rate_calls = set_rate_calls;
    g_clock_on = clock_on;
    g_node = node;
    g_tel = tel;
    g_restarts = restarts;
    g_restarts_download = restarts_download;
    g_start = start;
    g_stop = stop;
    g_reach = reach;
    g_reconnect = reconnect;
    g_cores_stored = cores_stored;
    g_cores_active = cores_active;
    g_console_out_log_level = log_level;
    g_console_mode = mode;
    memcpy(g_tz, tz_text, sizeof tz_text);
    memcpy(g_ssid, ssid, sizeof ssid);
    memcpy(g_pass, pass, sizeof pass);
    cli_set_advanced(false);
    stub_nvs_erase_all();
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
    shared_table();
    extra_spaces();
    status_and_views();
    the_state_text();
    outcome_of_every_command();
    CHECK_EQ(stub_sem_held_count(), 0);
    CHECK_EQ(stub_nvs_open_handles(), 0);
    TEST_DONE();
}
