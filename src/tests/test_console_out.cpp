/******************************************************************************
** PC tests of common/console_out.cpp: where text and control frames for the  **
** host leave both firmwares.                                                 **
**                                                                            **
** The real USB send code (common/usb_tx_task.cpp) runs under it against the  **
** scripted host (stubs/USBCDC.h), and the test reads back what reached the   **
** host with the library's own frame decoder. The two things each firmware    **
** provides are played here: whether a person has the text console, and the   **
** numbers of a STAT frame.                                                   **
******************************************************************************/

#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#include "Arduino.h"
#include "USBCDC.h"
#include "board_idf.h"
#include "console_out.h"
#include "libhdlc/byte_frame.h"
#include "libhdlc/control_frame.h"
#include "test_util.h"
#include "usb_tx_task.h"

/* ---- the firmware's side, played by the test ---- */
static bool s_text_console = false;
static bool s_question_open = false;
static uint32_t s_stat_first = 0;

bool host_input_text_console(void) { return s_text_console; }
bool board_ask_active(void) { return s_question_open; }

void stat_fields_fill(uint32_t *fields)
{
    /* Every field must arrive zeroed; the firmware steps over the ones it does not have. */
    for (int i = 0; i < CONSOLE_OUT_STAT_FIELDS; i++)
    {
        if (fields[i] != 0u)
        {
            s_test_failures++;
            printf("  FAIL: STAT field %d was not zero on entry\n", i);
        }
    }
    fields[0] = s_stat_first;
    fields[16] = 0xA1B2C3D4u;
    fields[CONSOLE_OUT_STAT_FIELDS - 1] = 77u;
}

/* ---- reading what reached the host ---- */
struct Got
{
    uint8_t type, id, flags;
    std::string payload;
};

/* Send everything queued to the host and split what it got into control frames. Bytes
 * outside frames (text) are returned in *loose. */
static std::vector<Got> host_frames(std::string *loose = NULL)
{
    static uint8_t buf[BYTE_FRAME_MAX];
    byte_frame_decoder dec;
    std::vector<Got> out;

    usb_host.got.clear();
    while (usb_tx_task_step() > 0)
    {
    }
    byte_frame_decoder_init(&dec, buf, sizeof buf);
    for (size_t i = 0; i < usb_host.got.size(); i++)
    {
        if (byte_frame_decoder_feed(&dec, (uint8_t)usb_host.got[i]))
        {
            control_frame cf;
            CHECK(control_frame_parse(dec.buffer, dec.length, &cf));
            Got g;
            g.type = cf.type;
            g.id = cf.id;
            g.flags = cf.flags;
            g.payload.assign((const char *)cf.payload, (size_t)cf.payload_len);
            out.push_back(g);
        }
    }
    if (loose != NULL)
    {
        *loose = usb_host.got;
    }
    return out;
}

static void fresh(void)
{
    usb_host.reset();
    s_text_console = false;
    s_question_open = false;
    console_out_init();
    (void)host_frames();   /* nothing left over from the test before */
    usb_host.reset();
}

/* A command's answer in a control frame: REPLY frames with the request's id, the last one
 * marked LAST, and marked ERROR when the command was refused. */
