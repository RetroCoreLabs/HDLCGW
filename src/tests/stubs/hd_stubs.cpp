/* Stand-ins for what HDLCGW's commands.cpp calls in the other HDLCGW tasks, the line driver and
 * the console task, for the PC tests. Each keeps what it was told in a variable a test reads, and
 * answers from a variable a test sets. */
#include "hd_stubs.h"

#include <string.h>

#include "console_out.h"
#include "console_task.h"
#include "usb_tx_task.h"
#include "wifi_task.h"
#include "libhdlc/ring_buffer.h"
#include "libhdlc/esp32s2/spi_rx_task.h"
#include "libhdlc/esp32s2/spi_tx_task.h"

/* ---- console task ---- */
console_mode g_console_mode = CONSOLE_FORWARDING;
console_frame_stats g_sent_stats = { 0, 0, 0, 0 };
console_frame_stats g_received_stats = { 0, 0, 0, 0 };
bool g_loopback_enabled = false;
bool g_echo_enabled = false;
bool g_hdlc_mode = false;
uint8_t g_console_out_log_level = 3;
uint16_t g_console_out_stat_period_ms = 0;
ring_buffer g_rx_buffer, g_tx_buffer, g_usb_tx_buffer;
static uint8_t s_rx_store[256], s_tx_store[256], s_usb_store[256];

uint32_t hd_u32[HD_U32_COUNT];                 /* the counters, set by a test */
bool host_input_wifi_setup(void) { return hd_wifi_setup_ok; }
void console_task_send_line_frame(const uint8_t *frame, int len)
{
    hd_sent_len = len;
    hd_sent_count++;
    if (len > 0 && len <= (int)sizeof hd_sent) memcpy(hd_sent, frame, (size_t)len);
}
const uint8_t *console_task_last_frame(int *len, bool *crc_good)
{
    *len = hd_last_len;
    *crc_good = hd_last_good;
    return hd_last_len > 0 ? hd_last : NULL;
}
const uint8_t *console_task_last_bad_frame(int index, int *len)
{
    if (index < 0 || index >= hd_bad_count) { *len = 0; return NULL; }
    *len = hd_bad_len[index];
    return hd_bad[index];
}
uint32_t console_task_short_frames(void) { return hd_u32[HD_SHORT_FRAMES]; }
uint32_t host_input_usb_rx_bytes(void) { return hd_u32[HD_USB_RX_BYTES]; }
uint32_t host_input_overlong(void) { return hd_u32[HD_HOST_OVERLONG]; }
uint32_t console_task_line_overlong(void) { return hd_u32[HD_LINE_OVERLONG]; }
uint32_t host_input_no_buffer(void) { return hd_u32[HD_HOST_NO_BUFFER]; }
uint32_t host_input_us(void) { return hd_u32[HD_HOST_INPUT_US]; }
uint32_t console_task_line_drain_us(void) { return hd_u32[HD_LINE_DRAIN_US]; }
uint32_t host_input_usb_rx_dropped(void) { return hd_u32[HD_USB_RX_DROPPED]; }
uint32_t host_input_read_gap_max_us(void) { return hd_u32[HD_READ_GAP_MAX]; }
uint32_t host_input_read_gaps_over_limit(void) { return hd_u32[HD_READ_GAPS_OVER]; }
bool hd_wifi_setup_ok = true;
int hd_sent_len = 0, hd_sent_count = 0;
uint8_t hd_sent[4200];
int hd_last_len = 0;
bool hd_last_good = false;
uint8_t hd_last[64];
int hd_bad_count = 0, hd_bad_len[4];
uint8_t hd_bad[4][64];

/* ---- console out (what HDLCGW's console_out.cpp has beyond the buffer stub) ---- */
void console_out_flush(void) {}
console_out_stats hd_out_stats = { 0, 0, 0 };
void console_out_get_stats(console_out_stats *out) { *out = hd_out_stats; }

/* ---- USB output task ---- */
uint32_t usb_tx_task_dropped(void) { return hd_u32[HD_USB_DROPPED]; }
uint32_t usb_tx_task_short_writes(void) { return 0; }
uint32_t usb_tx_task_host_closed_flushes(void) { return 0; }
uint32_t usb_tx_task_write_us(void) { return 0; }
uint32_t usb_tx_task_written_bytes(void) { return 0; }
uint32_t usb_tx_task_write_max_us(void) { return 0; }
uint32_t usb_tx_task_writes_slow(void) { return 0; }
uint32_t usb_tx_task_zero_write_sleeps(void) { return 0; }
uint32_t usb_tx_task_empty_sleeps(void) { return 0; }
uint32_t usb_tx_task_slow_run_max_us(void) { return 0; }

/* ---- the line driver ---- */
spi_rx_task_stats hd_rx_stats;
void spi_rx_task_get_stats(spi_rx_task_stats *out) { *out = hd_rx_stats; }
void spi_rx_task_print_dma(line_text_fn print) { print("dma-descriptors\r\n"); }
uint32_t hd_rate = 38400;
bool hd_clock_on = true;
int hd_set_rate_calls = 0;
uint32_t spi_tx_task_bit_rate(void) { return hd_rate; }
void spi_tx_task_set_bit_rate(uint32_t bps) { hd_rate = bps; hd_set_rate_calls++; }
bool spi_tx_task_clock_enabled(void) { return hd_clock_on; }
void spi_tx_task_set_clock_enabled(bool on) { hd_clock_on = on; }
uint32_t spi_tx_task_data_bytes(void) { return hd_u32[HD_TX_DATA_BYTES]; }
uint32_t spi_tx_task_idle_bytes(void) { return hd_u32[HD_TX_IDLE_BYTES]; }
int hd_pushed = 0;
int hd_push_rc = 0;
int spi_tx_task_push(const uint8_t *, int n) { hd_pushed += n; return hd_push_rc; }   /* 0 queued, -1 never fits */

