/* PC test of common/update.cpp, the real file, on the real common/board.cpp: reading the list
 * of a release, fetching the other firmware into the other slot, and every way that can go
 * wrong. The HTTPS connection (common/update_http.cpp on the chip) is the scripted stand-in
 * below; the chip's slot-write calls are stand-ins too (stubs/board_idf.*). */
#include <map>
#include <string>
#include <vector>
#include "board.h"
#include "board_idf.h"
#include "libxmsg/auth/auth_hash.h"
#include "test_util.h"
#include "update.h"

static bool has(const std::string &s, const char *part) { return s.find(part) != std::string::npos; }

/* ---- the network stand-in: what each address answers ---- */
struct Served
{
    int open_rc = 0;            /* not 0: the connection fails with this number */
    int status = 200;
    std::string body;
    long long length = -2;      /* -2: the body's own length; -1: the server does not say */
    long long break_after = -1; /* the connection breaks after this many bytes */
};
static std::map<std::string, Served> g_web;
static std::vector<std::string> g_opened;   /* every address asked for, in order */
static const Served *g_now = nullptr;
static size_t g_pos = 0;
static int g_closes = 0;
static std::string g_progress;              /* what UPDATE said half way through a fetch */

int update_http_open(const char *url, int *status, int64_t *length)
{
    g_opened.push_back(url);
    *status = 0;
    *length = -1;
    auto it = g_web.find(url);
    if (it == g_web.end())
    {
        static Served none;
        none.status = 404;
        g_now = &none;
        *status = 404;
        return 0;
    }
    if (it->second.open_rc != 0) return it->second.open_rc;
    g_now = &it->second;
    g_pos = 0;
    *status = g_now->status;
    *length = (g_now->length == -2) ? (int64_t)g_now->body.size() : (int64_t)g_now->length;
    return 0;
}

static std::string say(void);   /* UPDATE alone, below */
static void ask_while_it_runs(void);   /* UPDATE CHECK and UPDATE GET typed during a fetch, below */

int update_http_read(uint8_t *buf, int cap)
{
    if (g_now == nullptr) return -1;
    if (g_now->break_after >= 0 && (long long)g_pos >= g_now->break_after) return -1;
    size_t left = g_now->body.size() - g_pos;
    size_t n = left < (size_t)cap ? left : (size_t)cap;
    if (g_now->break_after >= 0 && (long long)(g_pos + n) > g_now->break_after) n = (size_t)(g_now->break_after - (long long)g_pos);
    memcpy(buf, g_now->body.data() + g_pos, n);
    g_pos += n;
    stub_set_millis(millis() + 100);          /* a read takes time */
    /* Half way through a big file: what does UPDATE say while it runs? */
    if (g_now->body.size() > 4000 && g_pos == 2 * UPDATE_CHUNK) { g_progress = say(); ask_while_it_runs(); }
    return (int)n;
}

void update_http_close(void)
{
    if (g_now != nullptr) g_closes++;
    g_now = nullptr;
}

/* ---- the commands, called as the command engine calls them ---- */
static std::string g_out;
static void out_print(void *, const char *text) { g_out += text; }
static const CliCall CALL = { NULL, NULL, out_print, CLI_CALL_FULL, NULL };

static const CliCommand *sub(const char *name)
{
    for (const CliCommand *c = UPDATE_SUBS; c->name != NULL; c++)
        if (strcmp(c->name, name) == 0) return c;
    return nullptr;
}
static std::string say(void)
{
    g_out.clear();
    update_show(&CALL, "");
    return g_out;
}
/* Type UPDATE <word>; when a task was made for it, run that task to its end. */
static std::string type(const char *word)
{
    int made = stub_last_task.made;
    g_out.clear();
    sub(word)->handler(&CALL, "");
    std::string first = g_out;
    if (stub_last_task.made != made) stub_last_task.fn(NULL);
    return first;
}

/* What the two commands answer when typed while a fetch runs, and whether each was carried out. */
static std::string g_get_again, g_check_meanwhile;
static bool g_get_again_failed, g_check_meanwhile_failed;
static void ask_while_it_runs(void)
{
    std::string keep = g_out;
    bool failed = false;
    CliCall call = { NULL, NULL, out_print, CLI_CALL_FULL, &failed };

    g_out.clear();
    sub("GET")->handler(&call, "");
    g_get_again = g_out;
    g_get_again_failed = failed;
    failed = false;
    g_out.clear();
    sub("CHECK")->handler(&call, "");
    g_check_meanwhile = g_out;
    g_check_meanwhile_failed = failed;
    g_out = keep;
}

