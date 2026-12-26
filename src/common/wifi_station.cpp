/**************************************************************************
** WIFI_STATION - joining the WiFi network and staying joined            **
**                                                                       **
** See wifi_station.h. One copy for both firmwares.                      **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#include "wifi_station.h"

#include <stdio.h>
#include <string.h>

#include <Arduino.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WiFi.h>

#include "board.h"
#include "console_out.h"
#include "host_lines.h"

#define SWITCH_KEY "won"   /* HDLCGW's key since 2026-11-08; XMSGGW uses the same word */

static const wifi_station_config *g_config = NULL;

static volatile bool g_enabled = false;     /* the switch */
static volatile bool g_reconnect = false;   /* wifi_station_reconnect() asked */
static volatile bool g_stored = false;      /* a network name is stored */
static volatile bool g_up = false;          /* joined, as the last pass saw it */
static volatile bool g_begun = false;       /* a join was started since the radio came on */
static volatile uint8_t g_reason = 0;       /* wifi_err_reason_t of the last disconnect */
static volatile uint32_t g_connects = 0;

/* The owning task's own: nobody else reads these. */
static char g_ssid[BOARD_SSID_SIZE];
static char g_pass[BOARD_PASS_SIZE];
static bool g_event_hooked = false;
static bool g_name_answers = false;         /* mDNS started for this join */
static bool g_radio_on = false;             /* the radio was started and not switched off since */
static uint32_t g_next_try = 0;

/* WIFI JOIN's trial (wifi_station_try): another network is tried while the stored one is
 * kept, and stored only once it has joined. The asking task writes the name and password
 * and then sets TRY_ASKED; from there on they are the owning task's. */
#define TRY_NONE    0u   /* no trial */
#define TRY_ASKED   1u   /* asked for, not looked at yet */
#define TRY_LEAVING 2u   /* waiting for the radio to have left the network it was on */
#define TRY_JOINING 3u   /* the join with the new name is running */
static volatile uint8_t g_try = TRY_NONE;
static char g_try_ssid[BOARD_SSID_SIZE];
static char g_try_pass[BOARD_PASS_SIZE];
static uint32_t g_try_until = 0;

/**
 * @brief WiFi driver event, runs on the system event task: only records the
 *        disconnect reason; the owning task reports it.
 * @param[in] event  Which event.
 * @param[in] info   Its details.
 */
static void wifi_station_on_event(arduino_event_id_t event, arduino_event_info_t info)
{
    if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED)
    {
        g_reason = info.wifi_sta_disconnected.reason;
    }
}

/**
 * @brief The network went away or was switched off: tell the host and the
 *        firmware, once.
 * @param[in] why  Text of the WIFI_DOWN event.
 */
static void wifi_station_went_down(const char *why)
{
    g_up = false;
    g_name_answers = false;
    console_out_event(CONTROL_FRAME_EVENT_WIFI_DOWN, why);
    if (g_config->down != NULL)
    {
        g_config->down();
    }
}

void wifi_station_init(const wifi_station_config *config)
{
    Preferences prefs;
    bool on = config->on_when_never_set;

    g_config = config;
    if (prefs.begin(config->nvs_namespace, true))
    {
        on = prefs.getUChar(SWITCH_KEY, on ? 1 : 0) != 0;
        prefs.end();
    }
    g_enabled = on;
    g_stored = (board_wifi(g_ssid, g_pass) == 0);
    g_reconnect = false;
    g_up = false;
    g_begun = false;
    g_reason = 0;
    g_connects = 0;
    g_event_hooked = false;
    g_name_answers = false;
    g_radio_on = false;
    g_next_try = 0;
    g_try = TRY_NONE;
}

int wifi_station_try(const char *ssid, const char *pass)
{
    if (ssid == NULL || pass == NULL || ssid[0] == '\0' || strlen(ssid) >= sizeof g_try_ssid
        || strlen(pass) >= sizeof g_try_pass)
    {
        return -1;
    }
    if (g_try != TRY_NONE)
    {
        return -2;
    }
    snprintf(g_try_ssid, sizeof g_try_ssid, "%s", ssid);
    snprintf(g_try_pass, sizeof g_try_pass, "%s", pass);
    g_try = TRY_ASKED;   /* last: the owning task reads the two texts only after this */
    return 0;
}

bool wifi_station_trying(void)
{
    return g_try != TRY_NONE;
}

