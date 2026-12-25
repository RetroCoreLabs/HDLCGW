/******************************************************************************
** PC tests of common/host_input.cpp: what the PC sends on the USB port, for  **
** both firmwares.                                                            **
**                                                                            **
** A scripted PC (stubs/USBCDC.h) sends control frames and keystrokes; the    **
** real receive code (common/usb_rx.cpp), text-output code                    **
** (common/console_out.cpp) and USB send code (common/usb_tx_task.cpp) run    **
** with it, and the test reads back what reached the PC. Played here: a       **
** firmware's table (host_input_config) and the board's questions (board.h).  **
******************************************************************************/

#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#include "Arduino.h"
#include "USBCDC.h"
#include "board.h"
#include "board_idf.h"
#include "console_out.h"
#include "host_input.h"
#include "usb_rx.h"
#include "libhdlc/byte_frame.h"
#include "libhdlc/control_frame.h"
#include "test_util.h"
#include "usb_tx_task.h"

/* ---- the board's questions, played by the test (board.h) ---- */
static bool s_ask_on_open = false;      /* board_ask_start() has something to ask */
static int s_ask_lines_left = 0;        /* answers still wanted */
static bool s_ask_hidden = false;
static int s_ask_starts = 0, s_ask_wifis = 0;
static const board_ask_ops *s_ask_ops = NULL;
static std::vector<std::string> s_answers;
static std::string s_hello_build, s_hello_caps;
static unsigned s_hello_maxframe = 0;

bool board_ask_start(const board_ask_ops *ops)
{
    s_ask_starts++;
    s_ask_ops = ops;
    if (s_ask_on_open)
    {
        s_ask_lines_left = 2;           /* a name, then a password */
        s_ask_hidden = false;
        ops->print("Network name: ");
        return true;
    }
    return false;
}
bool board_ask_wifi(const board_ask_ops *ops)
{
    s_ask_wifis++;
    s_ask_ops = ops;
    s_ask_lines_left = 2;
    s_ask_hidden = false;
    return true;
}
bool board_ask_active(void) { return s_ask_lines_left > 0; }
bool board_ask_hidden(void) { return s_ask_hidden; }
void board_ask_answer(const char *line)
{
    s_answers.push_back(line);
    s_ask_lines_left--;
    s_ask_hidden = (s_ask_lines_left == 1);   /* the second line is the password */
}
size_t board_hello_text(const char *build, unsigned maxframe, const char *caps, char *text, size_t cap)
{
    s_hello_build = build;
    s_hello_caps = caps;
    s_hello_maxframe = maxframe;
    return (size_t)snprintf(text, cap, "name=TEST\ncaps=%s\n", caps);
}

void stat_fields_fill(uint32_t *fields) { fields[0] = 4711u; }

/* ---- a firmware's table, played by the test ---- */
static std::vector<std::string> s_lines;          /* run_line */
static bool s_line_ok = true;
static console_mode s_line_sets_mode = CONSOLE_DEBUG;
static bool s_line_changes_mode = false;
static std::vector<std::string> s_data;           /* data_frame */
static std::string s_typed, s_other;
static int s_ready = 0, s_prompts = 0, s_lost = 0;

static void ask_print(const char *text) { console_out_print(text); }
static int ask_set(const char *) { return 0; }
static void ask_join(void) {}
static const board_ask_ops ASK = { ask_print, ask_set, ask_set, ask_join, NULL, NULL };

static bool run_line(char *line)
{
    s_lines.push_back(line);
    console_out_printf("ran %s", line);
    if (s_line_changes_mode)
    {
        g_console_mode = s_line_sets_mode;
    }
    return s_line_ok;
}
static size_t state_text(char *text, size_t cap) { return (size_t)snprintf(text, cap, "wifi=on\nbaud=307200\n"); }
static bool refused(const char *line)
{
    if (strncmp(line, "NOTHERE", 7) == 0)
    {
        console_out_println("not from a frame");
        return true;
    }
    return false;
}
static void data_frame(const uint8_t *f, int len) { s_data.push_back(std::string((const char *)f, (size_t)len)); }
static void ready(void) { s_ready++; }
static void prompt(void) { s_prompts++; console_out_print("T# "); }
static void typed(char c) { s_typed += c; }
static void other(uint8_t c) { s_other += (char)c; }
static void lost(void) { s_lost++; }