/* ---- a release ---- */
static std::string hex_sha(const std::string &data)
{
    uint8_t d[AUTH_SHA256_SIZE];
    char h[2 * AUTH_SHA256_SIZE + 1];
    auth_sha256((const uint8_t *)data.data(), data.size(), d);
    for (size_t i = 0; i < sizeof d; i++) snprintf(h + 2 * i, 3, "%02x", d[i]);
    return h;
}
static std::string image(size_t size, char seed)
{
    std::string s(size, '\0');
    for (size_t i = 0; i < size; i++) s[i] = (char)(seed + i * 7 + (i >> 8));
    return s;
}
static const std::string BASE = UPDATE_BASE;
static std::string g_x;   /* XMSGGW for the S2, what HDLCGW fetches in this build */
static std::string g_h;   /* HDLCGW for the S2, what XMSGGW fetches */

static void serve_release(void)
{
    g_web.clear();
    g_opened.clear();
    g_closes = 0;
    g_progress.clear();
    g_x = image(10000, 3);
    g_h = image(7001, 9);
    std::string list = "version 0.4.0\n";
    list += "HDLCGW-esp32s2.bin " + std::to_string(g_h.size()) + " " + hex_sha(g_h) + "\n";
    list += "HDLCGW-esp32s3.bin 12 " + hex_sha("another chip") + "\n";
    list += "XMSGGW-esp32s2.bin " + std::to_string(g_x.size()) + " " + hex_sha(g_x) + "\n";
    g_web[BASE + "firmware.txt"].body = list;
    g_web[BASE + "XMSGGW-esp32s2.bin"].body = g_x;
    g_web[BASE + "HDLCGW-esp32s2.bin"].body = g_h;
}

/* A board that runs HDLCGW 0.3.5 in slot 1, WiFi joined, the release above on GitHub. */
static void board_as(board_firmware me, const char *version)
{
    stub_nvs_erase_all();
    WiFi.reset();
    WiFi.status_value = WL_CONNECTED;
    stub_ota = StubOta();
    stub_set_slot_size(0x1E0000);
    stub_pin_input[BOARD_PIN_BUTTON] = 1;
    stub_last_task.fail = false;
    stub_ota.running = (me == BOARD_FW_HDLCGW) ? 0 : 1;
    stub_ota.boot = stub_ota.running;
    board_start(me, version);
    serve_release();
}

static std::string firmware_text(void)
{
    char out[1024];
    board_firmware_report(out, sizeof out);
    return out;
}

/* ---- the list ---- */
static void the_list_is_read_line_by_line(void)
{
    char v[24];
    update_file f;
    const std::string sha = hex_sha("x");
    std::string l = "version 0.4.0\r\nA.bin 1234 " + sha + "\r\nB.bin 5 " + sha + "\n";

    CHECK(update_list_version(l.c_str(), v, sizeof v));
    CHECK(strcmp(v, "0.4.0") == 0);
    CHECK(update_list_find(l.c_str(), "A.bin", &f));
    CHECK(strcmp(f.name, "A.bin") == 0);
    CHECK_EQ(f.size, 1234);
    uint8_t d[AUTH_SHA256_SIZE];
    auth_sha256((const uint8_t *)"x", 1, d);
    CHECK(memcmp(f.sha256, d, sizeof d) == 0);
    CHECK(update_list_find(l.c_str(), "B.bin", &f));
    CHECK_EQ(f.size, 5);
    /* Not in the list, and a name that is only the start of one that is. */
    CHECK(!update_list_find(l.c_str(), "C.bin", &f));
    CHECK(!update_list_find(l.c_str(), "A.bi", &f));
    CHECK(!update_list_find("AA.bin 5 x\n", "A.bin", &f));
    /* The version line anywhere; none; an empty one; one that does not fit. */
    CHECK(update_list_version(("A.bin 1 " + sha + "\nversion 1.2\n").c_str(), v, sizeof v));
    CHECK(strcmp(v, "1.2") == 0);
    CHECK(!update_list_version("", v, sizeof v));
    CHECK(!update_list_version("versions 1\n", v, sizeof v));
    CHECK(!update_list_version("version \n", v, sizeof v));
    CHECK(!update_list_version("version 0123456789012345678901234\n", v, sizeof v));
    /* Lines that are not whole are not used. */
    CHECK(!update_list_find(("A.bin " + sha + "\n").c_str(), "A.bin", &f));                  /* no size */
    CHECK(!update_list_find(("A.bin 12x " + sha + "\n").c_str(), "A.bin", &f));              /* size not a number */
    CHECK(!update_list_find(("A.bin 12 " + sha.substr(0, 62) + "\n").c_str(), "A.bin", &f)); /* short checksum */
    CHECK(!update_list_find(("A.bin 12 " + sha + "ab\n").c_str(), "A.bin", &f));             /* long checksum */
    CHECK(!update_list_find(("A.bin 12 " + sha.substr(0, 63) + "g\n").c_str(), "A.bin", &f)); /* not hex */
    CHECK(!update_list_find("A.bin 12", "A.bin", &f));                                       /* cut off */
    CHECK(update_list_find(("A.bin 12 " + sha).c_str(), "A.bin", &f));                       /* no line end: whole */
}