int wifi_station_network(char *ssid, size_t cap)
{
    char stored[BOARD_SSID_SIZE];
    char pass[BOARD_PASS_SIZE];
    int rc;

    if (g_try != TRY_NONE)
    {
        /* g_try_ssid is written before g_try leaves TRY_NONE and not again until it is back. */
        snprintf(ssid, cap, "%s", g_try_ssid);
        return 0;
    }
    rc = board_wifi(stored, pass);   /* gives "" itself when nothing is stored */
    memset(pass, 0, sizeof pass);    /* the password is nobody's business here */
    snprintf(ssid, cap, "%s", stored);
    return (rc == 0) ? 0 : -1;
}

/**
 * @brief Turn the radio on as a station and start joining a network. The answer comes
 *        later, in WiFi.status().
 * @param[in] ssid  Network name.
 * @param[in] pass  Password; "" for an open network.
 */
static void wifi_station_begin(const char *ssid, const char *pass)
{
    char text[80];

    WiFi.persistent(false);   /* the driver itself never writes flash */
    WiFi.mode(WIFI_STA);
    g_radio_on = true;
    WiFi.setSleep(false);
    board_wifi_protocol();   /* 802.11b only, BUGS.md B1 */
    WiFi.setHostname(g_config->hostname);
    WiFi.begin(ssid, (pass[0] != '\0') ? pass : NULL);
    g_begun = true;
    snprintf(text, sizeof(text), "ssid=\"%s\" reason=%u", ssid, (unsigned)g_reason);
    console_out_event(CONTROL_FRAME_EVENT_WIFI_CONNECTING, text);
    console_out_log(CONTROL_FRAME_LOG_INFO, "WiFi: joining %s", ssid);
}

/**
 * @brief One step of WIFI JOIN's trial. Leaves g_try at TRY_NONE when the trial is over:
 *        joined (the new name and password are then the stored ones and the caller goes on
 *        to report the network as up) or not joined in time (the stored network is joined
 *        again by the caller's ordinary retry).
 * @param[in] now  millis().
 */
static void wifi_station_try_step(uint32_t now)
{
    if (g_try == TRY_ASKED)
    {
        if (g_begun)
        {
            WiFi.disconnect(false, false);
        }
        if (g_up)
        {
            wifi_station_went_down("joining another network");
        }
        g_begun = false;
        g_try_until = now + WIFI_STATION_TRY_MS;
        g_try = TRY_LEAVING;
        return;
    }
    if (g_try == TRY_LEAVING)
    {
        /* "Joined" must mean the NEW network: wait until the radio says it has left the
         * old one (or the time is up, then the join below fails by itself). */
        if (WiFi.status() == WL_CONNECTED && (int32_t)(now - g_try_until) < 0)
        {
            return;
        }
        wifi_station_begin(g_try_ssid, g_try_pass);
        g_try = TRY_JOINING;
        return;
    }
    if (WiFi.status() == WL_CONNECTED)
    {
        bool kept = (board_set_wifi_ssid(g_try_ssid) == 0) && (board_set_wifi_pass(g_try_pass) == 0);

        snprintf(g_ssid, sizeof g_ssid, "%s", g_try_ssid);
        snprintf(g_pass, sizeof g_pass, "%s", g_try_pass);
        g_stored = true;
        wifi_station_set_enabled(true);
        g_next_try = now + WIFI_STATION_RETRY_MS;
        g_try = TRY_NONE;
        console_out_log(CONTROL_FRAME_LOG_INFO, "WiFi: joined %s%s", g_ssid,
                        kept ? ", stored" : ", but it could not be stored");
        console_out_printf("WIFI JOIN: joined \"%s\", IP %s, signal %d dBm. %s\r\n", g_ssid,
                           WiFi.localIP().toString().c_str(), (int)WiFi.RSSI(),
                           kept ? "Stored: it joins again after every reset."
                                : "It could NOT be stored: after a reset the old network is used.");
        return;
    }
    if ((int32_t)(now - g_try_until) >= 0)
    {
        char text[80];

        WiFi.disconnect(false, false);
        g_begun = false;   /* so the stored network, if any, is joined again in this pass */
        g_try = TRY_NONE;
        snprintf(text, sizeof(text), "join failed ssid=\"%s\" reason=%u", g_try_ssid, (unsigned)g_reason);
        console_out_event(CONTROL_FRAME_EVENT_WIFI_DOWN, text);
        console_out_log(CONTROL_FRAME_LOG_INFO, "WiFi: %s not joined, reason %u", g_try_ssid,
                        (unsigned)g_reason);
        console_out_printf("WIFI JOIN: \"%s\" not joined after %u s (reason %u). Wrong name or "
                           "password, or the network is 5 GHz only (the board needs 2.4 GHz).\r\n",
                           g_try_ssid, (unsigned)(WIFI_STATION_TRY_MS / 1000u), (unsigned)g_reason);
        if (g_ssid[0] != '\0')
        {
            console_out_printf("The stored network \"%s\" is kept%s.\r\n", g_ssid,
                               g_enabled ? " and joined again" : " (WiFi is off)");
        }
        else
        {
            console_out_println("Nothing was stored. WIFI SCAN lists what the board can see.");
        }
    }
}