/* HD: like HDLCGW (its own line editor, data frames wanted, a refused command, a third mode).
 * XM: like XMSGGW (keys to its own console, no use for data frames). */
static const host_input_config HD = {
    "cmd,log,state", "Dec 25 2026 12:00:00", 40, "*** test console ***\r\nsecond line", &ASK,
    run_line, state_text, refused, data_frame, ready, prompt, NULL, other, lost,
};
static const host_input_config XM = {
    "cmd", "build", 16, "*** xm ***", &ASK,
    run_line, state_text, NULL, NULL, ready, prompt, typed, NULL, NULL,
};

/* ---- the PC ---- */
struct Got
{
    uint8_t type, id, flags;
    std::string payload;
};

/* Everything the PC was given since the last call. */
static std::string pc_take(void)
{
    while (usb_tx_task_step() > 0)
    {
    }
    std::string got = usb_host.got;
    usb_host.got.clear();
    return got;
}

/* The same, split into control frames (the port carries frames only). */
static std::vector<Got> pc_frames(void)
{
    static uint8_t buf[BYTE_FRAME_MAX];
    byte_frame_decoder dec;
    std::vector<Got> out;
    std::string got = pc_take();

    byte_frame_decoder_init(&dec, buf, sizeof buf);
    for (size_t i = 0; i < got.size(); i++)
    {
        if (byte_frame_decoder_feed(&dec, (uint8_t)got[i]))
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
    return out;
}

/* The PC writes bytes; the firmware reads them in one pass. */
static void pc_sends(const std::string &bytes)
{
    usb_host.packets.push_back(bytes);
    host_input_pass();
}

/* A control frame as the PC sends it: built and byte-stuffed by the library. */
static std::string control(uint8_t type, uint8_t id, const std::string &payload)
{
    static uint8_t raw[BYTE_FRAME_MAX], wire[2 + 2 * BYTE_FRAME_MAX];
    int n = control_frame_build(type, id, 0, (const uint8_t *)payload.data(), (int)payload.size(), raw);
    CHECK(n > 0);
    int w = byte_frame_encode(raw, n, wire);
    return std::string((const char *)wire, (size_t)w);
}

/* A frame that is not a control frame, byte-stuffed. (Not named "data": a call with a
 * std::string would pick the standard library's std::data instead.) */
static std::string other_frame(const std::string &frame)
{
    static uint8_t wire[2 + 2 * BYTE_FRAME_MAX];
    int w = byte_frame_encode((const uint8_t *)frame.data(), (int)frame.size(), wire);
    return std::string((const char *)wire, (size_t)w);
}

static void fresh(const host_input_config *cfg)
{
    usb_host.reset();
    stub_set_millis(1000);
    s_ask_on_open = false;
    s_ask_lines_left = 0;
    s_ask_hidden = false;
    s_ask_starts = s_ask_wifis = 0;
    s_answers.clear();
    s_lines.clear();
    s_line_ok = true;
    s_line_changes_mode = false;
    s_data.clear();
    s_typed.clear();
    s_other.clear();
    s_ready = s_prompts = s_lost = 0;
    g_console_mode = CONSOLE_FORWARDING;
    console_out_init();
    console_out_host_reset();
    host_input_init(cfg);
    host_input_begin();
    (void)pc_take();
}

/* Opens the text console the way a person does. */
static void esc_esc_esc(void)
{
    pc_sends("\x1b\x1b\x1b");
}

/* HELLO: the firmware says what it is, with its own caps and build, and from then on events
 * go to this program. COMMAND, STATE, PING and the rest are answered as the protocol says. */
static void control_frames_are_answered(void)
{
    fresh(&HD);
    CHECK_EQ(usb_host.event_hooks, 2);                 /* lost host, dropped bytes */

    /* Before HELLO nobody asked for control frames: an event is not sent. */
    console_out_event(CONTROL_FRAME_EVENT_WIFI_UP, "early");
    CHECK(pc_frames().empty());

    g_console_out_log_level = 5;                        /* left over from a host before */
    pc_sends(control(CONTROL_FRAME_HELLO, 7, ""));
    std::vector<Got> f = pc_frames();
    CHECK(f.size() == 1u);
    if (f.size() == 1u)
    {
        CHECK(f[0].type == CONTROL_FRAME_HELLO_REPLY && f[0].id == 7 && f[0].flags == CONTROL_FRAME_FLAG_LAST);
        CHECK(f[0].payload == std::string(1, (char)CONTROL_FRAME_VERSION) + "name=TEST\ncaps=cmd,log,state\n");
    }
    CHECK(s_hello_build == "Dec 25 2026 12:00:00" && s_hello_caps == "cmd,log,state");
    CHECK_EQ((int)s_hello_maxframe, GW_FRAME_MAX);
    CHECK_EQ((int)g_console_out_log_level, 0);          /* a fresh host session starts quiet */
    console_out_event(CONTROL_FRAME_EVENT_WIFI_UP, "now");
    f = pc_frames();
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_EVENT);

    /* COMMAND: the line is run, its text comes back, ERROR says "not carried out". */
    pc_sends(control(CONTROL_FRAME_COMMAND, 8, "BAUD 9600"));
    f = pc_frames();
    CHECK(s_lines.size() == 1u && s_lines[0] == "BAUD 9600");
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_REPLY && f[0].id == 8
          && f[0].flags == CONTROL_FRAME_FLAG_LAST && f[0].payload == "ran BAUD 9600");
    s_line_ok = false;
    pc_sends(control(CONTROL_FRAME_COMMAND, 9, "BAUD 1"));
    f = pc_frames();
    CHECK(f.size() == 1u && f[0].id == 9
          && f[0].flags == (CONTROL_FRAME_FLAG_LAST | CONTROL_FRAME_FLAG_ERROR));
    s_line_ok = true;

    /* A line the firmware refuses from a frame: the reason, ERROR, and it is not run. */
    pc_sends(control(CONTROL_FRAME_COMMAND, 10, "NOTHERE now"));
    f = pc_frames();
    CHECK(s_lines.size() == 2u);
    CHECK(f.size() == 1u && f[0].payload == "not from a frame\r\n"
          && f[0].flags == (CONTROL_FRAME_FLAG_LAST | CONTROL_FRAME_FLAG_ERROR));

    /* The longest line is the firmware's own number: one more is a NAK, and nothing runs. */
    pc_sends(control(CONTROL_FRAME_COMMAND, 11, std::string(40, 'a')));
    f = pc_frames();
    CHECK(s_lines.size() == 3u && s_lines[2] == std::string(40, 'a'));
    pc_sends(control(CONTROL_FRAME_COMMAND, 12, std::string(41, 'a')));
    f = pc_frames();
    CHECK(s_lines.size() == 3u);
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_NAK && f[0].id == 12
          && f[0].payload == std::string(1, (char)CONTROL_FRAME_NAK_BAD_LENGTH));

    /* STATE: the firmware's own lines. */
    pc_sends(control(CONTROL_FRAME_STATE, 13, ""));
    f = pc_frames();
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_STATE_REPLY && f[0].id == 13
          && f[0].payload == "wifi=on\nbaud=307200\n");

    /* LOG_LEVEL: one byte, 0 to trace. */
    pc_sends(control(CONTROL_FRAME_LOG_LEVEL, 14, std::string(1, (char)CONTROL_FRAME_LOG_TRACE)));
    f = pc_frames();
    CHECK_EQ((int)g_console_out_log_level, CONTROL_FRAME_LOG_TRACE);
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_REPLY
          && f[0].payload == "Log level " + std::to_string((int)CONTROL_FRAME_LOG_TRACE));
    g_console_out_log_level = 0;                        /* no log frames in what follows */
    pc_sends(control(CONTROL_FRAME_LOG_LEVEL, 15, std::string(1, (char)(CONTROL_FRAME_LOG_TRACE + 1))));
    f = pc_frames();
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_NAK);
    CHECK_EQ((int)g_console_out_log_level, 0);
    pc_sends(control(CONTROL_FRAME_LOG_LEVEL, 16, "ab"));
    f = pc_frames();
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_NAK);

    /* PING: an empty REPLY. A type nobody knows: NAK with that reason. */
    pc_sends(control(CONTROL_FRAME_PING, 17, ""));
    f = pc_frames();
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_REPLY && f[0].id == 17 && f[0].payload.empty()
          && f[0].flags == CONTROL_FRAME_FLAG_LAST);
    pc_sends(control(0x7Au, 18, ""));
    f = pc_frames();
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_NAK && f[0].id == 18
          && f[0].payload == std::string(1, (char)CONTROL_FRAME_NAK_UNKNOWN_TYPE));
}