/* ---- UPDATE CHECK ---- */
static void check_asks_and_changes_nothing(void)
{
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    /* Before anything was asked. */
    CHECK(has(say(), "UPDATE CHECK asks GitHub for the newest release. UPDATE GET fetches XMSGGW into slot 2."));

    int made = stub_last_task.made;
    std::string first = type("CHECK");
    CHECK(has(first, "Asking GitHub; UPDATE shows the answer in a few seconds."));
    CHECK_EQ(stub_last_task.made, made + 1);
    CHECK(strcmp(stub_last_task.name, "Update") == 0);
    CHECK_EQ(stub_last_task.stack, UPDATE_STACK);
    CHECK_EQ(g_opened.size(), 1);
    CHECK(g_opened[0] == "https://retrocorelabs.github.io/HDLCGW/flash/firmware.txt");
    CHECK_EQ(g_closes, 1);

    std::string s = say();
    CHECK(has(s, "Firmware on GitHub\r\n"));
    CHECK(has(s, "  Newest release               0.4.0\r\n"));
    CHECK(has(s, "  This board runs              HDLCGW 0.3.5 (esp32s2)\r\n"));
    CHECK(has(s, "  UPDATE GET fetches           XMSGGW-esp32s2.bin, 10000 bytes, into slot 2\r\n"));
    CHECK(has(s, "  Memory                       150000 bytes of internal RAM free at the lowest; task stack 7288 of 12288\r\n"));
    CHECK(has(s, "FIRMWARE shows what the slots hold now.\r\n"));
    /* Nothing on the board was touched. */
    CHECK_EQ(stub_ota.begin_calls, 0);
    CHECK(stub_ota.has_fw[1]);
    CHECK_EQ(stub_ota.set_boot_calls, 0);
}