void wifi_station_reconnect(void)
{
    g_reconnect = true;
}

void wifi_station_set_enabled(bool on)
{
    Preferences prefs;

    g_enabled = on;
    if (g_config != NULL && prefs.begin(g_config->nvs_namespace, false))
    {
        prefs.putUChar(SWITCH_KEY, on ? 1 : 0);
        prefs.end();
    }
}

bool wifi_station_enabled(void)
{
    return g_enabled;
}

bool wifi_station_stored(void)
{
    return g_stored;
}

bool wifi_station_up(void)
{
    return g_up;
}

const char *wifi_station_state(void)
{
    return host_wifi_state(g_enabled, g_begun, (int)WiFi.status());
}

const char *wifi_station_state_name(void)
{
    if (!g_enabled)
    {
        return "OFF";
    }
    switch (WiFi.status())
    {
    case WL_CONNECTED:
        return "CONNECTED";
    case WL_NO_SSID_AVAIL:
        return "NO_SSID";
    case WL_CONNECT_FAILED:
        return "FAILED";
    case WL_CONNECTION_LOST:
        return "LOST";
    case WL_DISCONNECTED:
        return "DISCONNECTED";
    case WL_IDLE_STATUS:
        /* fall through */
    default:
        return g_begun ? "CONNECTING" : "IDLE";
    }
}

unsigned wifi_station_reason(void)
{
    return (unsigned)g_reason;
}

uint32_t wifi_station_connects(void)
{
    return g_connects;
}

const char *wifi_station_hostname(void)
{
    return (g_config != NULL) ? g_config->hostname : "";
}

void wifi_station_run(uint32_t now)
{
    bool joined;

    if (g_config == NULL)
    {
        return;
    }
    if (!g_event_hooked)
    {
        Network.onEvent(wifi_station_on_event, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
        g_event_hooked = true;
    }

    if (g_try != TRY_NONE)
    {
        wifi_station_try_step(now);
        if (g_try != TRY_NONE)
        {
            return;
        }
    }

    if (g_reconnect)
    {
        /* New settings: leave the network joined now (saying so), and join with
         * what is stored at once. */
        g_reconnect = false;
        g_stored = (board_wifi(g_ssid, g_pass) == 0);
        if (g_begun)
        {
            WiFi.disconnect(false, false);
        }
        if (g_up)
        {
            wifi_station_went_down("settings changed");
        }
        g_begun = false;
        g_next_try = now;
    }

    if (!g_enabled || g_ssid[0] == '\0')
    {
        /* g_radio_on, not g_begun: new settings with no network name clear
         * g_begun just above, and the radio must still go down then. */
        if (g_radio_on)
        {
            WiFi.disconnect(true, false);
            WiFi.mode(WIFI_OFF);
            g_radio_on = false;
            g_begun = false;
            if (g_up)
            {
                wifi_station_went_down("wifi off");
            }
        }
        return;
    }

    joined = (WiFi.status() == WL_CONNECTED) && g_begun;

    if (!joined && (!g_begun || (int32_t)(now - g_next_try) >= 0))
    {
        if (g_up)
        {
            /* It dropped and the retry time has come in the same pass. */
            wifi_station_went_down(wifi_station_state_name());
        }
        wifi_station_begin(g_ssid, g_pass);
        g_next_try = now + WIFI_STATION_RETRY_MS;
        return;
    }

    if (joined && !g_up)
    {
        char text[80];

        g_up = true;
        g_connects = g_connects + 1u;
        snprintf(text, sizeof(text), "ip=%s rssi=%d", WiFi.localIP().toString().c_str(),
                 (int)WiFi.RSSI());
        console_out_event(CONTROL_FRAME_EVENT_WIFI_UP, text);
        /* The board has no clock of its own: ask an NTP server once WiFi is up
         * (Ronny, 2026-12-17). The time zone is the stored one, shared by both
         * firmwares, CET unless changed with TZ (board_time_start, board.cpp). */
        board_time_start();
        /* The name: <hostname>.local answers from here on. What the firmware
         * offers under it (MDNS.addService) it lists itself, in up(). */
        if (!g_name_answers && MDNS.begin(g_config->hostname))
        {
            g_name_answers = true;
        }
        if (g_config->up != NULL)
        {
            g_config->up();
        }
    }
    else if (!joined && g_up)
    {
        wifi_station_went_down(wifi_station_state_name());
    }
}
