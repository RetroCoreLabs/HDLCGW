/* PC test of HDLCGW/commands.cpp, the real file: the command line split (extra spaces), BAUD, TZ,
 * CORES, CLOCK, LOOPBACK, DEBUG, LOG, WIFI, TCP, MIRROR, WIRELESS, SEND. The line driver, the WiFi
 * task and the console task are scripted stand-ins (stubs/hd_stubs.*); board.cpp is the real one. */
#include <string>
#include "commands.h"
#include "board.h"
#include "board_idf.h"
#include "cli_view.h"
#include "hd_stubs.h"
#include "host_lines.h"
#include "wifi_task.h"
#include "console_out.h"
#include "test_util.h"

extern const char *stub_console_text(void);
extern void stub_console_clear(void);

static std::string run(const char *line)
{
    char buf[256];
    snprintf(buf, sizeof buf, "%s", line);
    stub_console_clear();
    commands_process(buf);
    return stub_console_text();
}
static bool has(const std::string &s, const char *p) { return s.find(p) != std::string::npos; }
extern int stub_console_pushes;        /* console_out_reply_push() calls */
extern size_t stub_console_pushed_len; /* text printed when it was last called */

/* Run one line and say whether it was carried out: what a COMMAND control frame's reply
 * carries as its ERROR flag (commands.h). */
static bool carried_out(const char *line)
{
    char buf[256];
    snprintf(buf, sizeof buf, "%s", line);
    stub_console_clear();
    return commands_process(buf);
}

static void fresh(void)
{
    stub_nvs_erase_all();
    hd_stubs_reset();
    stub_console_clear();
}

static void the_line_is_split_at_spaces(void)
{
    fresh();
    CHECK(has(run("NOSUCH"), "Unknown command 'NOSUCH'"));
    CHECK(run("").empty());
    CHECK(has(run("clock"), "Transmit clock is ON"));            /* any case */
    /* Several spaces between the command and its argument must not change the answer. */
    CHECK(has(run("CLOCK   OFF"), "Transmit clock OFF"));
    CHECK(!hd_clock_on);
    CHECK(has(run("CLOCK  ON"), "Transmit clock ON"));
    CHECK(hd_clock_on);
    CHECK(has(run("TZ  UTC0"), "Time zone: UTC0"));
    CHECK(has(run("LOOPBACK    ON"), "Loopback mode enabled."));
    /* Only spaces after the command is the same as no argument. */
    CHECK(has(run("CLOCK    "), "Transmit clock is"));
    CHECK(has(run("BAUD   "), "Current baud rate: 38400"));
}

static void baud(void)
{
    fresh();
    CHECK(has(run("BAUD"), "Current baud rate: 38400"));
    CHECK(has(run("BAUD 307200"), "Baud rate set to 307200"));
    CHECK_EQ(hd_rate, 307200u);
    CHECK_EQ(board_rate(), 307200u);                              /* stored for both firmwares */
    CHECK(has(run("BAUD 9600"), "Baud rate set to 9600"));
    CHECK(has(run("BAUD 983000"), "Baud rate set to 983000"));
    int calls = hd_set_rate_calls;
    CHECK(has(run("BAUD 9599"), "Bit rate must be 9600..983000."));
    CHECK(has(run("BAUD 983001"), "Bit rate must be 9600..983000."));
    CHECK(has(run("BAUD 0"), "Bit rate must be"));
    CHECK(has(run("BAUD 12x"), "Not a number, MAX, DEFAULT or HELP."));
    CHECK(has(run("BAUD -5"), "Bit rate must be"));
    CHECK(has(run("BAUD 4294967296"), "Bit rate"));                /* 2^32 must not wrap into range */
    CHECK(has(run("BAUD 4294976496"), "Bit rate"));                /* 2^32 + 9200 would wrap to 9200 */
    CHECK_EQ(hd_set_rate_calls, calls);
    CHECK_EQ(hd_rate, 983000u);
    CHECK(has(run("BAUD MAX"), "Baud rate set to MAX (983000)"));
    CHECK(has(run("baud default"), "Baud rate set to DEFAULT ("));
    std::string h = run("BAUD HELP");
    CHECK(has(h, "BAUD MAX"));
    CHECK(has(h, "The design rate is 307200."));
    CHECK(has(run("BAUD ?"), "BAUD DEFAULT"));
}

static void tz_and_cores(void)
{
    fresh();
    CHECK(has(run("TZ"), "Time zone: CET-1CEST"));
    CHECK(has(run("TZ UTC0"), "Time zone: UTC0"));
    CHECK(has(run("TZ default"), "Time zone: CET-1CEST"));
    CHECK(has(run(("TZ " + std::string(80, 'Z')).c_str()), "could not be stored (at most 63 characters)"));
    CHECK(has(run("CORES"), "Core setting FLOAT"));
    /* The words that differ between the firmwares (shared_commands.h): HDLCGW's own. */
    CHECK(has(run("CORES"), "LINE1: line on core 1, the rest and WiFi on core 0."));
    CHECK(has(run("CORES"), "LINE0: line on core 0, the rest on core 1."));
    CHECK(has(run("ADVANCED ON"), "View: full. HELP lists every command; STATUS, STAT and INFO show more."));
    CHECK(has(run("ADVANCED OFF"), "View: short."));
    CHECK(has(run("CORES LINE1"), "Core setting LINE1"));
    CHECK_EQ(board_cores(), CORES_LINE1);
    CHECK(has(run("CORES line0"), "Core setting LINE0"));
    CHECK(has(run("CORES DEFAULT"), "Core setting FLOAT"));
    CHECK(has(run("CORES BOTH"), "Usage: CORES [FLOAT|LINE1|LINE0|DEFAULT]"));
    CHECK(has(run("CORES 1"), "Usage: CORES"));
    CHECK_EQ(board_cores(), BOARD_CORES_DEFAULT);
}