/* ---- UPDATE GET ---- */
static void get_fetches_the_other_firmware_into_the_other_slot(void)
{
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    CHECK(sub("GET")->flags & CLI_ADMIN);          /* the administrator's */
    CHECK(!(sub("CHECK")->flags & CLI_ADMIN));

    /* Nothing written yet: no flash times. Then each flash call takes its time (BUGS.md B8). */
    board_update_times none;
    board_update_get_times(&none);
    CHECK(none.erase_ms == 0u && none.writes == 0u && none.write_longest_us == 0u
          && none.write_total_ms == 0u && none.check_ms == 0u);
    stub_ota.begin_takes_ms = 30;
    stub_ota.write_takes_ms = 7;
    stub_ota.end_takes_ms = 12;

    std::string first = type("GET");
    CHECK(has(first, "Fetching XMSGGW from GitHub into slot 2; this firmware keeps running.\r\n"));
    CHECK_EQ(g_opened.size(), 2);
    CHECK(g_opened[1] == BASE + "XMSGGW-esp32s2.bin");
    CHECK_EQ(g_closes, 2);
    /* While it runs (asked during the second read: one piece of 2048 is in the slot by then)
     * UPDATE says how far it is. */
    CHECK(has(g_progress, "Fetching XMSGGW-esp32s2.bin from GitHub: 2 of 9 KB. UPDATE shows how far it is.\r\n"));
    /* The same command again while it runs: how far it is, and that is no failure. The OTHER
     * command is not carried out, and says so; neither starts a second task. */
    CHECK(has(g_get_again, "Fetching XMSGGW-esp32s2.bin from GitHub: 2 of 9 KB."));
    CHECK(!has(g_get_again, "That runs first"));
    CHECK(!g_get_again_failed);
    CHECK(has(g_check_meanwhile, "Fetching XMSGGW-esp32s2.bin from GitHub: 2 of 9 KB."));
    CHECK(has(g_check_meanwhile, "That runs first; give the command again when it is done.\r\n"));
    CHECK(g_check_meanwhile_failed);
    CHECK_EQ(stub_ota.begin_calls, 1);
    /* Every byte, in order, into slot 2, and the chip was asked to check it. */
    CHECK_EQ(stub_ota.begin_calls, 1);
    CHECK_EQ(stub_ota.begin_size, (size_t)OTA_WITH_SEQUENTIAL_WRITES);   /* erased piece by piece, B8 */
    CHECK(stub_ota.written == g_x);
    CHECK_EQ(stub_ota.end_calls, 1);
    CHECK_EQ(stub_ota.abort_calls, 0);
    CHECK(stub_ota.has_fw[1]);
    /* The board does not change firmware by itself. */
    CHECK_EQ(stub_ota.set_boot_calls, 0);
    CHECK_EQ(stub_ota.restart_calls, 0);
    CHECK_EQ(stub_ota.boot, 0);

    std::string s = say();
    CHECK(has(s, "  Result                       XMSGGW 0.4.0 is in slot 2: 10000 bytes in 0 s, SHA-256 right, accepted by the chip\r\n"));
    /* 10000 bytes arrive in five reads of at most 2048: five writes of 7 ms. */
    CHECK(has(s, "  Flash                        erase 30 ms, 5 writes in 35 ms (the longest 7000 us), check 12 ms\r\n"));
    stub_ota.begin_takes_ms = stub_ota.write_takes_ms = stub_ota.end_takes_ms = 0;
    CHECK(has(s, "FIRMWARE SWITCH starts it.\r\n"));
    CHECK(!has(s, "EMPTY"));
    /* FIRMWARE names what is there now. */
    CHECK(has(firmware_text(), "Slot 2 (0x1f0000): XMSGGW 0.4.0\r\n"));
    /* And FIRMWARE SWITCH can start it. */
    char out[256];
    CHECK_EQ(board_firmware_switch(out, sizeof out), 0);
    CHECK_EQ(stub_ota.boot, 1);
    /* The flash times are those of the LAST write: a new one starts them from nothing. */
    {
        char why[80];
        uint8_t piece[16] = { 0 };
        board_update_times again;
        stub_ota.begin_takes_ms = 5;
        stub_ota.write_takes_ms = 2;
        stub_ota.end_takes_ms = 1;
        CHECK_EQ(board_update_begin(16, why, sizeof why), 0);
        CHECK_EQ(board_update_write(piece, sizeof piece, why, sizeof why), 0);
        board_update_abort();
        board_update_get_times(&again);
        CHECK_EQ(again.erase_ms, 5u);
        CHECK_EQ(again.writes, 1u);
        CHECK_EQ(again.write_longest_us, 2000u);
        CHECK_EQ(again.write_total_ms, 2u);
        CHECK_EQ(again.check_ms, 0u);                 /* given up before the check */
        stub_ota.begin_takes_ms = stub_ota.write_takes_ms = stub_ota.end_takes_ms = 0;
    }
    CHECK_EQ(board_firmware_switch(out, sizeof out), -1);     /* the slot was emptied by that */
}

static void xmsggw_fetches_hdlcgw_into_slot_1(void)
{
    board_as(BOARD_FW_XMSGGW, "0.3.5");
    CHECK(has(type("GET"), "Fetching HDLCGW from GitHub into slot 1; this firmware keeps running."));
    CHECK(g_opened[1] == BASE + "HDLCGW-esp32s2.bin");
    CHECK(stub_ota.written == g_h);
    CHECK(stub_ota.has_fw[0]);
    std::string s = say();
    CHECK(has(s, "  This board runs              XMSGGW 0.3.5 (esp32s2)\r\n"));
    CHECK(has(s, "HDLCGW 0.4.0 is in slot 1: 7001 bytes"));
    CHECK(has(firmware_text(), "Slot 1 (0x10000): HDLCGW 0.4.0\r\n"));
}

