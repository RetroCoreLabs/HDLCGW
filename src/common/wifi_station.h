/**************************************************************************
** WIFI_STATION - joining the WiFi network and staying joined            **
**                                                                       **
** WHY: HDLCGW (wifi_task.cpp) and XMSGGW (telnet_task.cpp) each had     **
** their own copy of the same loop: start the radio, join the stored     **
** network, try again every 20 s while it is away, say so when it comes  **
** up or goes down, set the clock from the network. The copies had       **
** drifted: only HDLCGW kept the reason of the last disconnect, had an   **
** on/off switch and answered to its name (hdlcgw.local). One copy since **
** 2026-12-25 (Ronny: the same structure everywhere, no doubled code).   **
**                                                                       **
** What is the firmware's own stays with it: HDLCGW's TCP link for line  **
** frames, XMSGGW's telnet and FTP servers. They hang on two functions   **
** the firmware gives at start: one called when the network is up, one   **
** when it is gone.                                                      **
**                                                                       **
** One task owns the station: it calls wifi_station_run() in its loop    **
** (HDLCGW: the WiFi task; XMSGGW: the telnet task). The other calls may **
** come from any task.                                                   **
**                                                                       **
** The network name and password are the board's, shared by both         **
** firmwares (board_wifi(), board.h). The on/off switch is each          **
** firmware's own, stored in its own settings.                           **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#ifndef WIFI_STATION_H
#define WIFI_STATION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Between join attempts while the network is away. Long on purpose: a WPA2
 * association can take 5..8 s, and calling WiFi.begin() again in the middle
 * of one tears it down (the driver then reports reason 36, STA_LEAVING, and
 * hides the real reason). Seen on the bench 2026-11-08 with 10 s. */
#define WIFI_STATION_RETRY_MS 20000u

/** @brief What a firmware says about itself when it starts the station. */
typedef struct
{
    const char *hostname;       /**< the name on the network: "hdlcgw" answers as hdlcgw.local */
    const char *nvs_namespace;  /**< the firmware's settings store; the switch is key "won" in it */
    bool on_when_never_set;     /**< the switch on a board where it was never set: HDLCGW off
                                     (WiFi is an extra there), XMSGGW on (its users come in over
                                     WiFi, and boards from before the switch joined whenever a
                                     network was stored; Ronny, 2026-12-25) */
    void (*up)(void);           /**< the network is up and the name answers: start what needs
                                     it (servers, listed services). Runs in the owning task.
                                     May be NULL. */
    void (*down)(void);         /**< the network is gone or was switched off: stop what needed
                                     it. Runs in the owning task. May be NULL. */
} wifi_station_config;

/**
 * @brief Read the switch and the stored network. Call once from setup(),
 *        before the owning task starts. Does not touch the radio.
 * @param[in] config  Kept by pointer: must stay alive (a static).
 */
void wifi_station_init(const wifi_station_config *config);

/**
 * @brief One pass: join, try again, notice up and down. Call from the owning
 *        task's loop, every pass. Never blocks.
 * @param[in] now  millis().
 */
void wifi_station_run(uint32_t now);

/**
 * @brief Read the stored network name and password again and join with them
 *        now, leaving the network joined at the moment. Any task.
 */
void wifi_station_reconnect(void);

/** How long wifi_station_try() gives a network to join, ms. */
#define WIFI_STATION_TRY_MS 15000u

/**
 * @brief WIFI JOIN: try another network without giving up the stored one. Returns at once;
 *        the owning task leaves the network it is on and joins this one. Joined within
 *        WIFI_STATION_TRY_MS: the name and password are stored (board.h), the switch is set
 *        on, and the network is reported up as usual. Not joined: nothing is stored and the
 *        stored network is joined again. Either way the result is said as a line of text
 *        (console_out, seen by a person in the text console), in the log, and to a program
 *        as the WIFI_UP event or a WIFI_DOWN event whose text starts "join failed".
 * @param[in] ssid  Network name, 1 to 32 characters.
 * @param[in] pass  Password, at most 64 characters; "" for an open network.
 * @retval 0   The trial has been asked for.
 * @retval -1  The name or the password is too long, or the name is empty.
 * @retval -2  A trial is already running.
 */
int wifi_station_try(const char *ssid, const char *pass);

/** @brief Whether a wifi_station_try() trial is running. @return true while it is. */
bool wifi_station_trying(void);

/**
 * @brief The network the station is joining or has joined now: the one WIFI JOIN is trying
 *        while a trial runs (wifi_station_try), else the stored one. Every text that names
 *        "the network" next to a joined / joining state reads it here, so a trial is never
 *        shown under the stored name. The password is not given. Any task.
 * @param[out] ssid  The name, "" when there is none.
 * @param[in]  cap   Size of ssid; BOARD_SSID_SIZE holds every name.
 * @retval 0   A name was given.
 * @retval -1  No network is stored and no trial runs.
 */
int wifi_station_network(char *ssid, size_t cap);

/**
 * @brief Turn the switch on or off and store it. Off takes the radio down
 *        at the next pass; on joins at the next pass. Any task.
 * @param[in] on  The new setting.
 */
void wifi_station_set_enabled(bool on);

/** @brief The switch. @return true when WiFi is to be used. */
bool wifi_station_enabled(void);

/** @brief Whether a network name is stored (as read at start or at the last
 *         wifi_station_reconnect()). @return true when there is one. */
bool wifi_station_stored(void);

/** @brief Whether the network is joined with an address, as the last pass saw
 *         it. @return true when up. */
bool wifi_station_up(void);

/** @brief The state as a HOST_WIFI_* word (host_lines.h), for STATE_REPLY.
 *  @return Static text. */
const char *wifi_station_state(void);

/** @brief The state as the upper-case word WIFI STATUS prints and the
 *         WIFI_DOWN event carries (OFF, CONNECTED, NO_SSID, FAILED, LOST,
 *         DISCONNECTED, CONNECTING, IDLE). The PC program reads it.
 *  @return Static text. */
const char *wifi_station_state_name(void);

/** @brief Why the network was last lost or refused: a wifi_err_reason_t
 *         (2 AUTH_EXPIRE, 15 4WAY_HANDSHAKE_TIMEOUT = wrong password,
 *         201 NO_AP_FOUND, 202 AUTH_FAIL, 205 CONNECTION_FAIL), 0 for never.
 *  @return The code. */
unsigned wifi_station_reason(void);

/** @brief Times the network was joined since start. @return The count. */
uint32_t wifi_station_connects(void);

/** @brief The name given at start. @return The config's hostname. */
const char *wifi_station_hostname(void);

#endif /* WIFI_STATION_H */