static void switches(void)
{
    fresh();
    CHECK(has(run("LOOPBACK"), "Loopback is currently OFF"));
    CHECK(has(run("LOOPBACK on"), "enabled"));
    CHECK(g_loopback_enabled);
    CHECK(has(run("LOOPBACK OFF"), "disabled"));
    CHECK(has(run("LOOPBACK MAYBE"), "Invalid parameter. Use ON or OFF."));
    CHECK(!g_loopback_enabled);
    CHECK(has(run("CLOCK MAYBE"), "Usage: CLOCK ON|OFF"));
    CHECK(hd_clock_on);
    CHECK(has(run("DEBUG"), "HDLC decoding OFF, ECHO OFF"));
    CHECK(has(run("DEBUG HDLC ON"), "HDLC decoding ON."));
    CHECK(g_hdlc_mode);
    CHECK(has(run("DEBUG  echo   on"), "ECHO ON."));               /* spaces anywhere between the words */
    CHECK(g_echo_enabled);
    CHECK(has(run("DEBUG"), "HDLC decoding ON, ECHO ON"));
    CHECK(has(run("DEBUG HDLC"), "Usage: DEBUG [HDLC|ECHO ON|OFF]"));
    CHECK(has(run("DEBUG HDLC MAYBE"), "Usage: DEBUG"));
    CHECK(has(run("DEBUG FOO ON"), "DEBUG has no 'FOO'. It takes: HDLC, ECHO."));
    CHECK(has(run("DEBUG HDLC ON X"), "Usage: DEBUG"));           /* ON or OFF and nothing else */
    CHECK(g_hdlc_mode);                                           /* the refused line changed nothing */
    /* A long word is not cut down to a name it starts with. */
    CHECK(has(run("DEBUG HDLCHDLCHDLC ON"), "DEBUG has no 'HDLCHDLCHDLC'"));
    CHECK(has(run("MIRROR"), "MIRROR is OFF"));
    CHECK(has(run("MIRROR ON"), "MIRROR ON:"));
    CHECK(hd_mirror);
    CHECK(has(run("MIRROR x"), "Invalid parameter. Use ON or OFF."));
    CHECK(has(run("WIRELESS"), "WIRELESS is OFF"));
    CHECK(has(run("WIRELESS ON FORCE"), "WIRELESS ON:"));       /* old scripts still send it */
    CHECK(hd_wireless);
    CHECK(has(run("WIRELESS OFF"), "WIRELESS OFF:"));
    CHECK(has(run("WIRELESS 1"), "Use WIRELESS ON or WIRELESS OFF."));
    CHECK(has(run("LOG"), "Log level 3 (INFO)"));
    CHECK(has(run("LOG 5"), "Log level 5 (TRACE)"));
    CHECK(has(run("LOG 0"), "Log level 0 (OFF)"));
    CHECK(has(run("LOG 6"), "Usage: LOG [0..5]"));
    CHECK(has(run("LOG x"), "Usage: LOG [0..5]"));
    CHECK(has(run("LOG 3 "), "Usage: LOG [0..5]"));
    CHECK_EQ(g_console_out_log_level, 0);
    CHECK(has(run("LOG 4294967297"), "Usage: LOG [0..5]"));      /* 2^32 + 1 must not read as 1 */
    CHECK_EQ(g_console_out_log_level, 0);
}

static void wifi_and_tcp(void)
{
    fresh();
    CHECK(has(run("WIFI"), "wifi-status"));
    CHECK(has(run("WIFI STATUS"), "wifi-status"));
    /* The name and the password are stored for both firmwares (the real common/board.cpp
     * runs here) and the station joins with the new value at once. */
    char ssid[BOARD_SSID_SIZE], pass[BOARD_PASS_SIZE];
    CHECK(has(run("WIFI SSID  HackerCorp "), "Network name stored; joining with it now."));
    CHECK(has(hd_wifi_calls, "connect;"));
    CHECK(has(run("WIFI PASS secret"), "Password stored (not shown); joining with it now."));
    CHECK(!has(stub_console_text(), "secret"));
    CHECK_EQ(board_wifi(ssid, pass), 0);
    CHECK_EQ(strcmp(ssid, "HackerCorp"), 0);            /* spaces at the ends are typing slips */
    CHECK_EQ(strcmp(pass, "secret"), 0);
    hd_wifi_calls.clear();
    CHECK(has(run("WIFI SSID ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFG"), "Not stored: the name must be 1 to 32 characters."));
    CHECK(has(run((std::string("WIFI PASS ") + std::string(65, 'p')).c_str()), "Not stored: the password is at most 64 characters."));
    CHECK(hd_wifi_calls.empty());                       /* refused: nothing joins */
    CHECK_EQ(board_wifi(ssid, pass), 0);
    CHECK_EQ(strcmp(ssid, "HackerCorp"), 0);
    hd_wifi_calls.clear();
    CHECK(has(run("WIFI ON"), "WiFi ON"));
    CHECK(has(run("WIFI OFF"), "WiFi OFF"));
    CHECK(has(run("WIFI CONNECT"), "Joining the network again"));
    CHECK(has(run("WIFI CLEAR"), "All WiFi and TCP settings erased"));
    CHECK(hd_wifi_calls == "enable;disable;connect;clear;");
    /* SCAN and SHOW are the shared board code's (tested in test_board): here only that they
     * are reached. SHOW prints the stored name. */
    CHECK(has(run("WIFI SSID ShowMe"), "stored"));
    {
        /* Its first line goes to the asker before the seconds of listening. */
        int pushes = stub_console_pushes;
        CHECK(has(run("WIFI SCAN"), "Looking for networks"));
        CHECK_EQ(stub_console_pushes, pushes + 1);
        CHECK_EQ(stub_console_pushed_len, strlen("Looking for networks (a few seconds)...\r\n"));
        /* Not while WIFI JOIN is trying a network: the scan would stop that join. */
        hd_wifi_trying = true;
        CHECK(has(run("WIFI SCAN"), "WIFI JOIN is trying a network now. Give it up to 15 s, then ask again."));
        CHECK(!has(run("WIFI SCAN"), "Looking for networks"));
        CHECK(!carried_out("WIFI SCAN"));
        CHECK(has(run("WIFI SETUP"), "WIFI JOIN is trying a network now."));
        CHECK(!carried_out("WIFI SETUP"));
        hd_wifi_trying = false;
    }
    CHECK(has(run("WIFI SHOW"), "ShowMe"));
    CHECK(has(run("WIFI BOGUS"), "WIFI has no 'BOGUS'. It takes: JOIN, SETUP, SCAN"));
    CHECK(has(run("WIFI SETUP"), ""));                           /* the console task takes it */
    hd_wifi_setup_ok = false;
    CHECK(has(run("WIFI SETUP"), "WIFI SETUP asks questions"));
    hd_wifi_setup_ok = true;
    hd_wifi_calls.clear();
    CHECK(has(run("TCP SERVER"), "TCP SERVER on port 1362"));
    CHECK(has(run("TCP SERVER 2000"), "TCP SERVER on port 2000"));
    CHECK(has(run("TCP SERVER 0"), "Port must be 1..65535."));
    CHECK(has(run("TCP SERVER 65536"), "Port must be 1..65535."));
    CHECK(has(run("TCP SERVER 4294967297"), "Port must be 1..65535."));
    CHECK(has(run("TCP SERVER x"), "Port must be 1..65535."));
    CHECK(has(hd_wifi_calls, "tcp=1,,1362;"));
    CHECK(has(hd_wifi_calls, "tcp=1,,2000;"));
    CHECK(!has(hd_wifi_calls, "tcp=1,,0;"));
    hd_wifi_calls.clear();
    CHECK(has(run("TCP CLIENT nd100x.local 1362"), "TCP CLIENT: dialing nd100x.local:1362"));
    CHECK(has(hd_wifi_calls, "tcp=2,nd100x.local,1362;"));
    CHECK(has(run("TCP CLIENT nd100x.local"), "Use TCP CLIENT <host> <port>."));
    CHECK(has(run("TCP CLIENT nd100x.local 0"), "Use TCP CLIENT <host> <port>."));
    CHECK(has(run("TCP CLIENT nd100x.local 70000"), "Use TCP CLIENT <host> <port>."));
    CHECK(has(run("TCP CLIENT"), "Use TCP CLIENT <host> <port>."));
    hd_wifi_rc = -1;
    CHECK(has(run("TCP CLIENT h 5"), "Host name is at most"));
    hd_wifi_rc = 0;
    CHECK(has(run("TCP OFF"), "TCP OFF"));
    CHECK(has(hd_wifi_calls, "tcp=0,,1362;"));
    CHECK(has(run("TCP"), "wifi-status"));
    CHECK(has(run("TCP DEBUG"), ""));
    CHECK(has(run("TCP WHAT"), "TCP has no 'WHAT'. It takes: SERVER, CLIENT, OFF, DEBUG."));
}