/* STAT_PUSH: the numbers come by themselves every so many ms, never faster than every 100. */
static void stat_push_timer(void)
{
    fresh(&HD);
    pc_sends(control(CONTROL_FRAME_HELLO, 1, ""));
    (void)pc_frames();

    pc_sends(control(CONTROL_FRAME_STAT_PUSH, 2, std::string("\x20\x00", 2)));   /* 32 ms asked */
    std::vector<Got> f = pc_frames();
    CHECK(f.size() == 1u && f[0].payload == "Stat push every 100 ms");
    CHECK_EQ((int)g_console_out_stat_period_ms, 100);
    stub_set_millis(millis() + 99);
    host_input_housekeeping();
    CHECK(pc_frames().empty());
    stub_set_millis(millis() + 1);
    host_input_housekeeping();
    host_input_housekeeping();
    f = pc_frames();
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_STAT);       /* once per period */
    stub_set_millis(millis() + 100);
    host_input_housekeeping();
    CHECK(pc_frames().size() == 1u);

    pc_sends(control(CONTROL_FRAME_STAT_PUSH, 3, std::string("\xE8\x03", 2)));   /* 1000 ms */
    f = pc_frames();
    CHECK(f.size() == 1u && f[0].payload == "Stat push every 1000 ms");
    pc_sends(control(CONTROL_FRAME_STAT_PUSH, 4, std::string("\x00\x00", 2)));   /* off */
    (void)pc_frames();
    CHECK_EQ((int)g_console_out_stat_period_ms, 0);
    stub_set_millis(millis() + 5000);
    host_input_housekeeping();
    CHECK(pc_frames().empty());
    pc_sends(control(CONTROL_FRAME_STAT_PUSH, 5, "x"));
    f = pc_frames();
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_NAK
          && f[0].payload == std::string(1, (char)CONTROL_FRAME_NAK_BAD_LENGTH));
}

