/******************************************************************************
** PC tests of the USB files both firmwares share: common/usb_tx_task.cpp     **
** (bytes to the host) and common/usb_rx.cpp (bytes from the host).           **
**                                                                            **
** The host is scripted (stubs/USBCDC.h): how much it takes per write, how    **
** long a write lasts, whether it has the port open, which packets wait.      **
******************************************************************************/

#include <stdio.h>
#include <string.h>
#include <string>

#include "Arduino.h"
#include "USBCDC.h"
#include "board_idf.h"
#include "test_util.h"
#include "usb_rx.h"
#include "usb_tx_task.h"

/* n bytes that count up, so a missing or doubled byte shows. */
static std::string pattern(int n, int first = 0)
{
    std::string s;
    for (int i = 0; i < n; i++)
    {
        s.push_back((char)((first + i) & 0xFF));
    }
    return s;
}

static bool push(const std::string &s)
{
    return usb_tx_task_push((const uint8_t *)s.data(), (int)s.size());
}

/* Run passes until the ring is empty. */
static int drain(void)
{
    int passes = 0;
    while (usb_tx_task_step() > 0)
    {
        passes++;
    }
    return passes;
}

/* The ring is made once, as in setup(): HDLCGW's size from the heap. */
static void the_ring_is_made_with_the_size_given(void)
{
    usb_host.reset();
    usb_tx_task_init(256, false);
    CHECK(usb_host.printed.empty());

    /* It holds what it was sized for and refuses, whole, what does not fit. */
    CHECK(push(pattern(200)));
    CHECK(!push(pattern(100)));
    CHECK(usb_tx_task_dropped() == 1u);
    CHECK(drain() == 4);                        /* 200 bytes in pieces of 64: 64+64+64+8 */
    CHECK(usb_host.got == pattern(200));        /* and nothing of the refused block */
    CHECK(usb_tx_task_step() == 0);             /* empty: nothing written */
}

/* A host that fetches everything: pieces of at most 64 bytes, in order. */
static void a_fast_host_gets_every_byte_in_pieces_of_64(void)
{
    uint32_t written = usb_tx_task_written_bytes();
    uint32_t shorts = usb_tx_task_short_writes();

    usb_host.reset();
    CHECK(push(pattern(130, 7)));
    CHECK(usb_tx_task_step() == 64);
    CHECK(usb_host.writes == 1);
    CHECK(usb_tx_task_step() == 64);
    CHECK(usb_tx_task_step() == 2);
    CHECK(usb_tx_task_step() == 0);
    CHECK(usb_host.got == pattern(130, 7));
    CHECK(usb_host.writes == 3);
    CHECK(usb_tx_task_written_bytes() - written == 130u);
    CHECK(usb_tx_task_short_writes() == shorts);
}

/* A slow host takes a piece in parts: the rest is written again, nothing is lost
 * (until 2026-11-09 the tail was thrown away and the PC saw frames with a bad FCS). */
static void a_slow_host_still_gets_the_whole_piece(void)
{
    uint32_t shorts = usb_tx_task_short_writes();
    uint32_t zero_sleeps = usb_tx_task_zero_write_sleeps();
    unsigned long t0 = millis();

    usb_host.reset();
    usb_host.takes = { 10, 0, 0, 20 };          /* then everything */
    CHECK(push(pattern(64, 100)));
    CHECK(usb_tx_task_step() == 64);
    CHECK(usb_host.got == pattern(64, 100));
    CHECK(usb_host.writes == 5);                /* 10, 0, 0, 20, the last 34 */
    CHECK(usb_tx_task_short_writes() - shorts == 1u);            /* counted once per piece */
    CHECK(usb_tx_task_zero_write_sleeps() - zero_sleeps == 2u);  /* a sleep per write of nothing */
    CHECK(millis() - t0 == 2u);                 /* 1 ms each: the task never spins */
}

/* No host: the piece and everything queued are thrown away, counted once, so the next
 * program that opens the port starts at the opening flag of a whole frame. */
static void with_no_host_the_queue_is_thrown_away(void)
{
    uint32_t flushes = usb_tx_task_host_closed_flushes();

    usb_host.reset();
    usb_host.open = false;
    CHECK(push(pattern(200)));
    CHECK(usb_tx_task_step() == 64);
    CHECK(usb_host.writes == 0);
    CHECK(usb_host.got.empty());
    CHECK(usb_tx_task_host_closed_flushes() - flushes == 1u);
    CHECK(usb_tx_task_step() == 0);             /* the other 136 bytes went too */

    /* The host closes the port in the middle of a piece: the same. */
    usb_host.reset();
    usb_host.takes = { 30, -1 };
    CHECK(push(pattern(100)));
    CHECK(usb_tx_task_step() == 64);
    CHECK(usb_host.got == pattern(30));
    CHECK(usb_tx_task_host_closed_flushes() - flushes == 2u);
    CHECK(usb_tx_task_step() == 0);

    /* A program opens the port again: what is queued from now on arrives whole. */
    usb_host.reset();
    CHECK(push(pattern(40, 50)));
    CHECK(drain() == 1);
    CHECK(usb_host.got == pattern(40, 50));
}

/* The timing numbers STAT shows: the longest write, writes over 20 ms, the longest run
 * of writes over 1 ms each. */