static void send_and_dump(void)
{
    fresh();
    CHECK(has(run("SEND"), "Usage: SEND <hex bytes>"));
    CHECK(has(run("SEND zz"), "Usage: SEND <hex bytes>"));
    CHECK(has(run("SEND 01 02 03"), "Data sent to buffer."));
    CHECK_EQ(hd_pushed, 3);
    hd_push_rc = -1;
    CHECK(has(run("SEND 01"), "Too many bytes for the transmit buffer."));
    hd_push_rc = 0;
    CHECK(has(run("DUMP"), "Nothing to dump"));
    CHECK(has(run("CLEAR"), ""));
}

/* The short and the full view, STATUS, WIFI JOIN, REMOTE, SETUP (Ronny, 2026-12-21). */
static void views_and_status(void)
{
    fresh();
    cli_set_advanced(false);

    /* HELP: the short list by default, every command with ALL, and after ADVANCED ON. */
    std::string h = run("HELP");
    CHECK(has(h, "  STATUS    Health on one screen"));
    CHECK(has(h, "  SETUP     Join a WiFi network"));
    CHECK(has(h, "HELP ALL"));
    CHECK(has(h, "First time: SETUP, then STATUS."));
    CHECK(!has(h, "RXDMA"));
    CHECK(!has(h, "PACKETGEN"));
    h = run("HELP ALL");
    CHECK(has(h, "RXDMA") && has(h, "PACKETGEN") && has(h, "  STATUS "));
    CHECK(has(h, "\r\nFrames and bench tools\r\n"));            /* the group headings */
    CHECK(has(h, "\r\nWiFi and remote link\r\n"));
    CHECK(has(run("ADVANCED ON"), "View: full"));
    CHECK(cli_advanced());
    CHECK(has(run("HELP"), "RXDMA"));
    CHECK(has(run("ADVANCED OFF"), "View: short"));
    CHECK(!cli_advanced());
    CHECK(has(run("ADVANCED MAYBE"), "ADVANCED ON or ADVANCED OFF"));
    /* A command off the short list still works in the short view. */
    CHECK(has(run("CLOCK"), "Transmit clock"));

    /* STATUS, nothing happened yet: no frames, WiFi off, remote off. */
    fresh();
    std::string s = run("STATUS");
    CHECK(has(s, "Line     WAIT"));
    CHECK(has(s, "WiFi     off"));
    CHECK(has(s, "Remote   off"));
    CHECK(has(s, "Board    OK"));
    CHECK(has(s, "Healthy."));

    /* Frames seen, nothing bad: Line is OK. */
    g_received_stats.total_frames = g_received_stats.ok_frames = 12;
    g_sent_stats.total_frames = g_sent_stats.ok_frames = 3;
    s = run("STATUS");
    CHECK(has(s, "Line     OK"));
    CHECK(has(s, "12 frames in, 3 out, 0 bad"));

    /* A bad frame is a PROBLEM and the last line names it. */
    g_received_stats.bad_frames = 2;
    s = run("STATUS");
    CHECK(has(s, "Line     PROBLEM"));
    CHECK(has(s, "Look at: Line - 2 bad frames in"));
    g_received_stats.bad_frames = 0;

    /* A receive error counter alone is a PROBLEM too. */
    hd_rx_stats.dma_errors = 1;
    CHECK(has(run("STATUS"), "1 receive errors"));
    hd_rx_stats.dma_errors = 0;

    /* The clock stopped on purpose is off, not a fault. */
    run("CLOCK OFF");
    s = run("STATUS");
    CHECK(has(s, "Line     off"));
    CHECK(has(s, "Healthy."));
    run("CLOCK ON");

    /* WiFi on without a name is a PROBLEM; with a name and no IP it waits; connected is OK. */
    hd_wifi_summary.wifi_on = true;
    CHECK(has(run("STATUS"), "WiFi     PROBLEM"));
    snprintf(hd_wifi_summary.ssid, sizeof hd_wifi_summary.ssid, "Net");
    CHECK(has(run("STATUS"), "WiFi     WAIT"));
    hd_wifi_summary.wifi_connected = true;
    snprintf(hd_wifi_summary.ip, sizeof hd_wifi_summary.ip, "10.0.0.5");
    hd_wifi_summary.rssi = -61;
    CHECK(has(run("STATUS"), "Net, IP 10.0.0.5, -61 dBm"));

    /* Remote: client dialling, client connected, server listening, frames dropped. */
    hd_wifi_summary.tcp_mode = WIFI_TASK_TCP_CLIENT;
    snprintf(hd_wifi_summary.host, sizeof hd_wifi_summary.host, "pc");
    hd_wifi_summary.port = 10362;
    CHECK(has(run("STATUS"), "Remote   WAIT"));
    CHECK(has(run("STATUS"), "dialling pc:10362"));
    hd_wifi_summary.peer_connected = true;
    hd_wifi_stats.frames_to_peer = 7;
    hd_wifi_stats.frames_from_peer = 5;
    CHECK(has(run("STATUS"), "connected to pc:10362, 7 frames to, 5 from"));
    hd_wifi_summary.tcp_mode = WIFI_TASK_TCP_SERVER;
    hd_wifi_summary.port = 1362;
    hd_wifi_summary.peer_connected = false;
    CHECK(has(run("STATUS"), "listening on port 1362, no peer yet"));
    hd_wifi_stats.dropped_to_peer = 4;
    s = run("STATUS");
    CHECK(has(s, "Remote   PROBLEM"));
    CHECK(has(s, "Look at: Remote - 4 frames dropped"));
}