/* A frame that is not a control frame is the firmware's: HDLCGW takes it (for the line),
 * XMSGGW has no use for one and counts it. */
static void a_data_frame_is_the_firmwares(void)
{
    std::string frame("\x01\x3f\x00\x64\x2e\x09", 6);

    fresh(&HD);
    uint32_t before = host_input_dropped();
    pc_sends(other_frame(frame));
    CHECK(s_data.size() == 1u && s_data[0] == frame);
    CHECK(host_input_dropped() == before);
    CHECK(pc_frames().empty());
    /* Two frames and a control frame in one write, split anywhere. */
    std::string all = other_frame(frame) + control(CONTROL_FRAME_PING, 3, "") + other_frame(std::string("\x09\x00zz", 4));
    usb_host.packets.push_back(all.substr(0, 5));
    usb_host.packets.push_back(all.substr(5));
    host_input_pass();
    CHECK(s_data.size() == 3u && s_data[2] == std::string("\x09\x00zz", 4));
    CHECK(pc_frames().size() == 1u);

    fresh(&XM);
    before = host_input_dropped();
    pc_sends(other_frame(frame));
    pc_sends(other_frame(frame));
    CHECK(s_data.empty());
    CHECK(host_input_dropped() == before + 2u);
}

/* ESC ESC ESC between frames opens the text console for a person. */
static void the_hatch(void)
{
    fresh(&HD);
    /* Two, then something else: not the hatch, and the count starts again. */
    pc_sends("\x1b\x1b");
    CHECK(g_console_mode == CONSOLE_FORWARDING);
    pc_sends(control(CONTROL_FRAME_PING, 1, ""));
    pc_sends("\x1b\x1b");
    CHECK(g_console_mode == CONSOLE_FORWARDING);
    CHECK_EQ(s_ask_starts, 0);
    (void)pc_take();

    pc_sends("\x1b");
    CHECK(g_console_mode == CONSOLE_DEBUG);
    CHECK(host_input_text_console());
    CHECK_EQ(s_ask_starts, 1);
    CHECK(s_ask_ops == &ASK);
    CHECK_EQ(s_ready, 1);                              /* nothing to ask: ready at once */
    std::string text = pc_take();
    CHECK(text.find("*** test console ***\r\nsecond line\r\n") == 0);
    CHECK(text.find("DEBUG") != std::string::npos);    /* the mode change is told, as text now */

    /* ESC inside a frame is data, not the hatch. */
    fresh(&HD);
    std::string frame = std::string("\x01\x02", 2) + "\x1b\x1b\x1b\x1b" + "end";
    pc_sends(other_frame(frame));
    CHECK(g_console_mode == CONSOLE_FORWARDING);
    CHECK(s_data.size() == 1u && s_data[0] == frame);

    /* The same with the ESC bytes sent bare inside a frame (a PC that does not escape them):
     * a frame has started, so they do not open the console. */
    fresh(&HD);
    pc_sends(std::string("\x7e" "AB\x1b\x1b\x1b\x1b" "CD\x7e"));
    CHECK(g_console_mode == CONSOLE_FORWARDING);
    CHECK_EQ(s_ask_starts, 0);
    CHECK(s_data.size() == 1u);

    /* Something is missing: the board asks, and "ready" waits until it has its answers. */
    fresh(&HD);
    s_ask_on_open = true;
    esc_esc_esc();
    CHECK(g_console_mode == CONSOLE_DEBUG);
    CHECK_EQ(s_ready, 0);
    text = pc_take();
    CHECK(text.find("Network name: ") != std::string::npos);
    CHECK(text.find("[event") == std::string::npos);   /* no event line under a question */
}