static void an_answer_goes_out_as_reply_frames(void)
{
    console_out_stats before, after;

    fresh();
    console_out_get_stats(&before);
    CHECK(!console_out_in_reply());
    console_out_reply_begin(9);
    CHECK(console_out_in_reply());
    console_out_print("Baud rate ");
    console_out_printf("set to %d", 38400);
    console_out_println();
    console_out_text("xy", 2);
    console_out_reply_end(false);
    CHECK(!console_out_in_reply());

    std::vector<Got> f = host_frames();
    CHECK(f.size() == 1u);
    if (f.size() == 1u)
    {
        CHECK(f[0].type == CONTROL_FRAME_REPLY);
        CHECK(f[0].id == 9);
        CHECK(f[0].flags == CONTROL_FRAME_FLAG_LAST);
        CHECK(f[0].payload == "Baud rate set to 38400\r\nxy");
    }
    CHECK(usb_host.writes > 0);
    console_out_get_stats(&after);
    CHECK(after.replies - before.replies == 1u);

    /* Refused: the same, with the ERROR flag (the host reads it, not the words). */
    console_out_reply_begin(10);
    console_out_print("No such command");
    console_out_reply_end(true);
    f = host_frames();
    CHECK(f.size() == 1u);
    if (f.size() == 1u)
    {
        CHECK(f[0].id == 10);
        CHECK(f[0].flags == (CONTROL_FRAME_FLAG_LAST | CONTROL_FRAME_FLAG_ERROR));
    }

    /* An answer with no text still ends: one empty frame with LAST. */
    console_out_reply_begin(11);
    console_out_reply_end(false);
    f = host_frames();
    CHECK(f.size() == 1u);
    if (f.size() == 1u)
    {
        CHECK(f[0].payload.empty() && f[0].flags == CONTROL_FRAME_FLAG_LAST);
    }

    /* reply_end with no reply open sends nothing. */
    console_out_reply_end(false);
    CHECK(host_frames().empty());

    /* A command that goes quiet for seconds sends what it has said first: a piece that is
     * not the last, so the host knows the answer has begun. The rest follows numbered on. */
    console_out_reply_push();                                /* no reply open: nothing */
    CHECK(host_frames().empty());
    console_out_reply_begin(12);
    console_out_reply_push();                                /* nothing said yet: nothing */
    CHECK(host_frames().empty());
    console_out_print("Looking ...\r\n");
    console_out_reply_push();
    f = host_frames();
    CHECK(f.size() == 1u);
    if (f.size() == 1u)
    {
        CHECK(f[0].type == CONTROL_FRAME_REPLY && f[0].id == 12);
        CHECK(f[0].flags == 0);                              /* piece 0, not the last */
        CHECK(f[0].payload == "Looking ...\r\n");
    }
    console_out_reply_push();                                /* already sent: nothing twice */
    CHECK(host_frames().empty());
    console_out_print("Net_A\r\n");
    console_out_reply_end(false);
    f = host_frames();
    CHECK(f.size() == 1u);
    if (f.size() == 1u)
    {
        CHECK(f[0].flags == ((1u << CONTROL_FRAME_CHUNK_SHIFT) | CONTROL_FRAME_FLAG_LAST));
        CHECK(f[0].payload == "Net_A\r\n");
    }
}

/* A long answer leaves in pieces of CONSOLE_OUT_CHUNK bytes, numbered in the flags; only
 * the last piece carries LAST. Nothing is lost or doubled at the joins. */
static void a_long_answer_is_cut_in_numbered_pieces(void)
{
    std::string text;

    fresh();
    for (int i = 0; i < 1300; i++)
    {
        text.push_back((char)('a' + i % 26));
    }
    console_out_reply_begin(3);
    console_out_text(text.data(), 700);
    console_out_text(text.data() + 700, 600);
    console_out_reply_end(false);

    std::vector<Got> f = host_frames();
    CHECK(f.size() == 3u);
    if (f.size() == 3u)
    {
        CHECK(f[0].payload.size() == (size_t)CONSOLE_OUT_CHUNK);
        CHECK(f[1].payload.size() == (size_t)CONSOLE_OUT_CHUNK);
        CHECK(f[2].payload.size() == (size_t)(1300 - 2 * CONSOLE_OUT_CHUNK));
        CHECK(f[0].payload + f[1].payload + f[2].payload == text);
        CHECK(f[0].flags == (uint8_t)(0u << CONTROL_FRAME_CHUNK_SHIFT));
        CHECK(f[1].flags == (uint8_t)(1u << CONTROL_FRAME_CHUNK_SHIFT));
        CHECK(f[2].flags == (uint8_t)((2u << CONTROL_FRAME_CHUNK_SHIFT) | CONTROL_FRAME_FLAG_LAST));
        CHECK(f[0].id == 3 && f[1].id == 3 && f[2].id == 3);
    }
}

/* Text that is not a command's answer: on the port only while a person has the text
 * console. While the port carries frames it is thrown away, in both firmwares (Ronny,
 * 2026-12-25), so a program never gets text between frames. */
static void loose_text_only_reaches_a_person(void)
{
    std::string loose;

    fresh();
    console_out_println("line for nobody");
    console_out_printf("%d", 5);
    CHECK(host_frames(&loose).empty());
    CHECK(loose.empty());
    CHECK(usb_host.writes == 0);

    s_text_console = true;
    console_out_println("hello");
    console_out_print("a");
    console_out_text("bc", 2);
    CHECK(usb_host.got == "hello\r\nabc");
}

