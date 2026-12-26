/* See hd_stubs.cpp: what a test of HDLCGW's commands.cpp sets and reads. */
#ifndef HD_STUBS_H
#define HD_STUBS_H
#include <stdint.h>
#include <string>
#include "console_task.h"
#include "console_out.h"
#include "wifi_task.h"
#include "libhdlc/esp32s2/spi_rx_task.h"

enum
{
    HD_SHORT_FRAMES, HD_USB_RX_BYTES, HD_HOST_OVERLONG, HD_LINE_OVERLONG, HD_HOST_NO_BUFFER,
    HD_HOST_INPUT_US, HD_LINE_DRAIN_US, HD_USB_RX_DROPPED, HD_READ_GAP_MAX, HD_READ_GAPS_OVER,
    HD_USB_DROPPED, HD_TX_DATA_BYTES, HD_TX_IDLE_BYTES, HD_U32_COUNT
};
extern uint32_t hd_u32[HD_U32_COUNT];
extern bool hd_wifi_setup_ok;
extern int hd_sent_len, hd_sent_count;
extern uint8_t hd_sent[4200];
extern int hd_last_len;
extern bool hd_last_good;
extern uint8_t hd_last[64];
extern int hd_bad_count, hd_bad_len[4];
extern uint8_t hd_bad[4][64];
extern console_out_stats hd_out_stats;
extern spi_rx_task_stats hd_rx_stats;
extern uint32_t hd_rate;
extern bool hd_clock_on;
extern int hd_set_rate_calls, hd_pushed, hd_push_rc;
extern wifi_task_stats hd_wifi_stats;
extern std::string hd_wifi_calls;
extern int hd_wifi_rc;
extern int hd_wifi_pass_rc;
extern wifi_task_summary hd_wifi_summary;
extern int hd_wifi_summary_calls;
extern int hd_wifi_try_rc;
extern bool hd_wifi_trying;   /* wifi_station_trying() */
extern bool hd_mirror, hd_wireless;
void hd_stubs_reset(void);
#endif