/* The line editor (HDLCGW's command line, and the answers to the board's questions in both). */
static void the_line_editor(void)
{
    fresh(&HD);
    esc_esc_esc();
    (void)pc_take();
    int prompts = s_prompts;

    pc_sends("STAX\bT\r");
    CHECK(s_lines.size() == 1u && s_lines[0] == "STAT");
    std::string text = pc_take();
    CHECK(text == "STAX\b \bT\r\nran STATT# ");
    CHECK_EQ(s_prompts, prompts + 1);

    /* An empty line: a new line and the prompt, nothing run. DEL erases like backspace;
     * erasing an empty line does nothing. */
    pc_sends("\r");
    CHECK(s_lines.size() == 1u);
    CHECK(pc_take() == "\r\nT# ");
    pc_sends("\b\x7f" "ab\x7f" "c\n");
    CHECK(s_lines.size() == 2u && s_lines[1] == "ac");
    CHECK(pc_take() == "ab\b \bc\r\nran acT# ");

    /* Bytes below 32 are not part of a line; bytes from 128 up are (a name in UTF-8). */
    pc_sends(std::string("a\x01\x09\x1b") + "b\xC3\xA6\r");
    CHECK(s_lines.size() == 3u && s_lines[2] == "ab\xC3\xA6");
    (void)pc_take();

    /* Too long: said so, the line is thrown away, the prompt again. */
    prompts = s_prompts;
    pc_sends(std::string(40, 'x'));
    CHECK(pc_take() == std::string(40, 'x'));
    pc_sends("y");
    text = pc_take();
    CHECK(text.find("Error: input exceeds maximum length.") != std::string::npos);
    CHECK_EQ(s_prompts, prompts + 1);
    pc_sends("OK\r");
    CHECK(s_lines.size() == 4u && s_lines[3] == "OK");
    (void)pc_take();

    /* A command that leaves the text console (EXIT): no prompt after it, the host is told
     * with a frame, and frames are read again. */
    pc_sends(control(CONTROL_FRAME_HELLO, 1, ""));     /* typed as keys here: just a junk line */
    pc_sends("\r");
    (void)pc_take();
    prompts = s_prompts;
    s_line_changes_mode = true;
    s_line_sets_mode = CONSOLE_FORWARDING;
    pc_sends("EXIT\r");
    s_line_changes_mode = false;
    CHECK(g_console_mode == CONSOLE_FORWARDING);
    CHECK_EQ(s_prompts, prompts);
    CHECK(!host_input_text_console());
    (void)pc_take();
    pc_sends(control(CONTROL_FRAME_HELLO, 2, ""));
    std::vector<Got> f = pc_frames();
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_HELLO_REPLY);
}

