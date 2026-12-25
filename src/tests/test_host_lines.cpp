/******************************************************************************
** PC tests of common/host_lines.cpp: the key=value lines of STATE_REPLY     **
** that both firmwares send, and the words of the WiFi state.                **
******************************************************************************/

#include <stdio.h>
#include <string.h>
#include <string>

#include "board_idf.h"
#include "host_lines.h"
#include "libhdlc/control_frame.h"
#include "test_util.h"

/* Compare two texts, printing both when they differ. */
#define CHECK_STR(actual, expected)                                                    \
    do                                                                                 \
    {                                                                                  \
        std::string test_a_ = (actual);                                                \
        std::string test_e_ = (expected);                                              \
        s_test_checks++;                                                               \
        if (test_a_ != test_e_)                                                        \
        {                                                                              \
            s_test_failures++;                                                         \
            printf("  FAIL %s:%d: %s = [%s], expected [%s]\n", __FILE__, __LINE__,     \
                   #actual, test_a_.c_str(), test_e_.c_str());                         \
        }                                                                              \
    } while (0)

static std::string text_of(const char *text, size_t n) { return std::string(text, n); }

/* The value of one key, the way a host reads it: the line that starts "key=", up to its end. */
static std::string value(const std::string &text, const char *key)
{
    std::string k = std::string(key) + "=";
    size_t at = 0;

    while (at < text.size())
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
        {
            return "(line without an end)";
        }
        if (text.compare(at, k.size(), k) == 0)
        {
            return text.substr(at + k.size(), end - at - k.size());
        }
        at = end + 1;
    }
    return "(no such key)";
}

static void the_wifi_state_words(void)
{
    static const struct
    {
        int status;
        bool begun;
        const char *word;
    } CASES[] = {
        { WL_CONNECTED, true, "connected" },
        { WL_NO_SSID_AVAIL, true, "no_ssid" },
        { WL_CONNECT_FAILED, true, "failed" },
        { WL_CONNECTION_LOST, true, "lost" },
        { WL_DISCONNECTED, true, "disconnected" },
        { WL_DISCONNECTED, false, "disconnected" },
        { WL_IDLE_STATUS, true, "connecting" },   /* the chip says idle while a join runs */
        { WL_IDLE_STATUS, false, "idle" },
        { 99, true, "connecting" },               /* a status this code does not know */
        { 99, false, "idle" },
    };

    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++)
    {
        CHECK_STR(host_wifi_state(true, CASES[i].begun, CASES[i].status), CASES[i].word);
        /* WiFi not used: "off", whatever the chip says. */
        CHECK_STR(host_wifi_state(false, CASES[i].begun, CASES[i].status), "off");
    }
}

static void the_state_lines(void)
{
    char text[256];
    host_state s = { true, "Home net=5G", HOST_WIFI_CONNECTED, "192.168.1.40", -61, "hdlcgw", 307200u, 3, 201u };
    std::string t;
    size_t n;

    n = host_state_text(&s, text, sizeof text);
    t = text_of(text, n);
    /* Every key, in the order of the protocol page, each on a line of its own. */
    CHECK_STR(t.c_str(), "wifi=on\nssid=Home net=5G\nwifi_state=connected\nip=192.168.1.40\n"
                         "rssi=-61\nhostname=hdlcgw\nbaud=307200\nlog=3\nwifi_reason=201\n");
    CHECK_STR(value(t, "ssid").c_str(), "Home net=5G");   /* a space and '=' are the value's */

    /* Nothing joined, nothing set: empty values, not words like "none". */
    host_state off = { false, NULL, HOST_WIFI_OFF, "", 0, "xmsggw", 9600u, 0, 0u };
    n = host_state_text(&off, text, sizeof text);
    t = text_of(text, n);
    CHECK_STR(t.c_str(), "wifi=off\nssid=\nwifi_state=off\nip=\nrssi=0\nhostname=xmsggw\nbaud=9600\nlog=0\nwifi_reason=0\n");

    /* A network name with a line end in it cannot make a line of its own. */
    host_state bad = { true, "x\nwifi=off", HOST_WIFI_IDLE, "", 0, "hdlcgw", 983000u, 5, 0u };
    n = host_state_text(&bad, text, sizeof text);
    t = text_of(text, n);
    CHECK_STR(value(t, "ssid").c_str(), "x?wifi=off");
    CHECK_STR(value(t, "wifi").c_str(), "on");
    CHECK_STR(value(t, "baud").c_str(), "983000");

    /* Too little room: whole lines only, and never a byte past the room. */
    memset(text, '#', sizeof text);
    n = host_state_text(&s, text, 30);   /* "wifi=on\n" is 8, the ssid line 17: 25 */
    CHECK_EQ((int)n, 25);
    CHECK_EQ(text[25], '#');
    CHECK_EQ((int)host_state_text(&s, text, 0), 0);

    /* The firmware's own keys follow with the same writer. */
    n = host_state_text(&s, text, sizeof text);
    n = control_frame_line(text, sizeof text, n, "tcp", "server");
    t = text_of(text, n);
    CHECK_STR(value(t, "tcp").c_str(), "server");
    CHECK_STR(value(t, "log").c_str(), "3");
}

int main(void)
{
    printf("[host_lines]\n");
    the_wifi_state_words();
    the_state_lines();
    TEST_DONE();
}