static void join_remote_setup(void)
{
    fresh();
    /* WIFI JOIN asks the station to try the network and answers at once (BUGS.md B9: it used
     * to wait up to 15 s in this task). It stores nothing and switches nothing itself: the
     * station does both once the network has joined, so what is stored survives a typo. */
    CHECK(has(run("WIFI JOIN"), "WIFI JOIN <name> <password>"));
    CHECK(hd_wifi_calls.empty());
    CHECK_EQ(board_set_wifi_ssid("Old"), 0);
    CHECK_EQ(board_set_wifi_pass("old pw"), 0);
    CHECK(carried_out("WIFI JOIN Home secret pass"));
    std::string r = stub_console_text();
    CHECK(hd_wifi_calls == "try=Home,secret pass;");   /* all after the name, spaces too */
    CHECK(has(r, "Joining \"Home\" ... the result comes within 15 s, and WIFI STATUS shows it."));
    CHECK(has(r, "What is stored now is kept until this network has joined."));
    CHECK(!has(r, "secret"));
    {
        char ssid[BOARD_SSID_SIZE], pass[BOARD_PASS_SIZE];
        CHECK_EQ(board_wifi(ssid, pass), 0);
        CHECK_EQ(strcmp(ssid, "Old"), 0);
        CHECK_EQ(strcmp(pass, "old pw"), 0);
    }
    /* The name is taken as SSID and SETUP take it; no password is an open network. */
    hd_wifi_calls.clear();
    run("WIFI JOIN Open");
    CHECK(hd_wifi_calls == "try=Open,;");
    /* One at a time. */
    hd_wifi_calls.clear();
    hd_wifi_try_rc = -2;
    CHECK(!carried_out("WIFI JOIN Home pw"));
    r = stub_console_text();
    hd_wifi_try_rc = 0;
    CHECK(has(r, "Not started: an earlier WIFI JOIN is still trying."));
    CHECK(hd_wifi_calls.empty());
    /* A password longer than a password may be. */
    CHECK(!carried_out("WIFI JOIN Home 01234567890123456789012345678901234567890123456789012345678901234"));
    CHECK(has(stub_console_text(), "Not joined: the password is at most 64 characters."));

    /* A name longer than a name may be is refused whole: its tail must not become the password. */
    fresh();
    r = run("WIFI JOIN ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFGH pw");
    CHECK(has(r, "Not joined: the name must be 1 to 32 characters."));
    CHECK(hd_wifi_calls.empty());

    /* REMOTE: plain words for the TCP modes. */
    fresh();
    run("REMOTE 192.168.1.180 10362");
    CHECK(has(hd_wifi_calls, "tcp=2,192.168.1.180,10362;"));
    run("REMOTE SERVER 1400");
    CHECK(has(hd_wifi_calls, "tcp=1,,1400;"));
    run("REMOTE OFF");
    CHECK(has(hd_wifi_calls, "tcp=0,"));
    CHECK(has(run("REMOTE"), "wifi-status"));
    /* Remote with WiFi off tells why nothing happens. */
    hd_wifi_summary.tcp_mode = WIFI_TASK_TCP_CLIENT;
    hd_wifi_summary.wifi_on = false;
    CHECK(has(run("REMOTE pc 1"), "WiFi is off"));

    /* SETUP is WIFI SETUP. */
    fresh();
    hd_wifi_setup_ok = false;
    CHECK(has(run("SETUP"), "WIFI SETUP asks questions"));   /* the same answer as WIFI SETUP */
    hd_wifi_setup_ok = true;
    CHECK(!has(run("SETUP"), "asks questions"));
}

/* The table-driven console (Ronny, 2026-12-22): help for every command and sub-command,
 * shortened words, typos, and output that differs for a person and for a program. */
extern bool stub_console_in_reply;