/* A question of the board takes the next lines; a password is echoed as stars; when the
 * questions are done the console is ready. */
static void questions_take_the_lines(void)
{
    fresh(&HD);
    s_ask_on_open = true;
    esc_esc_esc();
    (void)pc_take();

    pc_sends("My net\r");
    CHECK(s_answers.size() == 1u && s_answers[0] == "My net");
    CHECK(s_lines.empty());                             /* not run as a command */
    CHECK_EQ(s_ready, 0);
    CHECK_EQ(s_prompts, 0);                             /* no prompt under a question */
    CHECK(pc_take() == "My net\r\n");
    pc_sends("s3cret");
    CHECK(pc_take() == "******");                       /* never shown */
    pc_sends("\r");
    CHECK(s_answers.size() == 2u && s_answers[1] == "s3cret");
    CHECK_EQ(s_ready, 1);
    CHECK(!board_ask_active());
    /* After the questions the lines are commands again. */
    pc_sends("STAT\r");
    CHECK(s_lines.size() == 1u && s_lines[0] == "STAT");

    /* An empty answer skips the question; it is still handed over. */
    fresh(&HD);
    s_ask_on_open = true;
    esc_esc_esc();
    pc_sends("\r");
    CHECK(s_answers.size() == 1u && s_answers[0].empty());

    /* WIFI SETUP: only with the text console open. */
    fresh(&HD);
    CHECK(!host_input_wifi_setup());
    CHECK_EQ(s_ask_wifis, 0);
    esc_esc_esc();
    CHECK(host_input_wifi_setup());
    CHECK_EQ(s_ask_wifis, 1);
    CHECK(s_ask_ops == &ASK);
    pc_sends("Cafe\r");
    CHECK(s_answers.size() == 1u && s_answers[0] == "Cafe");
}

/* A firmware with a console of its own (XMSGGW): its keys go there; the questions still
 * use this file's editor. */
static void keys_for_the_firmwares_own_console(void)
{
    fresh(&XM);
    esc_esc_esc();
    CHECK_EQ(s_ready, 1);
    (void)pc_take();
    pc_sends("who\r\x03");
    CHECK(s_typed == "who\r\x03");                      /* every key, untouched */
    CHECK(s_lines.empty());
    CHECK(pc_take().empty());                           /* no echo from here */

    fresh(&XM);
    s_ask_on_open = true;
    esc_esc_esc();
    CHECK_EQ(s_ready, 0);
    pc_sends("Net\r");
    CHECK(s_typed.empty());
    CHECK(s_answers.size() == 1u && s_answers[0] == "Net");
    pc_sends("pw\r");
    CHECK_EQ(s_ready, 1);                               /* now the firmware's console takes over */
    pc_sends("x");
    CHECK(s_typed == "x");
}

/* The third use of the port (HDLCGW's packet generator) gets its bytes; a firmware without
 * one drops them. A change of mode is told to the host. */
static void other_mode_and_mode_changes(void)
{
    fresh(&HD);
    pc_sends(control(CONTROL_FRAME_HELLO, 1, ""));
    (void)pc_frames();
    g_console_mode = CONSOLE_PACKET_GEN;
    pc_sends("abc");
    CHECK(s_other == "abc");
    CHECK(s_data.empty() && s_lines.empty());
    (void)pc_take();

    /* The firmware changed the mode at another time and says so. Half a frame from before
     * the other mode is forgotten: it must not come out glued to the next frame's start. */
    g_console_mode = CONSOLE_FORWARDING;
    pc_sends("\x7e" "AB");                               /* half a frame */
    g_console_mode = CONSOLE_PACKET_GEN;
    pc_sends("typed");
    g_console_mode = CONSOLE_FORWARDING;
    host_input_mode_changed();
    std::vector<Got> f = pc_frames();
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_EVENT
          && f[0].payload == std::string(1, (char)CONTROL_FRAME_EVENT_MODE_CHANGE) + "FORWARDING");
    pc_sends(control(CONTROL_FRAME_PING, 9, ""));
    f = pc_frames();
    CHECK(f.size() == 1u && f[0].type == CONTROL_FRAME_REPLY && f[0].id == 9);
    CHECK(s_data.empty());                              /* "AB" was not delivered as a frame */

    fresh(&XM);
    g_console_mode = CONSOLE_PACKET_GEN;
    pc_sends("abc");
    CHECK(s_other.empty() && s_typed.empty());
}