/* ---- nothing is started when it cannot work ---- */
static void not_started(void)
{
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    int made = stub_last_task.made;
    WiFi.status_value = 0;
    CHECK(has(type("CHECK"), "WiFi is not joined (WIFI SETUP); GitHub cannot be reached."));
    CHECK(has(type("GET"), "WiFi is not joined"));
    CHECK_EQ(stub_last_task.made, made);
    CHECK_EQ(g_opened.size(), 0);
    /* No memory for the task. */
    WiFi.status_value = WL_CONNECTED;
    stub_last_task.fail = true;
    CHECK(has(type("GET"), "No 12288 bytes of memory for the task that does it; nothing was tried."));
    CHECK(has(say(), "UPDATE CHECK asks GitHub"));       /* nothing ran, nothing is "running" */
    stub_last_task.fail = false;
    /* While one runs, a second is not started (seen from inside the first: the progress text). */
    CHECK(has(type("GET"), "Fetching XMSGGW"));
    CHECK(has(g_progress, "Fetching XMSGGW-esp32s2.bin from GitHub"));
}

/* One failure: what GET says, and whether the other slot was erased for it. */
static std::string failed_get(bool emptied)
{
    type("GET");
    std::string s = say();
    CHECK(has(s, "  Result                       FAILED: "));
    CHECK(!has(s, "FIRMWARE SWITCH starts it"));
    CHECK_EQ(stub_ota.set_boot_calls, 0);
    CHECK_EQ(stub_ota.open_slot, -1);                    /* no write left open */
    CHECK(g_now == nullptr);                             /* no connection left open */
    if (emptied)
    {
        CHECK(has(s, "  Slot                         slot 2 is EMPTY now: its old XMSGGW was erased for the new one\r\n"));
        CHECK(has(s, "UPDATE GET tries again; this firmware is untouched.\r\n"));
        CHECK(!stub_ota.has_fw[1]);
        CHECK(has(firmware_text(), "Slot 2 (0x1f0000): empty"));
    }
    else
    {
        CHECK(!has(s, "EMPTY"));
        CHECK(has(s, "Nothing was changed on the board.\r\n"));
        CHECK_EQ(stub_ota.begin_calls, 0);
        CHECK(stub_ota.has_fw[1]);
    }
    return s;
}

static void failures_before_the_slot_is_touched(void)
{
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    g_web[BASE + "firmware.txt"].open_rc = 0x7002;
    CHECK(has(failed_get(false), "no secure connection to GitHub for firmware.txt (error 0x7002)"));

    board_as(BOARD_FW_HDLCGW, "0.3.5");
    g_web.erase(BASE + "firmware.txt");
    CHECK(has(failed_get(false), "GitHub answered 404 for firmware.txt"));
    CHECK(!has(say(), "Newest release"));                /* not known */

    board_as(BOARD_FW_HDLCGW, "0.3.5");
    g_web[BASE + "firmware.txt"].body = "HDLCGW-esp32s2.bin 1 00\n";
    CHECK(has(failed_get(false), "the list on GitHub (firmware.txt) has no version line"));

    board_as(BOARD_FW_HDLCGW, "0.3.5");
    g_web[BASE + "firmware.txt"].body = "version 0.9\nHDLCGW-esp32s2.bin 5 " + hex_sha("x") + "\n";
    std::string s = failed_get(false);
    CHECK(has(s, "release 0.9 on GitHub has no XMSGGW-esp32s2.bin"));
    CHECK(has(s, "  Newest release               0.9\r\n"));

    /* The file is not there, or the connection for it fails. */
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    g_web.erase(BASE + "XMSGGW-esp32s2.bin");
    CHECK(has(failed_get(false), "GitHub answered 404 for XMSGGW-esp32s2.bin"));
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    g_web[BASE + "XMSGGW-esp32s2.bin"].open_rc = 0x8001;
    CHECK(has(failed_get(false), "no secure connection to GitHub for XMSGGW-esp32s2.bin (error 0x8001)"));

    /* The server's length is not the list's. */
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    g_web[BASE + "XMSGGW-esp32s2.bin"].body += "!";
    CHECK(has(failed_get(false), "XMSGGW-esp32s2.bin is 10001 bytes on GitHub and the list says 10000"));

    /* A board with the old flash layout, and a file that does not fit its slot: said before
     * the file is even asked for. */
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    stub_set_slot_size(0x2000);
    s = failed_get(false);
    CHECK(has(s, "the file is 10000 bytes and slot 2 holds 8192 (the old flash layout: install everything once over USB, docs/INSTALL.md)"));
    CHECK_EQ(g_opened.size(), 1);
    stub_set_slot_size(0x1E0000);

    /* This firmware is itself still on trial (just switched to). */
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    stub_ota.state[0] = ESP_OTA_IMG_PENDING_VERIFY;
    board_start(BOARD_FW_HDLCGW, "0.3.5");
    CHECK(has(failed_get(false), "this firmware is on trial for its first 10 s; try again then"));

    /* The chip will not open the slot. */
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    stub_ota.begin_rc = ESP_FAIL;
    type("GET");
    s = say();
    CHECK(has(s, "FAILED: slot 2 could not be opened for writing (ESP_FAIL)"));
    CHECK(has(s, "Nothing was changed on the board."));
}