static void help_and_short_forms(void)
{
    fresh();
    cli_set_advanced(false);

    /* HELP <command>, <command> ? and ? <command> give the same text. */
    std::string w = run("HELP WIFI");
    CHECK(has(w, "WIFI\r\n  The WiFi network"));
    CHECK(has(w, "  WIFI JOIN <name> <password>  Try a network; stored and switched on once it has joined"));
    CHECK(has(w, "  WIFI CLEAR "));
    CHECK(has(w, "Example: WIFI JOIN HomeNet my-password"));
    CHECK(run("WIFI ?") == w);
    CHECK(run("? WIFI") == w);
    CHECK(hd_wifi_calls.empty());                       /* asking ran nothing */
    CHECK(has(run("WIFI JOIN ?"), "WIFI JOIN <name> <password>\r\n"));
    CHECK(hd_wifi_calls.empty());
    CHECK(has(run("HELP TCP"), "  TCP CLIENT <host> <port>  Dial out"));
    CHECK(has(run("REMOTE ?"), "Example: REMOTE 192.168.1.180 10362"));
    CHECK(has(run("STAT ?"), "  STAT RAW "));
    CHECK(has(run("?"), "HDLCGW - the commands you need"));
    /* Every row of the table has help: ask each command of HELP ALL for it. */
    CHECK(has(run("HELP RXDMA"), "RXDMA\r\n  Dump the receive DMA ring"));
    CHECK(has(run("HELP ."), ". [count]\r\n"));
    CHECK(has(run("F ?"), "Example: F 01 3F 00 64"));
    CHECK_EQ(hd_sent_count, 0);                         /* F ? sent no frame */

    /* Shortened words; an unclear one is listed; a typo gets the closest name. */
    CHECK(has(run("STATU"), "Healthy."));
    CHECK(has(run("ADV"), "View: short"));
    CHECK(has(run("wifi stat"), "wifi-status"));
    std::string r = run("ST");
    CHECK(has(r, "'ST' fits more than one: STATUS, STAT."));
    CHECK(has(run("STATSU"), "Did you mean STATUS?"));
    CHECK(has(run("WIFI JION a b"), "Did you mean WIFI JOIN?"));
    CHECK(hd_wifi_calls.empty());

    /* What cannot be undone is not run from a short form. */
    CHECK(has(run("WIFI CLE"), "Type CLEAR in full"));
    CHECK(has(run("DOWN"), "Type DOWNLOAD in full"));
    CHECK(hd_wifi_calls.empty());

    /* A password may be a question mark; a host may be called "of". */
    CHECK(has(run("WIFI PASS ?"), "Password stored"));
    run("REMOTE of 1362");
    CHECK(has(hd_wifi_calls, "tcp=2,of,1362;"));
}

static void person_and_program(void)
{
    fresh();
    cli_set_advanced(false);
    stub_console_in_reply = false;
    g_sent_stats.total_frames = g_sent_stats.ok_frames = 3;
    hd_rx_stats.bytes = 4711;

    /* A person, short view: the frame counts and where the rest is. */
    std::string s = run("STAT");
    CHECK(has(s, "Frames          total       ok      bad        bytes"));
    CHECK(has(s, "  sent              3        3        0"));
    CHECK(has(s, "More: STAT LINE"));
    CHECK(!has(s, "Bytes received"));
    /* One group. */
    s = run("STAT LINE");
    CHECK(has(s, "Line\r\n  Transmit clock"));
    CHECK(has(s, "  Bytes received               4711\r\n"));
    CHECK(!has(s, "Frames dropped to the PC"));
    CHECK(has(run("STAT USB"), "  Frames dropped to the PC "));
    CHECK(has(run("STAT TCP"), "  Frames to the peer "));
    CHECK(has(run("STAT MEM"), "  Internal heap "));
    /* The full view: STAT alone prints every group. */
    run("ADVANCED ON");
    s = run("STAT");
    CHECK(has(s, "Bytes received") && has(s, "TCP (remote link)") && has(s, "Memory\r\n"));
    CHECK(run("STAT ALL") == s);
    run("ADVANCED OFF");

    /* The long-standing text: STAT RAW for a person, and ALWAYS for a program. */
    std::string raw = run("STAT RAW");
    CHECK(has(raw, "HDLC frames   Total#   OK    BAD     BYTES"));
    CHECK(has(raw, "Line RX: 4711 bytes, "));
    CHECK(has(raw, "Control frames: "));
    stub_console_in_reply = true;
    CHECK(run("STAT") == raw);
    run("ADVANCED ON");
    CHECK(run("STAT") == raw);                           /* whatever the view */
    run("ADVANCED OFF");
    stub_console_in_reply = false;

    /* A program cannot enter the mode where every key is a frame, by any spelling. */
    stub_console_in_reply = true;
    CHECK(has(run("PACKETG"), "PACKETGEN is not available through a control frame"));
    CHECK(g_console_mode != CONSOLE_PACKET_GEN);
    stub_console_in_reply = false;

    /* INFO: short for a person in the short view, everything in the full view and for a program. */
    std::string i = run("INFO");
    CHECK(has(i, "Build: ") && has(i, "Free Heap: "));
    CHECK(!has(i, "FreeRTOS version") && !has(i, "wifi-status"));
    CHECK(has(i, "ADVANCED ON adds"));
    stub_console_in_reply = true;
    i = run("INFO");
    CHECK(has(i, "FreeRTOS version") && has(i, "Minimum Ever Free Heap") && has(i, "wifi-status"));
    stub_console_in_reply = false;
    run("ADVANCED ON");
    CHECK(has(run("INFO"), "FreeRTOS version"));

    /* STATUS in the full view: a second line of counters under each row. */
    s = run("STATUS");
    CHECK(has(s, "Line     WAIT"));
    CHECK(has(s, "\r\n                  in 4711 bytes, out "));
    CHECK(has(s, "DMA memory "));
    /* A count of one reads "1 time", every other count "times". */
    wifi_task_summary keep = hd_wifi_summary;
    hd_wifi_summary.wifi_on = true;
    snprintf(hd_wifi_summary.ssid, sizeof hd_wifi_summary.ssid, "Net");
    hd_wifi_summary.tcp_mode = WIFI_TASK_TCP_SERVER;
    hd_wifi_stats.wifi_connects = 1;
    hd_wifi_stats.send_full = 1;
    s = run("STATUS");
    CHECK(has(s, "joined 1 time since the start"));
    CHECK(has(s, "socket full 1 time, "));
    CHECK(has(run("STAT TCP"), "  Socket full                  1 time\r\n"));
    hd_wifi_stats.wifi_connects = 2;
    hd_wifi_stats.send_full = 0;
    s = run("STATUS");
    CHECK(has(s, "joined 2 times since the start"));
    CHECK(has(s, "socket full 0 times, "));
    hd_wifi_stats.wifi_connects = 0;
    hd_wifi_summary = keep;
    run("ADVANCED OFF");
    CHECK(!has(run("STATUS"), "in 4711 bytes"));
}

/* UPDATE: the rows both firmwares share (common/update.h), found from HDLCGW's table. What
 * they do is tested in test_update.cpp; here no web server answers. */
static void update_rows(void)
{
    CHECK(has(run("UPDATE"), "UPDATE CHECK asks GitHub for the newest release. UPDATE GET fetches XMSGGW into slot 2."));
    std::string h = run("UPDATE ?");
    CHECK(has(h, "CHECK") && has(h, "GET"));
    CHECK(has(run("HELP UPDATE"), "FIRMWARE SWITCH then starts it."));
    WiFi.status_value = 0;
    CHECK(has(run("UPDATE CHECK"), "WiFi is not joined (WIFI SETUP); GitHub cannot be reached."));
    CHECK(has(run("upd get"), "WiFi is not joined"));
    CHECK(has(run("UPDATE NOW"), "UPDATE has no 'NOW'."));
}