/* Back in frames the decoder starts clean: half a frame from before the text console does
 * not swallow the first frame after it. */
static void frames_start_clean_after_the_console(void)
{
    fresh(&HD);
    pc_sends(control(CONTROL_FRAME_HELLO, 1, ""));
    (void)pc_frames();
    esc_esc_esc();
    (void)pc_take();
    s_line_changes_mode = true;
    s_line_sets_mode = CONSOLE_FORWARDING;
    pc_sends("EXIT\r");
    s_line_changes_mode = false;
    std::vector<Got> f = pc_frames();
    /* The line's own text went to the console; the mode change comes as a frame. */
    bool told = false;
    for (size_t i = 0; i < f.size(); i++)
    {
        told = told || (f[i].type == CONTROL_FRAME_EVENT
                        && f[i].payload == std::string(1, (char)CONTROL_FRAME_EVENT_MODE_CHANGE) + "FORWARDING");
    }
    CHECK(told);
}

/* The PC closed the port: log and stat push off, what waited for it is thrown away, and
 * the firmware is told first. */
static void the_pc_goes_away(void)
{
    fresh(&HD);
    pc_sends(control(CONTROL_FRAME_HELLO, 1, ""));
    pc_sends(control(CONTROL_FRAME_STAT_PUSH, 2, std::string("\x64\x00", 2)));
    pc_sends(control(CONTROL_FRAME_LOG_LEVEL, 3, std::string(1, (char)CONTROL_FRAME_LOG_INFO)));
    (void)pc_frames();
    console_out_event(CONTROL_FRAME_EVENT_WIFI_UP, "waiting for a PC that left");
    CHECK(ring_buffer_length(&g_usb_tx_buffer) > 0);

    host_input_housekeeping();
    CHECK_EQ(s_lost, 0);                                /* nothing happened yet */
    usb_host.fire_disconnected();
    CHECK_EQ(s_lost, 0);                                /* the event only leaves a mark */
    host_input_housekeeping();
    CHECK_EQ(s_lost, 1);
    CHECK_EQ((int)g_console_out_log_level, CONTROL_FRAME_LOG_OFF);
    CHECK_EQ((int)g_console_out_stat_period_ms, 0);
    CHECK_EQ(ring_buffer_length(&g_usb_tx_buffer), 0);
    host_input_housekeeping();
    CHECK_EQ(s_lost, 1);                                /* once */
    /* The next program must say HELLO before it gets events. */
    console_out_event(CONTROL_FRAME_EVENT_WIFI_UP, "nobody asked");
    CHECK(pc_frames().empty());
}

/* A program that raises DTR alone (no RTS) never gets the core's "disconnected" event; the
 * DTR line going down is what tells that it left. One close is one loss, also when both
 * reports come. */
