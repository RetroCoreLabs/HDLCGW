/* PC test of HDLCGW/commands.cpp, the real file: the command line split (extra spaces), BAUD, TZ,
 * CORES, CLOCK, LOOPBACK, DEBUG, LOG, WIFI, TCP, MIRROR, WIRELESS, SEND. The line driver, the WiFi
 * task and the console task are scripted stand-ins (stubs/hd_stubs.*); board.cpp is the real one. */
#include <string>
#include "commands.h"
#include "board.h"
#include "board_idf.h"
#include "hd_stubs.h"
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
    CHECK(has(run("BAUD 9599"), "Invalid baud rate selection!"));
    CHECK(has(run("BAUD 983001"), "Invalid baud rate selection!"));
    CHECK(has(run("BAUD 0"), "Invalid baud rate selection!"));
    CHECK(has(run("BAUD 12x"), "Invalid baud rate selection!"));
    CHECK(has(run("BAUD -5"), "Invalid baud rate selection!"));
    CHECK(has(run("BAUD 4294967296"), "Invalid"));                /* 2^32 must not wrap into range */
    CHECK(has(run("BAUD 4294976496"), "Invalid"));                /* 2^32 + 9200 would wrap to 9200 */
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
    CHECK(has(run("CLOCK MAYBE"), "Invalid parameter. Use ON or OFF."));
    CHECK(hd_clock_on);
    CHECK(has(run("DEBUG"), "HDLC decoding OFF, ECHO OFF"));
    CHECK(has(run("DEBUG HDLC ON"), "HDLC decoding ON."));
    CHECK(g_hdlc_mode);
    CHECK(has(run("DEBUG  echo   on"), "ECHO ON."));               /* spaces anywhere between the words */
    CHECK(g_echo_enabled);
    CHECK(has(run("DEBUG"), "HDLC decoding ON, ECHO ON"));
    CHECK(has(run("DEBUG HDLC"), "Usage: DEBUG [HDLC|ECHO ON|OFF]"));
    CHECK(has(run("DEBUG HDLC MAYBE"), "Usage: DEBUG"));
    CHECK(has(run("DEBUG FOO ON"), "Usage: DEBUG"));
    CHECK(has(run("DEBUG HDLC ON X"), "HDLC decoding ON."));     /* a third word is not looked at */
    /* A long word is cut, not run past the buffer. */
    CHECK(has(run("DEBUG HDLCHDLCHDLC ON"), "Usage: DEBUG"));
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
    CHECK(has(run("WIFI SSID  HackerCorp"), "SSID stored."));
    CHECK(has(hd_wifi_calls, "ssid=HackerCorp;"));
    CHECK(has(run("WIFI PASS secret"), "Passphrase stored."));
    hd_wifi_rc = -1;
    CHECK(has(run("WIFI SSID x"), "SSID must be 1..32 characters."));
    CHECK(has(run("WIFI PASS x"), "Passphrase is at most 64 characters."));
    hd_wifi_rc = 0;
    hd_wifi_calls.clear();
    CHECK(has(run("WIFI ON"), "WiFi ON"));
    CHECK(has(run("WIFI OFF"), "WiFi OFF"));
    CHECK(has(run("WIFI CONNECT"), "Reconnecting."));
    CHECK(has(run("WIFI CLEAR"), "All WiFi and TCP settings erased"));
    CHECK(has(run("WIFI SCAN"), ""));
    CHECK(has(run("WIFI SHOW"), ""));
    CHECK(hd_wifi_calls == "enable;disable;connect;clear;scan;show;");
    CHECK(has(run("WIFI BOGUS"), "Use WIFI SSID <name>"));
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
    CHECK(has(run("TCP WHAT"), "Use TCP SERVER [port]"));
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

int main(void)
{
    printf("[hd_commands]\n");
    the_line_is_split_at_spaces();
    baud();
    tz_and_cores();
    switches();
    wifi_and_tcp();
    send_and_dump();
    CHECK_EQ(stub_nvs_open_handles(), 0);
    CHECK(stub_heap_guards_ok());
    TEST_DONE();
}
