/**************************************************************************
** STAT_FIELDS - HDLCGW's numbers for a STAT frame                       **
**                                                                       **
** The frame itself is built by the shared common/console_out.cpp; this  **
** file says which number goes in which field. The order is part of the  **
** protocol (libhdlc control_frame.h) and the same in XMSGGW, so one     **
** host program reads both; new fields go at the END only.               **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/
#include <Arduino.h>
#include <esp_heap_caps.h>

#include "../common/console_out.h"
#include "../common/usb_tx_task.h"
#include "console_task.h"
#include "libhdlc/esp32s2/spi_rx_task.h"
#include "libhdlc/esp32s2/spi_tx_task.h"
#include "wifi_task.h"

void stat_fields_fill(uint32_t *fields)
{
    /* 17, 6 WiFi, 3 line/USB bytes, 2 USB TX, 4 memory, 2 overlong, 4 timing ... */
    spi_rx_task_stats rx;
    console_out_stats co;
    int i = 0;

    console_out_get_stats(&co);
    spi_rx_task_get_stats(&rx);

    fields[i++] = (uint32_t)g_sent_stats.total_frames;
    fields[i++] = (uint32_t)g_sent_stats.ok_frames;
    fields[i++] = (uint32_t)g_sent_stats.bad_frames;
    fields[i++] = (uint32_t)g_sent_stats.bytes;
    fields[i++] = (uint32_t)g_received_stats.total_frames;
    fields[i++] = (uint32_t)g_received_stats.ok_frames;
    fields[i++] = (uint32_t)g_received_stats.bad_frames;
    fields[i++] = (uint32_t)g_received_stats.bytes;
    fields[i++] = rx.bytes;
    fields[i++] = rx.idle_dropped;
    fields[i++] = rx.fifo_full;
    fields[i++] = rx.dma_errors;
    fields[i++] = rx.overflow;
    fields[i++] = rx.peeked;
    fields[i++] = usb_tx_task_dropped();
    fields[i++] = console_task_short_frames();
    fields[i++] = co.dropped;
    /* Appended 2026-11-08 for the WiFi mode; the PC side tolerates fewer
     * fields, so new ones go at the END only. */
    wifi_task_stats wf;
    wifi_task_get_stats(&wf);
    fields[i++] = wf.frames_to_peer;
    fields[i++] = wf.bytes_to_peer;
    fields[i++] = wf.frames_from_peer;
    fields[i++] = wf.dropped_to_peer;
    fields[i++] = wf.peer_connects;
    fields[i++] = wf.wifi_connects;
    /* Appended 2026-11-09 for the rate sweep: fields 24..26 are line TX data
     * bytes, line TX idle bytes, USB RX bytes. */
    fields[i++] = spi_tx_task_data_bytes();
    fields[i++] = spi_tx_task_idle_bytes();
    fields[i++] = console_task_usb_rx_bytes();
    /* Appended 2026-11-09: field 27, USB writes the core took only in part
     * (usb_tx_task_short_writes). */
    fields[i++] = usb_tx_task_short_writes();
    /* Field 28: queued output thrown away because no host had the port open. */
    fields[i++] = usb_tx_task_host_closed_flushes();
    /* Fields 29..32 (2026-11-09): high water of the line RX, line TX and USB
     * TX rings in bytes, and the lowest free internal heap since boot. */
    fields[i++] = (uint32_t)ring_buffer_high_water(&g_rx_buffer);
    fields[i++] = (uint32_t)ring_buffer_high_water(&g_tx_buffer);
    fields[i++] = (uint32_t)ring_buffer_high_water(&g_usb_tx_buffer);
    fields[i++] = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    /* Fields 33..34 (2026-11-09): frames dropped for being longer than
     * BYTE_FRAME_MAX, from the host over USB and from the TCP peer. */
    fields[i++] = console_task_host_overlong();
    fields[i++] = wf.overlong_from_peer;
    /* Fields 35..38 (2026-11-09): microseconds in USB write, bytes written
     * to USB, microseconds on host input, microseconds draining line RX. */
    fields[i++] = usb_tx_task_write_us();
    fields[i++] = usb_tx_task_written_bytes();
    fields[i++] = console_task_host_input_us();
    fields[i++] = console_task_line_drain_us();
    /* Field 39 (2026-11-09): USB input bytes the core dropped, queue full. */
    fields[i++] = console_task_usb_rx_dropped();
    /* Fields 40..41 (2026-11-09): longest gap between host reads (us), and
     * gaps over 10 ms, the core's USB receive wait before it drops. */
    fields[i++] = console_task_read_gap_max_us();
    fields[i++] = console_task_read_gaps_over_limit();
    /* Fields 42..43 (2026-11-09): longest single USB write (us), and writes
     * over 20 ms (BUGS.md B4). */
    fields[i++] = usb_tx_task_write_max_us();
    fields[i++] = usb_tx_task_writes_slow();
    /* Fields 44..45 (2026-11-09): USB TX task 1 ms sleeps after a write
     * that took nothing, and with the ring empty (BUGS.md B4). */
    fields[i++] = usb_tx_task_zero_write_sleeps();
    fields[i++] = usb_tx_task_empty_sleeps();
    /* Field 46 (2026-11-09): longest run of back-to-back USB writes over
     * 1 ms each, us (BUGS.md B4). */
    fields[i++] = usb_tx_task_slow_run_max_us();
    /* Appended 2026-11-09 for the TCP path (BUGS.md T1/T2): fields 47..50 are
     * sends the TCP socket refused (full), passes a peer frame waited for
     * line room, peers dropped as stalled, TCP output ring high water. */
    fields[i++] = wf.send_full;
    fields[i++] = wf.line_full_waits;
    fields[i++] = wf.stalled_peers;
    fields[i++] = wf.ring_high_water;
    (void)i;
}