static void the_pc_goes_away_dtr_only(void)
{
    fresh(&HD);
    usb_host.line_state = 0x01;
    usb_rx_poll();
    pc_sends(control(CONTROL_FRAME_HELLO, 1, ""));
    pc_sends(control(CONTROL_FRAME_LOG_LEVEL, 2, std::string(1, (char)CONTROL_FRAME_LOG_INFO)));
    (void)pc_frames();
    host_input_housekeeping();
    CHECK_EQ(s_lost, 0);

    usb_host.line_state = 0x00;                         /* the port is closed */
    usb_rx_poll();
    host_input_housekeeping();
    CHECK_EQ(s_lost, 1);
    CHECK_EQ((int)g_console_out_log_level, CONTROL_FRAME_LOG_OFF);
    usb_host.fire_disconnected();                       /* the core's report of the same close */
    host_input_housekeeping();
    CHECK_EQ(s_lost, 1);                                /* not a second loss */
    console_out_event(CONTROL_FRAME_EVENT_WIFI_UP, "nobody asked");
    CHECK(pc_frames().empty());

    /* The next program opens, says HELLO, and its own close counts again. */
    usb_host.line_state = 0x03;
    usb_rx_poll();
    host_input_housekeeping();
    pc_sends(control(CONTROL_FRAME_HELLO, 3, ""));
    (void)pc_frames();
    console_out_event(CONTROL_FRAME_EVENT_WIFI_UP, "for the new one");
    CHECK(!pc_frames().empty());
    usb_host.fire_disconnected();                       /* the event first this time */
    host_input_housekeeping();
    CHECK_EQ(s_lost, 2);
    usb_host.line_state = 0x00;
    usb_rx_poll();
    host_input_housekeeping();
    CHECK_EQ(s_lost, 2);                                /* the DTR report of the same close */

    /* A program that opens and closes without sending a byte is a loss of its own. */
    usb_host.line_state = 0x01;
    usb_rx_poll();
    host_input_housekeeping();
    usb_host.line_state = 0x00;
    usb_rx_poll();
    host_input_housekeeping();
    CHECK_EQ(s_lost, 3);

    /* A program that raises no line at all is known only by its bytes: each time it has
     * sent something, the core's event (the cable went) counts again. */
    usb_host.fire_disconnected();
    host_input_housekeeping();
    CHECK_EQ(s_lost, 3);                                /* nobody came in between */
    pc_sends(control(CONTROL_FRAME_HELLO, 4, ""));
    (void)pc_frames();
    usb_host.fire_disconnected();
    host_input_housekeeping();
    CHECK_EQ(s_lost, 4);
}

/* The numbers STAT shows about the port. */
static void counters_and_timing(void)
{
    fresh(&HD);
    uint32_t bytes = host_input_usb_rx_bytes();
    uint32_t dropped = host_input_usb_rx_dropped();
    uint32_t gaps = host_input_read_gaps_over_limit();
    uint32_t us = host_input_us();

    /* At most 256 bytes a pass, so the caller's other work is never held off. */
    usb_host.packets.push_back(std::string(200, '\xff'));
    usb_host.packets.push_back(std::string(200, '\xff'));
    host_input_pass();
    CHECK(host_input_usb_rx_bytes() - bytes == 256u);
    host_input_pass();
    CHECK(host_input_usb_rx_bytes() - bytes == 400u);

    usb_host.fire_rx_overflow(17);
    usb_host.fire_rx_overflow(3);
    CHECK(host_input_usb_rx_dropped() - dropped == 20u);

    /* The time between two reads: 10 ms or less is fine, more is counted, the longest kept. */
    stub_set_millis(millis() + 10);
    host_input_pass();
    CHECK(host_input_read_gaps_over_limit() == gaps);
    stub_set_millis(millis() + 11);
    host_input_pass();
    CHECK(host_input_read_gaps_over_limit() == gaps + 1u);
    stub_set_millis(millis() + 250);
    host_input_pass();
    CHECK(host_input_read_gaps_over_limit() == gaps + 2u);
    CHECK(host_input_read_gap_max_us() >= 250000u);
    /* The time a pass takes is added up (the scripted write below lasts 7 ms). */
    us = host_input_us();
    pc_sends(control(CONTROL_FRAME_HELLO, 1, ""));
    CHECK(host_input_us() >= us);

    /* A frame longer than the board takes is dropped and counted. */
    uint32_t overlong = host_input_overlong();
    pc_sends(other_frame(std::string((size_t)GW_FRAME_MAX + 1u, 'z')).substr(0, 200));
    for (int i = 0; i < 40; i++)
    {
        usb_host.packets.push_back(std::string(250, 'z'));
        host_input_pass();
    }
    pc_sends("\x7e");
    CHECK(host_input_overlong() == overlong + 1u);
    CHECK_EQ((int)host_input_no_buffer(), 0);
}

int main(void)
{
    printf("[host_input]\n");
    usb_tx_task_init(8192, false);
    control_frames_are_answered();
    stat_push_timer();
    a_data_frame_is_the_firmwares();
    the_hatch();
    the_line_editor();
    questions_take_the_lines();
    keys_for_the_firmwares_own_console();
    other_mode_and_mode_changes();
    frames_start_clean_after_the_console();
    the_pc_goes_away();
    the_pc_goes_away_dtr_only();
    counters_and_timing();
    TEST_DONE();
}