/* What a STATE control frame is answered with: the keys both firmwares send, then HDLCGW's
 * own, each on a line of its own. The text is compared whole, so a key that moves, changes
 * its name or its words shows here. */
static void the_state_text(void)
{
    char text[512];
    size_t n;

    /* A board just started: WiFi off, no TCP link. Nothing set is an empty value. */
    fresh();
    hd_wifi_summary.wifi_state = HOST_WIFI_OFF;
    hd_wifi_summary.hostname = "hdlcgw";
    snprintf(hd_wifi_summary.ip, sizeof hd_wifi_summary.ip, "none");   /* as the WiFi task gives it */
    hd_rate = 38400;
    g_console_out_log_level = 0;
    n = commands_state_text(text, sizeof text);
    CHECK(std::string(text, n) ==
          "wifi=off\nssid=\nwifi_state=off\nip=\nrssi=0\nhostname=hdlcgw\nbaud=38400\nlog=0\n"
          "wifi_reason=0\ntcp=off\ntcp_port=0\ntcp_host=\ntcp_listening=no\ntcp_connected=no\n"
          "tcp_peer=\nmirror=off\nwireless=off\n");

    /* Joined, a server with a peer on, mirror and wireless on. */
    hd_wifi_summary.wifi_on = true;
    hd_wifi_summary.wifi_connected = true;
    snprintf(hd_wifi_summary.ssid, sizeof hd_wifi_summary.ssid, "Home net=5G");
    hd_wifi_summary.wifi_state = HOST_WIFI_CONNECTED;
    snprintf(hd_wifi_summary.ip, sizeof hd_wifi_summary.ip, "192.168.1.40");
    hd_wifi_summary.rssi = -61;
    hd_wifi_summary.reason = 201;
    hd_wifi_summary.tcp_mode = WIFI_TASK_TCP_SERVER;
    hd_wifi_summary.port = 10364;
    hd_wifi_summary.listening = true;
    hd_wifi_summary.peer_connected = true;
    snprintf(hd_wifi_summary.peer, sizeof hd_wifi_summary.peer, "192.168.1.7");
    hd_wifi_summary.mirror = true;
    hd_wifi_summary.wireless = true;
    hd_rate = 307200;
    g_console_out_log_level = 4;
    n = commands_state_text(text, sizeof text);
    CHECK(std::string(text, n) ==
          "wifi=on\nssid=Home net=5G\nwifi_state=connected\nip=192.168.1.40\nrssi=-61\n"
          "hostname=hdlcgw\nbaud=307200\nlog=4\n"
          "wifi_reason=201\ntcp=server\ntcp_port=10364\ntcp_host=\ntcp_listening=yes\n"
          "tcp_connected=yes\ntcp_peer=192.168.1.7\nmirror=on\nwireless=on\n");

    /* A client that is still dialling: the host it dials, no peer, and it does not listen
     * (a flag left from a server mode before must not show). */
    hd_wifi_summary.tcp_mode = WIFI_TASK_TCP_CLIENT;
    snprintf(hd_wifi_summary.host, sizeof hd_wifi_summary.host, "d100.local");
    hd_wifi_summary.peer_connected = false;
    hd_wifi_summary.mirror = false;
    n = commands_state_text(text, sizeof text);
    std::string t(text, n);
    CHECK(has(t, "\ntcp=client\ntcp_port=10364\ntcp_host=d100.local\ntcp_listening=no\n"
                 "tcp_connected=no\ntcp_peer=\nmirror=off\nwireless=on\n"));

    /* WiFi on but not joined: an address or a signal left in the snapshot is not shown. */
    hd_wifi_summary.wifi_connected = false;
    hd_wifi_summary.wifi_state = HOST_WIFI_CONNECTING;
    n = commands_state_text(text, sizeof text);
    t = std::string(text, n);
    CHECK(has(t, "wifi=on\nssid=Home net=5G\nwifi_state=connecting\nip=\nrssi=0\n"));

    /* Little room: whole lines only. */
    memset(text, '#', sizeof text);
    n = commands_state_text(text, 10);
    CHECK(std::string(text, n) == "wifi=on\n");
    CHECK_EQ(text[10], '#');

    g_console_out_log_level = 3;   /* as the stand-ins start */
    fresh();
}

/* Whether a line was carried out, for every row of the command table and every sub-command
 * row: at least one line that is carried out, and one line for each way the handler refuses.
 * The answer is what a COMMAND control frame's reply carries as its ERROR flag. Not in the
 * table, because nothing here can make it happen: no memory for TASK's list or BLINK's timer,
 * and a core setting that cannot be stored. */
