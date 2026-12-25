/**************************************************************************
** STAT_FIELDS - XMSGGW's numbers for a STAT frame                       **
**                                                                       **
** The frame itself is built by the shared common/console_out.cpp; this  **
** file says which number goes in which field. The order is HDLCGW's     **
** (its stat_fields.cpp names each field and the date it was added), so  **
** one host program reads both; new fields go at the END only.           **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#include <Arduino.h>
#include <esp_heap_caps.h>

#include "../common/console_out.h"
#include "../common/usb_tx_task.h"
#include "console_task.h"
#include "libhdlc/ring_buffer.h"
#include "libhdlc/esp32s2/spi_rx_task.h"
#include "libhdlc/esp32s2/spi_tx_task.h"
#include "node_task.h"

void stat_fields_fill(uint32_t *fields)
{
    /* "Sent" is node -> line, "received" is line -> node. Fields that do not
     * exist in XMSGGW are stepped over and stay 0 (the caller zeroed them):
     * no TCP peer, and the host sends no line frames, so there is nothing to
     * time there. */
    spi_rx_task_stats rx;
    console_out_stats co;
    node_status st;
    int i = 0;
    uint32_t bad_in;

    console_out_get_stats(&co);
    spi_rx_task_get_stats(&rx);
    node_task_get_status(&st);
    bad_in = st.bad_crc + st.odd_bits + st.too_long + st.aborts;

    /* 0..3 sent: total, ok, bad, bytes. A frame refused for lack of transmit
     * room is retried by libxmsg, so it is not a bad frame. */
    fields[i++] = st.frames_out;
    fields[i++] = st.frames_out;
    i++;
    fields[i++] = st.bytes_out;
    /* 4..7 received: total, ok, bad, bytes. ok counts frames handed to
     * libxmsg, which needs a node number. */
    fields[i++] = st.frames_in + bad_in;
    fields[i++] = st.frames_in;
    fields[i++] = bad_in;
    fields[i++] = st.bytes_in;
    /* 8..16 */
    fields[i++] = rx.bytes;
    fields[i++] = rx.idle_dropped;
    fields[i++] = rx.fifo_full;
    fields[i++] = rx.dma_errors;
    fields[i++] = rx.overflow;
    fields[i++] = rx.peeked;
    fields[i++] = usb_tx_task_dropped();
    fields[i++] = st.short_frames;
    fields[i++] = co.dropped;
    /* 17..22 WiFi and TCP peer: none. */
    i += 6;
    /* Numbers here count from 0. HDLCGW's comments from this field on say
     * one more (its "24..26" are fields 23..25); the order is the same. */
    /* 23..25: line TX data bytes, line TX idle bytes, USB RX bytes. */
    fields[i++] = spi_tx_task_data_bytes();
    fields[i++] = spi_tx_task_idle_bytes();
    fields[i++] = console_task_usb_rx_bytes();
    /* 26..27: partial USB writes, output thrown away with no host. */
    fields[i++] = usb_tx_task_short_writes();
    fields[i++] = usb_tx_task_host_closed_flushes();
    /* 28..31: ring high water (line RX, line TX, USB TX), least free heap. */
    fields[i++] = (uint32_t)ring_buffer_high_water(&g_rx_buffer);
    fields[i++] = (uint32_t)ring_buffer_high_water(&g_tx_buffer);
    fields[i++] = (uint32_t)ring_buffer_high_water(&g_usb_tx_buffer);
    fields[i++] = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    /* 32..33: overlong host frames, overlong TCP frames (none). */
    fields[i++] = console_task_host_overlong();
    i++;
    /* 34..37: USB write us, USB bytes written, host input us, line drain us
     * (the node task drains the line, not the console: 0). */
    fields[i++] = usb_tx_task_write_us();
    fields[i++] = usb_tx_task_written_bytes();
    fields[i++] = console_task_host_input_us();
    i++;
    /* 38..40: USB input dropped by the core, longest read gap, gaps > 10 ms. */
    fields[i++] = console_task_usb_rx_dropped();
    fields[i++] = console_task_read_gap_max_us();
    fields[i++] = console_task_read_gaps_over_limit();
    /* 41..45: USB TX task timing. */
    fields[i++] = usb_tx_task_write_max_us();
    fields[i++] = usb_tx_task_writes_slow();
    fields[i++] = usb_tx_task_zero_write_sleeps();
    fields[i++] = usb_tx_task_empty_sleeps();
    fields[i++] = usb_tx_task_slow_run_max_us();
    /* 46..49 TCP path: none. */
    i += 4;
    (void)i;
}