/* Log lines: text for a person (up to DEBUG, or higher when asked for); LOG frames for a
 * program, and only at the level it set (off until it asks). */
static void log_lines_follow_the_level(void)
{
    console_out_stats before, after;

    fresh();
    console_out_get_stats(&before);
    console_out_log(CONTROL_FRAME_LOG_ERROR, "nobody asked %d", 1);
    CHECK(host_frames().empty());               /* level OFF at start */

    g_console_out_log_level = CONTROL_FRAME_LOG_INFO;
    stub_set_millis(0x01020304ul);
    console_out_log(CONTROL_FRAME_LOG_INFO, "line %s", "up");
    console_out_log(CONTROL_FRAME_LOG_DEBUG, "too detailed");
    std::vector<Got> f = host_frames();
    CHECK(f.size() == 1u);
    if (f.size() == 1u)
    {
        CHECK(f[0].type == CONTROL_FRAME_LOG);
        /* level, then the time since start as four bytes, low byte first, then the text */
        CHECK(f[0].payload[0] == (char)CONTROL_FRAME_LOG_INFO);
        CHECK(f[0].payload.substr(1, 4) == std::string("\x04\x03\x02\x01", 4));
        CHECK(f[0].payload.substr(5) == "line up");
    }
    console_out_get_stats(&after);
    CHECK(after.logs - before.logs == 1u);

    /* A person at the text console: text with a line end, no frame. */
    s_text_console = true;
    g_console_out_log_level = CONTROL_FRAME_LOG_OFF;
    usb_host.got.clear();
    console_out_log(CONTROL_FRAME_LOG_DEBUG, "seen %d", 7);
    console_out_log(CONTROL_FRAME_LOG_TRACE, "not seen");
    CHECK(usb_host.got == "seen 7\r\n");
    g_console_out_log_level = CONTROL_FRAME_LOG_TRACE;
    usb_host.got.clear();
    console_out_log(CONTROL_FRAME_LOG_TRACE, "now seen");
    CHECK(usb_host.got == "now seen\r\n");
}

/* Events: none before the program says HELLO, because a program that never does (nd100x,
 * RetroCore) takes every frame on the port as line traffic. After the port closes, none
 * again until the next HELLO. */
static void events_wait_for_hello(void)
{
    fresh();
    console_out_event(CONTROL_FRAME_EVENT_WIFI_UP, "ip=1.2.3.4");
    CHECK(host_frames().empty());

    console_out_host_hello();
    console_out_event(CONTROL_FRAME_EVENT_WIFI_UP, "ip=1.2.3.4");
    console_out_event(CONTROL_FRAME_EVENT_WIFI_DOWN, NULL);
    std::vector<Got> f = host_frames();
    CHECK(f.size() == 2u);
    if (f.size() == 2u)
    {
        CHECK(f[0].type == CONTROL_FRAME_EVENT);
        CHECK(f[0].payload == std::string(1, (char)CONTROL_FRAME_EVENT_WIFI_UP) + "ip=1.2.3.4");
        CHECK(f[1].payload == std::string(1, (char)CONTROL_FRAME_EVENT_WIFI_DOWN));
    }

    /* The host closed the port (or a new program says HELLO: reset comes first). */
    g_console_out_log_level = CONTROL_FRAME_LOG_DEBUG;
    g_console_out_stat_period_ms = 500;
    console_out_host_reset();
    CHECK(g_console_out_log_level == CONTROL_FRAME_LOG_OFF);
    CHECK(g_console_out_stat_period_ms == 0);
    console_out_event(CONTROL_FRAME_EVENT_WIFI_UP, "x");
    CHECK(host_frames().empty());

    /* A person at the text console sees events as lines, HELLO or not, except while a
     * question waits for its answer. */
    s_text_console = true;
    usb_host.got.clear();
    console_out_event(17, "joined");
    CHECK(usb_host.got == "[event 17] joined\r\n");
    s_question_open = true;
    usb_host.got.clear();
    console_out_event(17, "joined");
    CHECK(usb_host.got.empty());
}

/* STAT: the firmware's 50 numbers, four bytes each, low byte first; nothing in the text
 * console. */
