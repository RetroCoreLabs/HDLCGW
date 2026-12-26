/******************************************************************************
** PC tests of common/wifi_station.cpp: joining the WiFi network and staying  **
** joined, the one copy both firmwares use.                                   **
**                                                                            **
** The network is played by the WiFi stand-in (stubs/board_idf.h): the test   **
** sets what WiFi.status() answers and reads what the station asked the radio **
** to do. The firmware's side (the stored network, the two functions called   **
** on up and down, the events sent to the host) is played here.               **
******************************************************************************/

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#include "Arduino.h"
#include "Preferences.h"
#include "board.h"
#include "board_idf.h"
#include "console_out.h"
#include "host_lines.h"
#include "libhdlc/control_frame.h"
#include "test_util.h"
#include "wifi_station.h"

/* ---- the board and the host, played by the test ---- */
static char s_ssid[BOARD_SSID_SIZE] = "";
static char s_pass[BOARD_PASS_SIZE] = "";
static int s_time_starts = 0, s_protocol_sets = 0;
static std::vector<std::string> s_events;   /* "<code> <text>" */
static std::vector<std::string> s_log;
static std::vector<std::string> s_calls;    /* "up" / "down", with what the name did */

int board_wifi(char *ssid, char *pass)
{
    snprintf(ssid, BOARD_SSID_SIZE, "%s", s_ssid);
    snprintf(pass, BOARD_PASS_SIZE, "%s", s_pass);
    return (s_ssid[0] != '\0') ? 0 : -1;
}
/* Storing a name and a password (WIFI JOIN's trial stores what has joined). */
static int s_store_rc = 0;   /* what storing answers */
static int s_stores = 0;
int board_set_wifi_ssid(const char *ssid)
{
    if (s_store_rc != 0)
    {
        return s_store_rc;
    }
    s_stores++;
    snprintf(s_ssid, sizeof s_ssid, "%s", ssid);
    return 0;
}
int board_set_wifi_pass(const char *pass)
{
    if (s_store_rc != 0)
    {
        return s_store_rc;
    }
    s_stores++;
    snprintf(s_pass, sizeof s_pass, "%s", pass);
    return 0;
}
static std::string s_text;   /* lines of text for a person */
void console_out_println(const char *s) { s_text += s; s_text += "\r\n"; }
void console_out_printf(const char *fmt, ...)
{
    char t[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    s_text += t;
}
void board_wifi_protocol(void) { s_protocol_sets++; }
void board_time_start(void) { s_time_starts++; }

void console_out_event(uint8_t code, const char *text)
{
    s_events.push_back(std::to_string((int)code) + " " + ((text != NULL) ? text : ""));
}
void console_out_log(uint8_t level, const char *fmt, ...)
{
    char t[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    s_log.push_back(std::to_string((int)level) + " " + t);
}

static void fw_up(void) { s_calls.push_back(MDNS.begins > 0 ? "up, name answers" : "up, no name"); }
static void fw_down(void) { s_calls.push_back("down"); }

static const wifi_station_config HD = { "hdlcgw", "hdlcgw", false, fw_up, fw_down };
static const wifi_station_config XM = { "xmsggw", "xmsggw", true, fw_up, fw_down };

static std::string ev(uint8_t code, const char *text) { return std::to_string((int)code) + " " + text; }

/* A board as it comes: nothing stored, radio untouched. */
static void fresh(const char *ssid, const char *pass)
{
    stub_nvs_erase_all();
    WiFi.reset();
    MDNS.reset();
    Network.reset();
    snprintf(s_ssid, sizeof s_ssid, "%s", ssid);
    snprintf(s_pass, sizeof s_pass, "%s", pass);
    s_time_starts = 0;
    s_protocol_sets = 0;
    s_events.clear();
    s_log.clear();
    s_calls.clear();
    s_text.clear();
    s_store_rc = 0;
    s_stores = 0;
}

/* The switch where it was never set: off in HDLCGW (WiFi is an extra there), on in XMSGGW
 * (its users come in over WiFi). Once set it is stored, each firmware in its own settings. */
static void the_switch_and_its_start_value(void)
{
    fresh("Net", "pw");
    wifi_station_init(&HD);
    CHECK(!wifi_station_enabled());
    CHECK(wifi_station_stored());
    CHECK_EQ(WiFi.begins + WiFi.mode_sets + WiFi.disconnects, 0);   /* init leaves the radio alone */
    wifi_station_init(&XM);
    CHECK(wifi_station_enabled());

    /* XMSGGW switched off: stored, and still off after a restart. HDLCGW's is its own. */
    wifi_station_set_enabled(false);
    CHECK(!wifi_station_enabled());
    wifi_station_init(&XM);
    CHECK(!wifi_station_enabled());
    {
        Preferences p;
        CHECK(p.begin("xmsggw", true));
        CHECK_EQ((int)p.getUChar("won", 9), 0);
        p.end();
        CHECK(!p.begin("hdlcgw", true));            /* nothing was ever written there */
    }
    wifi_station_init(&HD);
    CHECK(!wifi_station_enabled());
    wifi_station_set_enabled(true);
    wifi_station_init(&HD);
    CHECK(wifi_station_enabled());

    /* A board with other settings stored but the switch never set (every XMSGGW from before
     * the switch existed): the start value still counts. */
    fresh("Net", "pw");
    {
        Preferences p;
        CHECK(p.begin("xmsggw", false));
        p.putUChar("other", 1);
        p.end();
        CHECK(p.begin("hdlcgw", false));
        p.putUChar("other", 1);
        p.end();
    }
    wifi_station_init(&XM);
    CHECK(wifi_station_enabled());
    wifi_station_init(&HD);
    CHECK(!wifi_station_enabled());

    /* No network stored: said so, whatever the switch. */
    fresh("", "");
    wifi_station_init(&XM);
    CHECK(!wifi_station_stored());
}

/* Switched off, or nothing stored: the radio is never started. */
static void off_or_nothing_stored_leaves_the_radio_alone(void)
{
    fresh("Net", "pw");
    wifi_station_init(&HD);                         /* off */
    for (uint32_t now = 0; now < 60000u; now += 1000u)
    {
        wifi_station_run(now);
    }
    CHECK_EQ(WiFi.begins + WiFi.mode_sets + WiFi.disconnects, 0);
    CHECK(s_events.empty());
    CHECK(strcmp(wifi_station_state(), HOST_WIFI_OFF) == 0);
    CHECK(strcmp(wifi_station_state_name(), "OFF") == 0);

    fresh("", "");
    WiFi.status_value = WL_STOPPED;                 /* what the chip says before the radio starts */
    wifi_station_init(&XM);                         /* on, but no network */
    for (uint32_t now = 0; now < 60000u; now += 1000u)
    {
        wifi_station_run(now);
    }
    CHECK_EQ(WiFi.begins + WiFi.mode_sets + WiFi.disconnects, 0);
    CHECK(s_events.empty());
    CHECK(strcmp(wifi_station_state(), HOST_WIFI_IDLE) == 0);
}

/* Joining: the radio is set up the same way every time, one join is started, and the next
 * comes only after 20 s (a WPA2 join takes 5 to 8 s; starting another tears it down). */
static void joining_and_trying_again(void)
{
    fresh("Home net", "secretpw");
    wifi_station_init(&XM);
    WiFi.status_value = WL_DISCONNECTED;
    wifi_station_run(1000);
    CHECK_EQ(Network.hooks, 1);
    CHECK_EQ(Network.hooked_event, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    CHECK_EQ(WiFi.begins, 1);
    CHECK(strcmp(WiFi.begin_ssid, "Home net") == 0);
    CHECK(strcmp(WiFi.begin_pass, "secretpw") == 0 && !WiFi.begin_open);
    CHECK(strcmp(WiFi.hostname, "xmsggw") == 0);
    CHECK_EQ(WiFi.mode_value, WIFI_STA);
    CHECK(!WiFi.sleep_on);                          /* power save off */
    CHECK(!WiFi.persistent_on);                     /* the driver itself never writes flash */
    CHECK_EQ(s_protocol_sets, 1);
    CHECK(s_events.size() == 1u
          && s_events[0] == ev(CONTROL_FRAME_EVENT_WIFI_CONNECTING, "ssid=\"Home net\" reason=0"));
    CHECK(s_log.size() == 1u && s_log[0] == "3 WiFi: joining Home net");
    CHECK(!s_log.empty() && s_log[0].find("secretpw") == std::string::npos);

    /* The chip says "idle" while a join is under way. */
    WiFi.status_value = WL_IDLE_STATUS;
    CHECK(strcmp(wifi_station_state(), HOST_WIFI_CONNECTING) == 0);
    CHECK(strcmp(wifi_station_state_name(), "CONNECTING") == 0);

    /* Not found. Nothing more until 20 s after the try. */
    WiFi.status_value = WL_NO_SSID_AVAIL;
    Network.disconnected(201);
    for (uint32_t now = 1100u; now < 21000u; now += 100u)
    {
        wifi_station_run(now);
    }
    CHECK_EQ(WiFi.begins, 1);
    CHECK_EQ((int)wifi_station_reason(), 201);
    CHECK(strcmp(wifi_station_state(), HOST_WIFI_NO_SSID) == 0);
    CHECK(strcmp(wifi_station_state_name(), "NO_SSID") == 0);
    wifi_station_run(21000);
    CHECK_EQ(WiFi.begins, 2);
    CHECK(s_events.size() == 2u
          && s_events[1] == ev(CONTROL_FRAME_EVENT_WIFI_CONNECTING, "ssid=\"Home net\" reason=201"));
    CHECK_EQ(Network.hooks, 1);                     /* hooked once */
    CHECK(s_calls.empty());
    CHECK(!wifi_station_up());
    CHECK_EQ((int)wifi_station_connects(), 0);

    /* An open network: no password is given to the radio (an empty one is refused). */
    fresh("Cafe", "");
    wifi_station_init(&XM);
    wifi_station_run(0);
    CHECK(WiFi.begin_open);
}

/* Up: told once to the host and to the firmware, the clock is asked for, the name answers
 * before the firmware lists its services. Down: told once, and joined again by itself. */
static void up_and_down_are_told_once(void)
{
    fresh("Net", "pw");
    wifi_station_init(&XM);
    wifi_station_run(0);
    WiFi.status_value = WL_CONNECTED;
    WiFi.rssi_value = -58;
    wifi_station_run(100);
    wifi_station_run(200);
    wifi_station_run(300);
    CHECK(wifi_station_up());
    CHECK_EQ((int)wifi_station_connects(), 1);
    CHECK(s_events.size() == 2u
          && s_events[1] == ev(CONTROL_FRAME_EVENT_WIFI_UP, "ip=192.168.1.40 rssi=-58"));
    CHECK_EQ(s_time_starts, 1);
    CHECK_EQ(MDNS.begins, 1);
    CHECK(strcmp(MDNS.name, "xmsggw") == 0);
    CHECK(s_calls.size() == 1u && s_calls[0] == "up, name answers");
    CHECK_EQ(WiFi.begins, 1);                       /* no second join while up, also past 20 s */
    wifi_station_run(50000);
    CHECK_EQ(WiFi.begins, 1);
    CHECK(strcmp(wifi_station_state(), HOST_WIFI_CONNECTED) == 0);

    /* The network goes away. */
    WiFi.status_value = WL_CONNECTION_LOST;
    Network.disconnected(200);
    wifi_station_run(50100);
    CHECK(!wifi_station_up());
    CHECK(s_calls.size() == 2u && s_calls[1] == "down");
    /* Down is said first, then the new join (the 20 s since the last try are long past). */
    CHECK(s_events.size() == 4u
          && s_events[2] == ev(CONTROL_FRAME_EVENT_WIFI_DOWN, "LOST")
          && s_events[3] == ev(CONTROL_FRAME_EVENT_WIFI_CONNECTING, "ssid=\"Net\" reason=200"));
    CHECK_EQ((int)wifi_station_reason(), 200);
    size_t downs = 0;
    for (uint32_t now = 50200u; now < 80000u; now += 100u)
    {
        wifi_station_run(now);
    }
    for (size_t i = 0; i < s_events.size(); i++)
    {
        downs += (s_events[i].rfind(std::to_string((int)CONTROL_FRAME_EVENT_WIFI_DOWN) + " ", 0) == 0) ? 1u : 0u;
    }
    CHECK_EQ((int)downs, 1);
    CHECK(s_calls.size() == 2u);
    CHECK(WiFi.begins >= 2);                        /* it tries again by itself */

    /* Back: up again, counted, the name is started again for the new join. */
    WiFi.status_value = WL_CONNECTED;
    wifi_station_run(80000);
    int begins_up = WiFi.begins;

    /* Lost a few seconds after a join was started: down is told in that pass, and the next
     * join waits for its time (20 s after the last one). */
    uint32_t last_try = 80000u - 100u;              /* the loop above tried every pass it could */
    (void)last_try;
    size_t events_before = s_events.size();
    WiFi.status_value = WL_DISCONNECTED;
    wifi_station_run(80100);
    CHECK(!wifi_station_up());
    CHECK(s_calls.size() == 4u && s_calls[3] == "down");
    CHECK(s_events.size() == events_before + 1u
          && s_events.back() == ev(CONTROL_FRAME_EVENT_WIFI_DOWN, "DISCONNECTED"));
    CHECK_EQ(WiFi.begins, begins_up);
    WiFi.status_value = WL_CONNECTED;
    wifi_station_run(80200);
    CHECK(wifi_station_up());
    CHECK_EQ((int)wifi_station_connects(), 3);
    CHECK_EQ(MDNS.begins, 3);
    CHECK(s_calls.size() == 5u && s_calls[2] == "up, name answers" && s_calls[4] == "up, name answers");
    CHECK_EQ(s_time_starts, 3);
}

/* The switch while running: off takes the radio down and says so once; on joins again. */
static void switching_off_and_on_while_joined(void)
{
    fresh("Net", "pw");
    wifi_station_init(&XM);
    wifi_station_run(0);
    WiFi.status_value = WL_CONNECTED;
    wifi_station_run(100);
    s_events.clear();
    s_calls.clear();

    wifi_station_set_enabled(false);
    wifi_station_run(200);
    wifi_station_run(300);
    CHECK_EQ(WiFi.radio_offs, 1);
    CHECK_EQ(WiFi.mode_value, WIFI_OFF);
    CHECK(s_events.size() == 1u && s_events[0] == ev(CONTROL_FRAME_EVENT_WIFI_DOWN, "wifi off"));
    CHECK(s_calls.size() == 1u && s_calls[0] == "down");
    CHECK(!wifi_station_up());
    CHECK(strcmp(wifi_station_state(), HOST_WIFI_OFF) == 0);
    int begins = WiFi.begins;
    wifi_station_run(90000);
    CHECK_EQ(WiFi.begins, begins);                  /* off stays off */

    WiFi.status_value = WL_DISCONNECTED;            /* the radio is down */
    wifi_station_set_enabled(true);
    wifi_station_run(90100);
    CHECK_EQ(WiFi.begins, begins + 1);              /* at once, not after 20 s */
    CHECK_EQ(WiFi.mode_value, WIFI_STA);
}

/* New settings: the network joined now is left (said once), the stored name and password
 * are read again and joined with at once. */
static void new_settings_are_joined_at_once(void)
{
    fresh("Old", "oldpw");
    wifi_station_init(&HD);
    wifi_station_set_enabled(true);
    wifi_station_run(0);
    WiFi.status_value = WL_CONNECTED;
    wifi_station_run(100);
    CHECK(wifi_station_up());
    s_events.clear();
    s_calls.clear();

    snprintf(s_ssid, sizeof s_ssid, "New");
    snprintf(s_pass, sizeof s_pass, "newpw");
    wifi_station_reconnect();
    wifi_station_run(200);                          /* the chip still says "connected" to Old */
    CHECK_EQ(WiFi.begins, 2);
    CHECK(strcmp(WiFi.begin_ssid, "New") == 0 && strcmp(WiFi.begin_pass, "newpw") == 0);
    CHECK(strcmp(WiFi.hostname, "hdlcgw") == 0);
    CHECK(!wifi_station_up());
    CHECK(s_calls.size() == 1u && s_calls[0] == "down");
    CHECK(s_events.size() == 2u
          && s_events[0] == ev(CONTROL_FRAME_EVENT_WIFI_DOWN, "settings changed")
          && s_events[1] == ev(CONTROL_FRAME_EVENT_WIFI_CONNECTING, "ssid=\"New\" reason=0"));

    /* The stored network was removed (WIFI CLEAR): the radio goes down. */
    WiFi.status_value = WL_CONNECTED;
    wifi_station_run(300);
    CHECK(wifi_station_up());
    s_ssid[0] = '\0';
    s_pass[0] = '\0';
    int begins = WiFi.begins;
    wifi_station_reconnect();
    wifi_station_run(400);
    wifi_station_run(500);
    CHECK(!wifi_station_stored());
    CHECK(!wifi_station_up());
    CHECK_EQ(WiFi.begins, begins);
    CHECK_EQ(WiFi.mode_value, WIFI_OFF);
}

static bool has(const std::string &text, const char *part) { return text.find(part) != std::string::npos; }

/* WIFI JOIN's trial: another network is tried while the stored one is kept. It is stored and
 * the switch set on only once it has joined; when it does not join in 15 s the stored network
 * is joined again. Nothing waits: every call of the pass returns at once. */
static void a_network_is_tried_before_it_is_stored(void)
{
    /* Joined on the stored network. */
    fresh("Old", "old pw");
    wifi_station_init(&XM);
    wifi_station_run(0);
    WiFi.status_value = WL_CONNECTED;
    wifi_station_run(100);
    CHECK(wifi_station_up());
    CHECK(!wifi_station_trying());
    char shown[BOARD_SSID_SIZE] = "?";
    CHECK_EQ(wifi_station_network(shown, sizeof shown), 0);      /* no trial: the stored name */
    CHECK_EQ(strcmp(shown, "Old"), 0);
    s_events.clear();
    s_calls.clear();
    int begins = WiFi.begins;

    /* What cannot be a name or a password is refused, and nothing happens. */
    CHECK_EQ(wifi_station_try("", "pw"), -1);
    CHECK_EQ(wifi_station_try("ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFGH", "pw"), -1);
    CHECK_EQ(wifi_station_try("New", "01234567890123456789012345678901234567890123456789012345678901234"), -1);
    CHECK(!wifi_station_trying());

    CHECK_EQ(wifi_station_try("New", "new pw"), 0);
    CHECK(wifi_station_trying());
    CHECK_EQ(wifi_station_try("Other", "x"), -2);                /* one at a time */
    CHECK_EQ(wifi_station_network(shown, sizeof shown), 0);      /* the trial's name from now on */
    CHECK_EQ(strcmp(shown, "New"), 0);
    CHECK_EQ(WiFi.begins, begins);                               /* the asking does nothing itself */

    /* First the network it is on is left, and said so. */
    int leaves = WiFi.disconnects;
    wifi_station_run(1000);
    CHECK_EQ(WiFi.disconnects, leaves + 1);
    CHECK_EQ(WiFi.radio_offs, 0);                                /* left, the radio stays on */
    CHECK(!wifi_station_up());
    CHECK(s_events.size() == 1u && s_events[0] == ev(CONTROL_FRAME_EVENT_WIFI_DOWN, "joining another network"));
    CHECK(s_calls.size() == 1u && s_calls[0] == "down");
    CHECK_EQ(WiFi.begins, begins);
    /* The radio still says "joined" (the old network): that must not count as the new one. */
    wifi_station_run(1100);
    wifi_station_run(1200);
    CHECK_EQ(WiFi.begins, begins);
    CHECK_EQ(s_stores, 0);
    WiFi.status_value = WL_DISCONNECTED;
    wifi_station_run(1300);
    CHECK_EQ(WiFi.begins, begins + 1);
    CHECK_EQ(strcmp(WiFi.begin_ssid, "New"), 0);
    CHECK_EQ(strcmp(WiFi.begin_pass, "new pw"), 0);
    CHECK(s_events.back() == ev(CONTROL_FRAME_EVENT_WIFI_CONNECTING, "ssid=\"New\" reason=0"));
    /* Not joined yet: nothing stored, and the ordinary retry stays out of it. */
    wifi_station_run(9000);
    CHECK(wifi_station_trying());
    CHECK_EQ(WiFi.begins, begins + 1);
    CHECK_EQ(s_stores, 0);
    CHECK_EQ(strcmp(s_ssid, "Old"), 0);
    CHECK(s_text.empty());

    /* It joins: now it is stored, and the network is reported up as any join is. */
    WiFi.status_value = WL_CONNECTED;
    WiFi.rssi_value = -47;
    wifi_station_run(9500);
    CHECK(!wifi_station_trying());
    CHECK_EQ(strcmp(s_ssid, "New"), 0);
    CHECK_EQ(strcmp(s_pass, "new pw"), 0);
    CHECK(wifi_station_up());
    CHECK(wifi_station_enabled());
    CHECK(has(s_text, "WIFI JOIN: joined \"New\", IP "));
    CHECK(has(s_text, "signal -47 dBm. Stored: it joins again after every reset."));
    CHECK(!has(s_text, "new pw"));
    CHECK(s_events.back().rfind(std::to_string((int)CONTROL_FRAME_EVENT_WIFI_UP) + " ip=", 0) == 0);
    CHECK(s_calls.back().rfind("up", 0) == 0);
    /* And it stays on it: a drop is retried with the new name. */
    WiFi.status_value = WL_DISCONNECTED;
    wifi_station_run(10000);
    wifi_station_run(10000 + WIFI_STATION_RETRY_MS);
    CHECK_EQ(strcmp(WiFi.begin_ssid, "New"), 0);

    /* A network that does not join: nothing is stored, the stored one is joined again. */
    fresh("Old", "old pw");
    wifi_station_init(&XM);
    wifi_station_run(0);
    WiFi.status_value = WL_CONNECTED;
    wifi_station_run(100);
    CHECK_EQ(wifi_station_try("Typo", "wrong"), 0);
    wifi_station_run(1000);
    WiFi.status_value = WL_DISCONNECTED;
    wifi_station_run(1100);
    CHECK_EQ(strcmp(WiFi.begin_ssid, "Typo"), 0);
    wifi_station_run(1000 + WIFI_STATION_TRY_MS - 1);
    CHECK(wifi_station_trying());
    s_events.clear();
    begins = WiFi.begins;
    wifi_station_run(1000 + WIFI_STATION_TRY_MS);
    CHECK(!wifi_station_trying());
    CHECK_EQ(wifi_station_network(shown, sizeof shown), 0);      /* the trial is over: stored again */
    CHECK_EQ(strcmp(shown, "Old"), 0);
    CHECK_EQ(s_stores, 0);
    CHECK_EQ(strcmp(s_ssid, "Old"), 0);
    CHECK_EQ(strcmp(s_pass, "old pw"), 0);
    CHECK(s_events.size() >= 1u && s_events[0] == ev(CONTROL_FRAME_EVENT_WIFI_DOWN, "join failed ssid=\"Typo\" reason=0"));
    CHECK(has(s_text, "WIFI JOIN: \"Typo\" not joined after 15 s (reason 0)."));
    CHECK(has(s_text, "2.4 GHz"));
    CHECK(has(s_text, "The stored network \"Old\" is kept and joined again."));
    CHECK(!has(s_text, "wrong"));
    CHECK_EQ(WiFi.begins, begins + 1);                           /* in the same pass */
    CHECK_EQ(strcmp(WiFi.begin_ssid, "Old"), 0);
    CHECK_EQ(strcmp(WiFi.begin_pass, "old pw"), 0);
    WiFi.status_value = WL_CONNECTED;
    wifi_station_run(1000 + WIFI_STATION_TRY_MS + 500);
    CHECK(wifi_station_up());

    /* WiFi was off and nothing stored: a failed trial leaves it off, radio down. */
    fresh("", "");
    wifi_station_init(&HD);
    wifi_station_run(0);
    CHECK(!wifi_station_enabled());
    CHECK_EQ(wifi_station_network(shown, sizeof shown), -1);     /* nothing stored, no trial */
    CHECK_EQ(shown[0], '\0');
    CHECK_EQ(wifi_station_try("Typo", ""), 0);
    CHECK_EQ(wifi_station_network(shown, sizeof shown), 0);
    CHECK_EQ(strcmp(shown, "Typo"), 0);
    wifi_station_run(100);
    wifi_station_run(200);
    CHECK_EQ(strcmp(WiFi.begin_ssid, "Typo"), 0);
    CHECK(WiFi.begin_open);                                      /* no password: an open network */
    int offs = WiFi.radio_offs;
    wifi_station_run(100 + WIFI_STATION_TRY_MS);
    CHECK(!wifi_station_trying());
    CHECK(!wifi_station_enabled());
    CHECK_EQ(WiFi.radio_offs, offs + 1);
    CHECK(has(s_text, "Nothing was stored. WIFI SCAN lists what the board can see."));
    /* Off with a name stored: said as kept, not as joined again. */
    fresh("Old", "old pw");
    wifi_station_init(&HD);
    wifi_station_run(0);
    CHECK_EQ(wifi_station_try("Typo", "x"), 0);
    wifi_station_run(100);
    wifi_station_run(200);
    wifi_station_run(100 + WIFI_STATION_TRY_MS);
    CHECK(has(s_text, "The stored network \"Old\" is kept (WiFi is off)."));
    /* ... and a trial that joins from off turns the switch on. */
    CHECK_EQ(wifi_station_try("New", "pw"), 0);
    wifi_station_run(20000);
    wifi_station_run(20100);
    WiFi.status_value = WL_CONNECTED;
    wifi_station_run(20200);
    CHECK(wifi_station_enabled());
    CHECK(wifi_station_up());
    CHECK_EQ(strcmp(s_ssid, "New"), 0);

    /* Joined, but the store refuses: said, and the network is used until the next reset. */
    fresh("Old", "old pw");
    wifi_station_init(&XM);
    wifi_station_run(0);
    CHECK_EQ(wifi_station_try("New", "pw"), 0);
    wifi_station_run(100);
    wifi_station_run(200);
    s_store_rc = -1;
    WiFi.status_value = WL_CONNECTED;
    wifi_station_run(300);
    CHECK(wifi_station_up());
    CHECK(has(s_text, "It could NOT be stored: after a reset the old network is used."));
    CHECK_EQ(strcmp(s_ssid, "Old"), 0);
}

int main(void)
{
    printf("[wifi_station]\n");
    the_switch_and_its_start_value();
    off_or_nothing_stored_leaves_the_radio_alone();
    joining_and_trying_again();
    up_and_down_are_told_once();
    switching_off_and_on_while_joined();
    new_settings_are_joined_at_once();
    a_network_is_tried_before_it_is_stored();
    TEST_DONE();
}