static void outcome_of_every_command(void)
{
    /* What the stand-ins are set to before the line runs. */
    enum
    {
        PLAIN,           /* a board just started: WiFi off, nothing received */
        STORE_REFUSED,   /* the WiFi task refuses what it is asked to store */
        PASS_REFUSED,    /* the WiFi task refuses the password only */
        PUSH_REFUSED,    /* the transmit buffer takes nothing */
        JOIN_RUNNING,    /* the station is still trying an earlier WIFI JOIN */
        NO_CONSOLE,      /* the text console is not open: nobody can answer SETUP's questions */
        PROGRAM,         /* the line came in a COMMAND control frame */
        WIFI_UP,         /* WiFi is joined */
        NO_TASK_MEMORY,  /* WiFi is joined, but a new task cannot be made */
        SLOT_EMPTY,      /* the other firmware slot holds nothing */
        BOOT_REFUSED,    /* the chip does not take the choice of the other slot */
        RECEIVED,        /* a frame, a bad frame and a byte have come from the line */
        SCAN_FAILS,      /* the WiFi radio does not do the scan */
        NO_STORE         /* the settings store takes no write */
    };
    static const struct
    {
        const char *line;
        bool carried_out;
        int with;
    } CASES[] = {
        /* The engine's own answers. */
        { "NOSUCH", false, PLAIN }, { "HELP", true, PLAIN }, { "", true, PLAIN }, { "BAUD ?", true, PLAIN },
        /* Start here */
        { "SETUP", true, PLAIN }, { "SETUP", false, NO_CONSOLE },
        { "STATUS", true, PLAIN },
        { "HELP ALL", true, PLAIN },
        { "ADVANCED", true, PLAIN }, { "ADVANCED ON", true, PLAIN }, { "ADVANCED OFF", true, PLAIN },
        { "ADVANCED MAYBE", false, PLAIN },
        { "EXIT", true, PLAIN },
        /* WIFI and its sub-commands */
        { "WIFI", true, PLAIN },
        { "WIFI JOIN Home pw", true, PLAIN },
        { "WIFI JOIN", false, PLAIN },                                         /* no name */
        { "WIFI JOIN ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFGH pw", false, PLAIN },    /* the name is too long */
        { "WIFI JOIN Home pw", false, JOIN_RUNNING },                          /* one at a time */
        { "WIFI JOIN Home 01234567890123456789012345678901234567890123456789012345678901234", false, PLAIN },
        { "WIFI SETUP", true, PLAIN }, { "WIFI SETUP", false, NO_CONSOLE },
        { "WIFI SCAN", true, PLAIN }, { "WIFI STATUS", true, PLAIN }, { "WIFI ON", true, PLAIN },
        { "WIFI OFF", true, PLAIN }, { "WIFI CONNECT", true, PLAIN }, { "WIFI SHOW", true, PLAIN },
        { "WIFI SSID Home", true, PLAIN }, { "WIFI SSID Home", false, STORE_REFUSED },
        { "WIFI PASS secret", true, PLAIN }, { "WIFI PASS secret", false, STORE_REFUSED },
        { "WIFI CLEAR", true, PLAIN },
        { "WIFI BOGUS", false, PLAIN },
        /* REMOTE and its sub-commands */
        { "REMOTE", true, PLAIN }, { "REMOTE pc 1362", true, PLAIN },
        { "REMOTE pc", false, PLAIN }, { "REMOTE pc 0", false, PLAIN }, { "REMOTE pc 1362", false, STORE_REFUSED },
        { "REMOTE SERVER", true, PLAIN }, { "REMOTE SERVER 2000", true, PLAIN }, { "REMOTE SERVER 0", false, PLAIN },
        { "REMOTE OFF", true, PLAIN },
        /* TCP and its sub-commands */
        { "TCP", true, PLAIN },
        { "TCP SERVER", true, PLAIN }, { "TCP SERVER 2000", true, PLAIN }, { "TCP SERVER x", false, PLAIN },
        { "TCP SERVER 65536", false, PLAIN },
        { "TCP CLIENT pc 1362", true, PLAIN }, { "TCP CLIENT", false, PLAIN }, { "TCP CLIENT pc 70000", false, PLAIN },
        { "TCP CLIENT pc 1362", false, STORE_REFUSED },
        { "TCP OFF", true, PLAIN }, { "TCP DEBUG", true, PLAIN },
        { "TCP WHAT", false, PLAIN },
        { "MIRROR", true, PLAIN }, { "MIRROR ON", true, PLAIN }, { "MIRROR OFF", true, PLAIN }, { "MIRROR x", false, PLAIN },
        { "WIRELESS", true, PLAIN }, { "WIRELESS ON", true, PLAIN }, { "WIRELESS ON FORCE", true, PLAIN },
        { "WIRELESS OFF", true, PLAIN }, { "WIRELESS 1", false, PLAIN },
        /* Line */
        { "BAUD", true, PLAIN }, { "BAUD 307200", true, PLAIN }, { "BAUD MAX", true, PLAIN }, { "BAUD DEFAULT", true, PLAIN },
        { "BAUD HELP", true, PLAIN },
        { "BAUD 12x", false, PLAIN }, { "BAUD 9599", false, PLAIN },
        { "CLOCK", true, PLAIN }, { "CLOCK OFF", true, PLAIN }, { "CLOCK ON", true, PLAIN }, { "CLOCK MAYBE", false, PLAIN },
        { "LOOPBACK", true, PLAIN }, { "LOOPBACK ON", true, PLAIN }, { "LOOPBACK OFF", true, PLAIN },
        { "LOOPBACK MAYBE", false, PLAIN },
        { "STAT", true, PLAIN }, { "STAT", true, PROGRAM }, { "STAT LINE", true, PLAIN }, { "STAT USB", true, PLAIN },
        { "STAT TCP", true, PLAIN }, { "STAT MEM", true, PLAIN }, { "STAT ALL", true, PLAIN }, { "STAT RAW", true, PLAIN },
        { "STAT NOPE", false, PLAIN },
        { "INSPECT", true, RECEIVED }, { "INSPECT BAD", true, RECEIVED }, { "INSPECT BAD 0", true, RECEIVED },
        { "INSPECT", true, PLAIN }, { "INSPECT BAD", true, PLAIN },        /* nothing to show yet is an answer */
        { "INSPECT BAD 4", false, PLAIN }, { "INSPECT BAD x", false, PLAIN },
        { "DEBUG", true, PLAIN },
        { "DEBUG HDLC ON", true, PLAIN }, { "DEBUG HDLC OFF", true, PLAIN }, { "DEBUG HDLC", false, PLAIN },
        { "DEBUG HDLC MAYBE", false, PLAIN },
        { "DEBUG ECHO ON", true, PLAIN }, { "DEBUG ECHO OFF", true, PLAIN }, { "DEBUG ECHO", false, PLAIN },
        { "DEBUG ECHO MAYBE", false, PLAIN },
        { "DEBUG FOO ON", false, PLAIN },
        { "LOG", true, PLAIN }, { "LOG 3", true, PLAIN }, { "LOG 6", false, PLAIN }, { "LOG x", false, PLAIN },
        /* Frames and bench tools */
        { "F", true, PLAIN }, { "F 01 3F 00 64", true, PLAIN }, { "F zz", false, PLAIN },
        { "SEND 01 02", true, PLAIN }, { "SEND", false, PLAIN }, { "SEND zz", false, PLAIN },
        { "SEND 01", false, PUSH_REFUSED },
        { ".", true, PLAIN }, { ". 5", true, PLAIN }, { ". 0", false, PLAIN }, { ". 300", false, PLAIN },
        { ". x", false, PLAIN },
        { "DECODE 01 3F", true, PLAIN }, { "DECODE", false, PLAIN }, { "DECODE zz", false, PLAIN },
        { "DUMP", true, RECEIVED }, { "DUMP", true, PLAIN },                /* nothing to dump is an answer */
        { "CLEAR", true, PLAIN },
        { "PACKETGEN", true, PLAIN }, { "PACKETGEN", false, PROGRAM },
        { "RXDMA", true, PLAIN },
        { "TASK", true, PLAIN },
        /* Board */
        { "INFO", true, PLAIN }, { "INFO", true, PROGRAM },
        { "TZ", true, PLAIN }, { "TZ UTC0", true, PLAIN }, { "TZ DEFAULT", true, PLAIN },
        { "TZ ZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZ", false, PLAIN },
        { "RESET", true, PLAIN },
        { "DOWNLOAD", true, PLAIN },
        { "FIRMWARE", true, PLAIN }, { "FIRMWARE SWITCH", true, PLAIN }, { "FIRMWARE NOW", false, PLAIN },
        { "FIRMWARE SWITCH", false, SLOT_EMPTY }, { "FIRMWARE SWITCH", false, BOOT_REFUSED },
        { "UPDATE", true, PLAIN },
        /* Refusals that come from under the command. */
        { "WIFI SCAN", false, SCAN_FAILS },
        { "BAUD 307200", false, NO_STORE },        /* the clock runs at it, but it is not stored */
        { "CORES LINE1", false, NO_STORE },
        { "TZ UTC0", false, NO_STORE },
        { "UPDATE CHECK", true, WIFI_UP }, { "UPDATE CHECK", false, PLAIN }, { "UPDATE CHECK", false, NO_TASK_MEMORY },
        { "UPDATE GET", true, WIFI_UP }, { "UPDATE GET", false, PLAIN }, { "UPDATE GET", false, NO_TASK_MEMORY },
        { "UPDATE NOW", false, PLAIN },
        { "CORES", true, PLAIN }, { "CORES LINE1", true, PLAIN }, { "CORES DEFAULT", true, PLAIN },
        { "CORES BOTH", false, PLAIN },
        { "BLINK", true, PLAIN }, { "BLINK FAST", true, PLAIN }, { "BLINK ON", true, PLAIN }, { "BLINK OFF", true, PLAIN },
        { "BLINK MAYBE", false, PLAIN },
    };
    uint8_t log_level = g_console_out_log_level;
    int restarts = ESP.restarts;
    int usb_restart_mode = stub_usb_restart_mode;
    int button = stub_pin_input[BOARD_PIN_BUTTON];

    /* FIRMWARE SWITCH must know which slot this firmware runs from: the board file is started,
     * as the sketch does at power-up, with the button not held. */
    stub_pin_input[BOARD_PIN_BUTTON] = 1;
    stub_ota = StubOta();
    board_start(BOARD_FW_HDLCGW, "test");

    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++)
    {
        fresh();
        cli_set_advanced(false);
        stub_console_in_reply = false;
        hd_wifi_setup_ok = true;
        hd_push_rc = 0;
        WiFi.reset();
        stub_ota = StubOta();
        stub_last_task.fail = false;
        stub_nvs_refuse_writes = false;
        switch (CASES[i].with)
        {
        case SCAN_FAILS:
            WiFi.scan_dies = true;   /* the real scan code runs (common/board.cpp): the radio stops it */
            break;
        case NO_STORE:
            stub_nvs_refuse_writes = true;
            break;
        case STORE_REFUSED:
        case PASS_REFUSED:
            /* The name and the password go to the real store (common/board.cpp) since the
             * WiFi commands are the shared ones: the flash refuses. The TCP settings are
             * still wifi_task's (hd_wifi_rc). */
            stub_nvs_refuse_writes = true;
            hd_wifi_rc = -1;
            break;
        case PUSH_REFUSED:
            hd_push_rc = -1;
            break;
        case JOIN_RUNNING:
            hd_wifi_try_rc = -2;
            break;
        case NO_CONSOLE:
            hd_wifi_setup_ok = false;
            break;
        case PROGRAM:
            stub_console_in_reply = true;
            break;
        case WIFI_UP:
            WiFi.status_value = WL_CONNECTED;
            break;
        case NO_TASK_MEMORY:
            WiFi.status_value = WL_CONNECTED;
            stub_last_task.fail = true;
            break;
        case SLOT_EMPTY:
            stub_ota.has_fw[1] = false;
            break;
        case BOOT_REFUSED:
            stub_ota.set_boot_rc = ESP_FAIL;
            break;
        case RECEIVED:
            hd_last_len = 6;
            memset(hd_last, 0, 6);
            hd_bad_count = 1;
            hd_bad_len[0] = 6;
            memset(hd_bad[0], 0, 6);
            ring_buffer_write(&g_rx_buffer, 0x41);
            break;
        default:
            break;
        }

        int made = stub_last_task.made;
        bool got = carried_out(CASES[i].line);
        if (got != CASES[i].carried_out)
        {
            printf("  line '%s' (case %u, stand-ins %d): carried out=%d, expected %d (%s)\n", CASES[i].line,
                   (unsigned)i, CASES[i].with, (int)got, (int)CASES[i].carried_out, stub_console_text());
        }
        CHECK(got == CASES[i].carried_out);
        if (stub_last_task.made != made)
        {
            stub_last_task.fn(NULL);   /* UPDATE made its task: run it to its end, so none is left running */
        }
    }

    /* Put back what the lines and this test changed. */
    fresh();
    cli_set_advanced(false);
    stub_console_in_reply = false;
    hd_wifi_setup_ok = true;
    hd_push_rc = 0;
    WiFi.reset();
    stub_ota = StubOta();
    stub_last_task.fail = false;
    stub_nvs_refuse_writes = false;
    g_console_out_log_level = log_level;
    ESP.restarts = restarts;
    stub_usb_restart_mode = usb_restart_mode;
    stub_pin_input[BOARD_PIN_BUTTON] = button;
}

int main(void)
{
    printf("[hd_commands]\n");
    the_line_is_split_at_spaces();
    baud();
    tz_and_cores();
    switches();
    wifi_and_tcp();
    send_and_dump();
    views_and_status();
    join_remote_setup();
    help_and_short_forms();
    person_and_program();
    update_rows();
    the_state_text();
    outcome_of_every_command();
    CHECK_EQ(stub_nvs_open_handles(), 0);
    CHECK(stub_heap_guards_ok());
    TEST_DONE();
}