/* ---- WiFi task ---- */
wifi_task_stats hd_wifi_stats;
std::string hd_wifi_calls;
int hd_wifi_rc = 0;
int hd_wifi_pass_rc = 0;                       /* what the password alone answers when hd_wifi_rc is 0 */
bool hd_wifi_join_ok = false;
extern wifi_task_summary hd_wifi_summary;
void wifi_task_get_stats(wifi_task_stats *out) { *out = hd_wifi_stats; }
bool hd_mirror = false, hd_wireless = false;
bool wifi_task_mirror(void) { return hd_mirror; }
void wifi_task_set_mirror(bool on) { hd_mirror = on; hd_wifi_calls += on ? "mirror-on;" : "mirror-off;"; }
bool wifi_task_wireless(void) { return hd_wireless; }
void wifi_task_set_wireless(bool on) { hd_wireless = on; hd_wifi_calls += on ? "wireless-on;" : "wireless-off;"; }
int wifi_task_set_ssid(const char *s) { hd_wifi_calls += std::string("ssid=") + s + ";"; return hd_wifi_rc; }
int wifi_task_set_pass(const char *s) { hd_wifi_calls += "pass;"; (void)s; return (hd_wifi_rc != 0) ? hd_wifi_rc : hd_wifi_pass_rc; }
void wifi_task_set_enabled(bool on) { hd_wifi_calls += on ? "enable;" : "disable;"; }
int wifi_task_set_tcp(wifi_task_tcp_mode m, const char *host, uint16_t port)
{
    hd_wifi_calls += "tcp=" + std::to_string((int)m) + "," + (host ? host : "") + "," + std::to_string(port) + ";";
    return hd_wifi_rc;
}
void wifi_task_clear_settings(void) { hd_wifi_calls += "clear;"; }
void wifi_task_print_status(void) { console_out_print("wifi-status\r\n"); }
wifi_task_summary hd_wifi_summary;
int hd_wifi_summary_calls = 0;
void wifi_task_get_summary(wifi_task_summary *out)
{
    /* WIFI JOIN waits for the station; the third look at it says "connected" when the test asked. */
    hd_wifi_summary_calls++;
    *out = hd_wifi_summary;
    if (hd_wifi_summary_calls > 2 && hd_wifi_join_ok && hd_wifi_summary.wifi_on)
    {
        out->wifi_connected = true;
    }
}
/* The shared station (common/wifi_station.h), as the shared commands use it. Joined on the
 * third look when the test says the network takes it (hd_wifi_join_ok). */
int hd_wifi_up_looks = 0;
void wifi_station_reconnect(void) { hd_wifi_calls += "connect;"; }
void wifi_station_set_enabled(bool on) { hd_wifi_summary.wifi_on = on; hd_wifi_calls += on ? "enable;" : "disable;"; }
bool wifi_station_up(void)
{
    hd_wifi_up_looks++;
    return hd_wifi_join_ok && hd_wifi_summary.wifi_on && hd_wifi_up_looks > 2;
}
void wifi_station_address(char *ip, size_t cap, int *rssi) { snprintf(ip, cap, "%s", hd_wifi_summary.ip); *rssi = hd_wifi_summary.rssi; }
void wifi_task_peer_debug(void) { hd_wifi_calls += "peer-debug;"; }

void hd_stubs_reset(void)
{
    memset(hd_u32, 0, sizeof hd_u32);
    memset(&g_sent_stats, 0, sizeof g_sent_stats);
    memset(&g_received_stats, 0, sizeof g_received_stats);
    g_console_mode = CONSOLE_FORWARDING;
    g_loopback_enabled = g_echo_enabled = g_hdlc_mode = false;
    hd_rate = 38400;
    hd_clock_on = true;
    hd_set_rate_calls = 0;
    hd_wifi_calls.clear();
    hd_wifi_rc = 0;
    hd_wifi_pass_rc = 0;
    memset(&hd_wifi_summary, 0, sizeof hd_wifi_summary);
    hd_wifi_summary_calls = 0;
    hd_wifi_up_looks = 0;
    hd_wifi_join_ok = false;
    hd_mirror = hd_wireless = false;
    hd_sent_len = hd_sent_count = 0;
    hd_last_len = 0;
    hd_bad_count = 0;
    hd_pushed = 0;
    memset(&hd_wifi_stats, 0, sizeof hd_wifi_stats);
    memset(&hd_rx_stats, 0, sizeof hd_rx_stats);
    ring_buffer_init(&g_rx_buffer, s_rx_store, sizeof s_rx_store);
    ring_buffer_init(&g_tx_buffer, s_tx_store, sizeof s_tx_store);
    ring_buffer_init(&g_usb_tx_buffer, s_usb_store, sizeof s_usb_store);
}

/* ---- the HTTPS connection of common/update.cpp (update_http.cpp is chip code): here no
 * server answers. test_update.cpp has the scripted one. ---- */
#include "update.h"
int update_http_open(const char *, int *status, int64_t *length) { *status = 0; *length = -1; return -1; }
int update_http_read(uint8_t *, int) { return -1; }
void update_http_close(void) {}
