/******************************************************************************
** HOST LINES - the state a program on the USB port asks for (STATE_REPLY)   **
** See host_lines.h.                                                         **
******************************************************************************/

#include "host_lines.h"

#include <WiFi.h>   /* the wl_status_t numbers only; no WiFi object is touched here */

#include "libhdlc/control_frame.h"

const char *host_wifi_state(bool on, bool begun, int status)
{
    if (!on)
    {
        return HOST_WIFI_OFF;
    }
    switch (status)
    {
    case WL_CONNECTED:
        return HOST_WIFI_CONNECTED;
    case WL_NO_SSID_AVAIL:
        return HOST_WIFI_NO_SSID;
    case WL_CONNECT_FAILED:
        return HOST_WIFI_FAILED;
    case WL_CONNECTION_LOST:
        return HOST_WIFI_LOST;
    case WL_DISCONNECTED:
        return HOST_WIFI_DISCONNECTED;
    case WL_IDLE_STATUS:
        /* fall through */
    default:
        /* The chip says "idle" both before the first join and while one is under way. */
        return begun ? HOST_WIFI_CONNECTING : HOST_WIFI_IDLE;
    }
}

size_t host_state_text(const host_state *s, char *text, size_t cap)
{
    size_t n = 0;

    /* The order is the order of the table in control-frames.md. */
    n = control_frame_line(text, cap, n, "wifi", s->wifi_on ? "on" : "off");
    n = control_frame_line(text, cap, n, "ssid", s->ssid);
    n = control_frame_line(text, cap, n, "wifi_state", s->wifi_state);
    n = control_frame_line(text, cap, n, "ip", s->ip);
    n = control_frame_line_int(text, cap, n, "rssi", (long)s->rssi);
    n = control_frame_line(text, cap, n, "hostname", s->hostname);
    n = control_frame_line_int(text, cap, n, "baud", (long)s->baud);
    n = control_frame_line_int(text, cap, n, "log", (long)s->log_level);
    n = control_frame_line_int(text, cap, n, "wifi_reason", (long)s->wifi_reason);
    return n;
}