static void stat_carries_the_firmwares_numbers(void)
{
    fresh();
    s_stat_first = 0x00010203u;
    console_out_stat_push();
    std::vector<Got> f = host_frames();
    CHECK(f.size() == 1u);
    if (f.size() == 1u)
    {
        const std::string &p = f[0].payload;
        CHECK(f[0].type == CONTROL_FRAME_STAT);
        CHECK(p.size() == (size_t)(4 * CONSOLE_OUT_STAT_FIELDS));
        CHECK(p.substr(0, 4) == std::string("\x03\x02\x01\x00", 4));
        CHECK(p.substr(4 * 16, 4) == std::string("\xD4\xC3\xB2\xA1", 4));
        CHECK(p.substr(4 * 1, 4) == std::string(4, '\0'));
        CHECK(p.substr(4 * (CONSOLE_OUT_STAT_FIELDS - 1), 4) == std::string("\x4D\x00\x00\x00", 4));
    }
    s_text_console = true;
    console_out_stat_push();
    CHECK(host_frames().empty());
}

/* A frame that does not fit in the USB ring is dropped whole and counted; one longer than
 * a reply piece is refused. Nothing waits. */
static void a_full_ring_drops_and_counts(void)
{
    static uint8_t big[CONSOLE_OUT_CHUNK + 1];
    console_out_stats before, after;
    int sent = 0;

    fresh();
    console_out_get_stats(&before);
    CHECK(!console_out_send_frame(CONTROL_FRAME_LOG, 0, 0, big, CONSOLE_OUT_CHUNK + 1));
    console_out_get_stats(&after);
    CHECK(after.dropped - before.dropped == 1u);

    memset(big, 0x41, sizeof big);
    while (console_out_send_frame(CONTROL_FRAME_LOG, 0, 0, big, CONSOLE_OUT_CHUNK) && sent < 100)
    {
        sent++;
    }
    CHECK(sent > 0 && sent < 100);              /* the ring (2048 here) filled */
    console_out_get_stats(&after);
    CHECK(after.dropped - before.dropped == 2u);
    CHECK(host_frames().size() == (size_t)sent);   /* the ones that fitted arrive whole */
}

/* Capture: text printed by the calling task goes into a buffer instead of the port (a USB
 * command run for a telnet user); another task's text is not caught. */
static void capture_takes_the_calling_tasks_text(void)
{
    char buf[16];
    int other_task;
    TaskHandle_t me = stub_current_task;

    fresh();
    s_text_console = true;
    console_out_capture_begin(buf, sizeof buf);
    console_out_print("abc");
    stub_current_task = &other_task;
    console_out_print("XYZ");                   /* the other task: to the port */
    stub_current_task = me;
    console_out_print("0123456789ABCDEFGH");    /* more than fits: cut, still terminated */
    CHECK(console_out_capture_end() == 15u);
    CHECK(strcmp(buf, "abc0123456789AB") == 0);
    CHECK(usb_host.got == "XYZ");
    console_out_print("after");
    CHECK(usb_host.got == "XYZafter");
}

/* RESET's flush: an open answer is closed with LAST. */
static void flush_closes_an_open_answer(void)
{
    fresh();
    console_out_reply_begin(4);
    console_out_print("Restarting");
    /* The send task does not run here, so the ring stays full: flush gives up after 200 ms
     * (vTaskDelay moves the test clock) and flushes the port. */
    unsigned long t0 = millis();
    console_out_flush();
    CHECK(millis() - t0 >= 200u && millis() - t0 < 300u);
    CHECK(usb_host.flushes == 1);
    CHECK(!console_out_in_reply());
    std::vector<Got> f = host_frames();
    CHECK(f.size() == 1u);
    if (f.size() == 1u)
    {
        CHECK(f[0].payload == "Restarting" && f[0].flags == CONTROL_FRAME_FLAG_LAST);
    }
}

int main(void)
{
    printf("[console_out]\n");
    usb_tx_task_init(2048, false);
    an_answer_goes_out_as_reply_frames();
    a_long_answer_is_cut_in_numbered_pieces();
    loose_text_only_reaches_a_person();
    log_lines_follow_the_level();
    events_wait_for_hello();
    stat_carries_the_firmwares_numbers();
    a_full_ring_drops_and_counts();
    capture_takes_the_calling_tasks_text();
    flush_closes_an_open_answer();
    TEST_DONE();
}