static void slow_writes_are_timed(void)
{
    uint32_t us = usb_tx_task_write_us();
    uint32_t slow = usb_tx_task_writes_slow();

    usb_host.reset();
    usb_host.write_ms = { 2, 3, 0, 25 };        /* a run of 5 ms, a quick one, one over 20 ms */
    CHECK(push(pattern(240)));              /* four pieces: 64, 64, 64, 48 */
    CHECK(drain() == 4);
    CHECK(usb_tx_task_write_us() - us == 30000u);
    CHECK(usb_tx_task_write_max_us() == 25000u);
    CHECK(usb_tx_task_writes_slow() - slow == 1u);
    CHECK(usb_tx_task_slow_run_max_us() == 25000u);

    /* A run is back-to-back slow writes added up, also from one piece to the next; a quick
     * write ends it (the 25 ms write above is still an open run, so a quick one comes first). */
    usb_host.reset();
    usb_host.write_ms = { 0, 15, 15, 0 };
    CHECK(push(pattern(240)));              /* four pieces: 64, 64, 64, 48 */
    CHECK(drain() == 4);
    CHECK(usb_tx_task_slow_run_max_us() == 30000u);
    CHECK(usb_tx_task_write_max_us() == 25000u);   /* no single write was longer than before */
}

/* Receiving: every waiting packet is read, up to the room given. */
static void reading_takes_every_waiting_packet(void)
{
    uint8_t buf[32];

    usb_host.reset();
    usb_rx_begin();
    CHECK(devices[0] == NULL);                  /* the core no longer takes the packets itself */
    CHECK(usb_rx_read(buf, (int)sizeof buf) == 0);

    usb_host.packets = { "abc", "defgh", "ij" };
    CHECK(usb_rx_read(buf, (int)sizeof buf) == 10);
    CHECK(memcmp(buf, "abcdefghij", 10) == 0);
    CHECK(usb_rx_read(buf, (int)sizeof buf) == 0);

    /* Less room than data: the rest waits (the PC is held back, nothing is dropped). */
    usb_host.packets = { "0123456789", "ABCDEF" };
    CHECK(usb_rx_read(buf, 12) == 12);
    CHECK(memcmp(buf, "0123456789AB", 12) == 0);
    CHECK(usb_rx_read(buf, (int)sizeof buf) == 4);
    CHECK(memcmp(buf, "CDEF", 4) == 0);
}

/* The line state and coding go to the core's own handlers, once per change: the upload's
 * "1200 baud means restart into the flasher" lives there. */
static void line_changes_reach_the_core_once_each(void)
{
    usb_host.reset();
    usb_rx_begin();
    usb_rx_poll();
    CHECK(usb_host.coding_calls == 1);          /* the first values are a change from nothing */
    CHECK(usb_host.coding_rate == 115200u);
    CHECK(usb_host.state_calls == 1);
    usb_rx_poll();
    usb_rx_poll();
    CHECK(usb_host.coding_calls == 1);
    CHECK(usb_host.state_calls == 1);

    usb_host.coding.bit_rate = 1200;            /* the upload's touch */
    usb_rx_poll();
    CHECK(usb_host.coding_calls == 2);
    CHECK(usb_host.coding_rate == 1200u);
    CHECK(usb_host.state_calls == 1);

    usb_host.line_state = 0x01;                 /* DTR, no RTS */
    usb_rx_poll();
    CHECK(usb_host.state_calls == 2);
    CHECK(usb_host.dtr && !usb_host.rts);
    usb_host.line_state = 0x03;
    usb_rx_poll();
    CHECK(usb_host.state_calls == 3);
    CHECK(usb_host.dtr && usb_host.rts);
    CHECK(usb_host.coding_calls == 2);

    /* The host closing the port is DTR going from set to clear: told once per close. RTS
     * plays no part (a program may raise DTR alone). */
    CHECK(usb_rx_host_open());
    CHECK(!usb_rx_host_gone());
    usb_host.line_state = 0x01;                 /* RTS dropped, DTR still set: still open */
    usb_rx_poll();
    CHECK(usb_rx_host_open());
    CHECK(!usb_rx_host_gone());
    usb_host.line_state = 0x00;
    CHECK(!usb_rx_host_gone());                 /* not before the poll sees it */
    usb_rx_poll();
    CHECK(!usb_rx_host_open());
    CHECK(usb_rx_host_gone());
    CHECK(!usb_rx_host_gone());                 /* once */
    usb_rx_poll();
    CHECK(!usb_rx_host_gone());
    usb_host.line_state = 0x02;                 /* RTS alone opens nothing and closes nothing */
    usb_rx_poll();
    usb_host.line_state = 0x00;
    usb_rx_poll();
    CHECK(!usb_rx_host_gone());
    usb_host.line_state = 0x01;                 /* a DTR-only program opens and closes */
    usb_rx_poll();
    CHECK(usb_rx_host_open());
    usb_host.line_state = 0x00;
    usb_rx_poll();
    CHECK(usb_rx_host_gone());
}

int main(void)
{
    printf("[usb]\n");
    the_ring_is_made_with_the_size_given();
    a_fast_host_gets_every_byte_in_pieces_of_64();
    a_slow_host_still_gets_the_whole_piece();
    with_no_host_the_queue_is_thrown_away();
    slow_writes_are_timed();
    reading_takes_every_waiting_packet();
    line_changes_reach_the_core_once_each();
    TEST_DONE();
}
