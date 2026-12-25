/******************************************************************************
** HOST LINES - the state a program on the USB port asks for (STATE_REPLY)   **
**                                                                           **
** What the firmware is DOING now, as "key=value\n" lines: WiFi, line rate,  **
** log level. Built here for HDLCGW and XMSGGW alike, so one program reads   **
** both firmwares the same way and no key is spelled twice. Each firmware    **
** adds its own keys after these (HDLCGW: the TCP link; XMSGGW: its node and **
** link) in its commands_state_text().                                       **
**                                                                           **
** The other key=value answer, HELLO_REPLY (what the firmware IS), is        **
** board_hello_text() in board.h.                                            **
**                                                                           **
** The lines are written with libhdlc's control_frame_line(), which keeps    **
** the rules (a whole line or none, no control bytes in a value). The keys   **
** and their values are listed in libxmsg's                                  **
** extras/docs/libhdlc/control-frames.md, section "State", and each          **
** firmware's README lists its own.                                          **
**                                                                           **
** Nothing here touches the chip: each firmware collects its state and hands **
** it in, so this file is tested on a PC (tests/test_host_lines.cpp).        **
******************************************************************************/

#ifndef HOST_LINES_H
#define HOST_LINES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @name The words of the `wifi_state` key. One list for both firmwares.
 *  @{ */
#define HOST_WIFI_OFF          "off"          /**< WiFi is not used (the setting) */
#define HOST_WIFI_IDLE         "idle"         /**< on, and no join has been started */
#define HOST_WIFI_CONNECTING   "connecting"   /**< a join is under way */
#define HOST_WIFI_CONNECTED    "connected"    /**< joined, with an address */
#define HOST_WIFI_NO_SSID      "no_ssid"      /**< the network was not found */
#define HOST_WIFI_FAILED       "failed"       /**< the network refused: wrong password */
#define HOST_WIFI_LOST         "lost"         /**< was joined, the network went away */
#define HOST_WIFI_DISCONNECTED "disconnected" /**< not joined; the next try comes by itself */
/** @} */

/** @brief What both firmwares can say about themselves right now. */
typedef struct
{
    bool wifi_on;           /**< the WiFi switch (WIFI ON / WIFI OFF), the same in both firmwares */
    const char *ssid;       /**< the network it joins; "" or NULL when none is set */
    const char *wifi_state; /**< a HOST_WIFI_* word (host_wifi_state()) */
    const char *ip;         /**< its address; "" or NULL when not joined */
    int rssi;               /**< signal in dBm; 0 when not joined */
    const char *hostname;   /**< the name it answers to on the network */
    uint32_t baud;          /**< the line's bit rate now */
    uint8_t log_level;      /**< the log level the host set, 0 to 5 */
    unsigned wifi_reason;   /**< why the network was last lost or refused: a wifi_err_reason_t
                                 number (8 the board left by itself, 15 4-way handshake
                                 timeout, 201 network not found), 0 for never */
} host_state;

/**
 * @brief The `wifi_state` word for what the chip says about its WiFi station.
 * @param[in] on      The firmware uses WiFi at all.
 * @param[in] begun   A join has been started since WiFi was last turned on or its settings read.
 * @param[in] status  WiFi.status(), a wl_status_t number.
 * @return A HOST_WIFI_* word; never NULL.
 */
const char *host_wifi_state(bool on, bool begun, int status);

/**
 * @brief The lines of a STATE_REPLY that mean the same in every firmware: wifi, ssid,
 *        wifi_state, ip, rssi, hostname, baud, log. The firmware adds its own lines after
 *        them with control_frame_line().
 * @param[in]  s     The state; not NULL.
 * @param[out] text  Receives the lines. Not zero-terminated.
 * @param[in]  cap   Room in text.
 * @return Bytes written. A line that does not fit is left out whole.
 */
size_t host_state_text(const host_state *s, char *text, size_t cap);

#endif /* HOST_LINES_H */