static void failures_after_the_slot_was_erased(void)
{
    /* The connection breaks half way. */
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    g_web[BASE + "XMSGGW-esp32s2.bin"].break_after = 5000;
    CHECK(has(failed_get(true), "the connection broke after 5000 of 10000 bytes"));
    CHECK_EQ(stub_ota.abort_calls, 1);
    CHECK_EQ(stub_ota.end_calls, 0);

    /* The server does not give a length, and sends on past the list's: the listed bytes are
     * the file. */
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    g_web[BASE + "XMSGGW-esp32s2.bin"].length = -1;
    g_web[BASE + "XMSGGW-esp32s2.bin"].body += std::string(3000, 'z');
    type("GET");
    CHECK_EQ(stub_ota.written.size(), 10000);             /* no more than the list's 10000 written */
    CHECK(stub_ota.written == g_x);
    CHECK_EQ(stub_ota.end_calls, 1);
    CHECK(has(say(), "XMSGGW 0.4.0 is in slot 2"));
    /* ... and fewer. */
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    g_web[BASE + "XMSGGW-esp32s2.bin"].length = -1;
    g_web[BASE + "XMSGGW-esp32s2.bin"].body.resize(9999);
    CHECK(has(failed_get(true), "the connection broke after 9999 of 10000 bytes"));

    /* One byte is another: the length is right, the SHA-256 is not. */
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    g_web[BASE + "XMSGGW-esp32s2.bin"].body[6000] ^= 1;
    std::string s = failed_get(true);
    CHECK(has(s, "the SHA-256 of what arrived is not the one in the list (it starts "));
    CHECK_EQ(stub_ota.abort_calls, 1);
    CHECK_EQ(stub_ota.end_calls, 0);                      /* never offered to the chip as a firmware */

    /* All bytes right, and the chip says it is not a firmware for it. */
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    stub_ota.end_rc = ESP_FAIL;
    CHECK(has(failed_get(true), "the chip does not accept what was written as a firmware for it (ESP_FAIL)"));

    /* The flash write fails. */
    board_as(BOARD_FW_HDLCGW, "0.3.5");
    stub_ota.write_rc = ESP_FAIL;
    CHECK(has(failed_get(true), "the flash write failed (ESP_FAIL)"));
    CHECK_EQ(stub_ota.abort_calls, 1);

    /* After a failure UPDATE GET works again. */
    stub_ota.write_rc = ESP_OK;
    type("GET");
    CHECK(has(say(), "XMSGGW 0.4.0 is in slot 2"));
    CHECK(stub_ota.has_fw[1]);
}

int main(void)
{
    printf("[update]\n");
    the_list_is_read_line_by_line();
    check_asks_and_changes_nothing();
    get_fetches_the_other_firmware_into_the_other_slot();
    xmsggw_fetches_hdlcgw_into_slot_1();
    not_started();
    failures_before_the_slot_is_touched();
    failures_after_the_slot_was_erased();
    TEST_DONE();
}
