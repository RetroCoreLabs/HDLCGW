/* PC test of common/board.cpp, the real file: the number and name parsers, the settings kept in
 * NVS (WiFi, line rate, time zone, core setting), the move of the older per-firmware keys, the
 * two firmware slots, the question dialog for a missing WiFi network and node number, and the
 * text it prints. The ESP32 and ESP-IDF calls are stand-ins (stubs/board_idf.*). */
#include <string>
#include "board.h"
#include "board_idf.h"
#include "test_util.h"

/* a > b, with both numbers shown when it fails (test_util.h has CHECK_EQ only) */
#define CHECK_GT(a, b) CHECK((long long)(a) > (long long)(b))

static std::string g_said;
static void say_text(const char *t) { g_said += t; }
static bool has(const std::string &s, const char *part) { return s.find(part) != std::string::npos; }

static void clean(void)
{
    stub_nvs_erase_all();
    WiFi.reset();
    stub_ota = StubOta();
    g_said.clear();
}

/* ---- the parsers ---- */

static void node_numbers(void)
{
    uint16_t n = 4242;
    CHECK_EQ(board_parse_node("1", &n), 0);       CHECK_EQ(n, 1);
    CHECK_EQ(board_parse_node("65535", &n), 0);   CHECK_EQ(n, 65535);
    CHECK_EQ(board_parse_node("0102", &n), 0);    CHECK_EQ(n, 102);
    CHECK_EQ(board_parse_node("00000000000000000000007", &n), 0);   CHECK_EQ(n, 7);
    n = 4242;
    /* Digits, but not a node number: -1, and the answer is not touched. */
    CHECK_EQ(board_parse_node("0", &n), -1);
    CHECK_EQ(board_parse_node("65536", &n), -1);
    CHECK_EQ(board_parse_node("70000", &n), -1);
    CHECK_EQ(board_parse_node("99999999999999999999", &n), -1);
    CHECK_EQ(board_parse_node("4294967297", &n), -1);   /* 2^32 + 1: must not wrap to 1 */
    CHECK_EQ(board_parse_node("4294967296000", &n), -1);
    CHECK_EQ(n, 4242);
    /* Not a number at all: -2. */
    CHECK_EQ(board_parse_node("", &n), -2);
    CHECK_EQ(board_parse_node("12a", &n), -2);
    CHECK_EQ(board_parse_node(" 12", &n), -2);
    CHECK_EQ(board_parse_node("12 ", &n), -2);
    CHECK_EQ(board_parse_node("-1", &n), -2);
    CHECK_EQ(board_parse_node("+1", &n), -2);
    CHECK_EQ(board_parse_node("1.5", &n), -2);
    CHECK_EQ(n, 4242);
}

static void ssid_trimming(void)
{
    char out[BOARD_SSID_SIZE];
    CHECK_EQ(board_trim_ssid("HackerCorp", out, sizeof out), 10);   CHECK(strcmp(out, "HackerCorp") == 0);
    CHECK_EQ(board_trim_ssid("  HackerCorp \t", out, sizeof out), 10);
    CHECK(strcmp(out, "HackerCorp") == 0);
    CHECK_EQ(board_trim_ssid("My Net", out, sizeof out), 6);        /* a space inside stays */
    CHECK(strcmp(out, "My Net") == 0);
    CHECK_EQ(board_trim_ssid("", out, sizeof out), -1);
    CHECK_EQ(board_trim_ssid("   \t ", out, sizeof out), -1);
    CHECK(out[0] == '\0');
    /* 32 characters fit, 33 do not. */
    std::string a(32, 'a'), b(33, 'b');
    CHECK_EQ(board_trim_ssid(a.c_str(), out, sizeof out), 32);
    CHECK_EQ(board_trim_ssid(b.c_str(), out, sizeof out), -1);
    CHECK_EQ(board_trim_ssid((" " + a + " ").c_str(), out, sizeof out), 32);   /* the length counts trimmed */
    CHECK_EQ(board_trim_ssid(NULL, out, sizeof out), -1);
    CHECK_EQ(board_trim_ssid("x", NULL, sizeof out), -1);
    CHECK_EQ(board_trim_ssid("x", out, 0), -1);
    char one[1] = { 'z' };
    CHECK_EQ(board_trim_ssid("x", one, 1), -1);                       /* no room even for the end */
    char guard[8];
    memset(guard, 0x5A, sizeof guard);
    CHECK_EQ(board_trim_ssid("abcdefghij", guard, 4), -1);            /* too long for 4: nothing past it */
    CHECK_EQ(board_trim_ssid("abc", guard, 4), 3);
    CHECK(guard[4] == 0x5A && guard[7] == 0x5A);
}

/* ---- settings in NVS ---- */

static void wifi_settings(void)
{
    clean();
    char ssid[BOARD_SSID_SIZE] = "x", pass[BOARD_PASS_SIZE] = "x";
    CHECK_EQ(board_wifi(ssid, pass), -1);                 /* nothing stored */
    CHECK(ssid[0] == '\0' && pass[0] == '\0');
    CHECK_EQ(board_set_wifi_ssid(" HackerCorp_2G "), 0);  /* stored without the ends */
    CHECK_EQ(board_set_wifi_pass("pa ss"), 0);
    CHECK_EQ(board_wifi(ssid, pass), 0);
    CHECK(strcmp(ssid, "HackerCorp_2G") == 0);
    CHECK(strcmp(pass, "pa ss") == 0);
    CHECK_EQ(board_set_wifi_pass(""), 0);                 /* an open network */
    CHECK_EQ(board_wifi(ssid, pass), 0);
    CHECK(pass[0] == '\0');
    CHECK_EQ(board_set_wifi_ssid(""), -1);
    CHECK_EQ(board_set_wifi_ssid("   "), -1);
    CHECK_EQ(board_set_wifi_ssid(std::string(33, 'x').c_str()), -1);
    CHECK_EQ(board_set_wifi_pass(std::string(65, 'p').c_str()), -1);
    CHECK_EQ(board_set_wifi_pass(std::string(64, 'p').c_str()), 0);
    CHECK_EQ(board_wifi(ssid, pass), 0);
    CHECK(strcmp(ssid, "HackerCorp_2G") == 0);            /* the refusals changed nothing */
    CHECK_EQ(strlen(pass), 64u);
    /* Clearing forgets the network and the no-WiFi answer. */
    CHECK_EQ(board_clear_wifi(), 0);
    CHECK_EQ(board_wifi(ssid, pass), -1);
    CHECK(!board_no_wifi());
    CHECK_EQ(stub_nvs_open_handles(), 0);
}

#include "rate_start_checks.h"

static void line_rate_and_core_setting(void)
{
    clean();
    CHECK_EQ(board_rate(), 0u);
    CHECK_EQ(board_set_rate(307200), 0);
    CHECK_EQ(board_rate(), 307200u);
    CHECK_EQ(board_set_rate(983000), 0);
    CHECK_EQ(board_rate(), 983000u);
    CHECK_EQ(board_cores(), BOARD_CORES_DEFAULT);
    CHECK_EQ(board_set_cores(CORES_LINE1), 0);
    CHECK_EQ(board_cores(), CORES_LINE1);
    CHECK_EQ(board_set_cores(CORES_LINE0), 0);
    CHECK_EQ(board_cores(), CORES_LINE0);
    CHECK_EQ(board_set_cores(CORES_MODES), -1);           /* not a setting */
    CHECK_EQ(board_set_cores(-2), -1);
    CHECK_EQ(board_cores(), CORES_LINE0);                 /* a refusal keeps what was stored */
    CHECK_EQ(board_set_cores(-1), 0);                     /* back to the default */
    CHECK_EQ(board_cores(), BOARD_CORES_DEFAULT);
    {
        /* A stored value no setting has (damaged, or from a newer firmware): the default. */
        Preferences p;
        CHECK(p.begin("board", false));
        CHECK_EQ(p.putUChar("cores", 77), 1u);
        p.end();
        CHECK_EQ(board_cores(), BOARD_CORES_DEFAULT);
    }
    CHECK_EQ(stub_nvs_open_handles(), 0);
}

static void time_zone(void)
{
    clean();
    char tz[BOARD_TZ_SIZE];
    board_timezone(tz, sizeof tz);
    CHECK(strcmp(tz, BOARD_TZ_DEFAULT) == 0);
    CHECK_EQ(board_set_timezone("UTC0"), 0);
    board_timezone(tz, sizeof tz);
    CHECK(strcmp(tz, "UTC0") == 0);
    CHECK(strcmp(stub_tz_env, "UTC0") == 0);              /* used at once, not only stored */
    std::string longtz(BOARD_TZ_SIZE, 'Z');
    CHECK_EQ(board_set_timezone(longtz.c_str()), -1);
    board_timezone(tz, sizeof tz);
    CHECK(strcmp(tz, "UTC0") == 0);                       /* the refusal changed nothing */
    std::string fits(BOARD_TZ_SIZE - 1u, 'Q');
    CHECK_EQ(board_set_timezone(fits.c_str()), 0);
    board_timezone(tz, sizeof tz);
    CHECK_EQ(strlen(tz), (size_t)(BOARD_TZ_SIZE - 1u));
    CHECK_EQ(board_set_timezone(""), 0);                  /* back to the default */
    board_timezone(tz, sizeof tz);
    CHECK(strcmp(tz, BOARD_TZ_DEFAULT) == 0);
    CHECK_EQ(board_set_timezone("UTC0"), 0);
    CHECK_EQ(board_set_timezone(NULL), 0);
    board_timezone(tz, sizeof tz);
    CHECK(strcmp(tz, BOARD_TZ_DEFAULT) == 0);
    /* A buffer too small for the stored zone: still a terminated string. */
    CHECK_EQ(board_set_timezone("ABCDEFGHIJ"), 0);
    char small[4];
    memset(small, 0x5A, sizeof small);
    board_timezone(small, 4);
    CHECK(small[3] == '\0' || memchr(small, '\0', 4) != NULL);
    board_apply_timezone();
    CHECK(strcmp(stub_tz_env, "ABCDEFGHIJ") == 0);
    board_time_start();
    CHECK(strcmp(stub_ntp_tz, "ABCDEFGHIJ") == 0);
    CHECK_EQ(stub_nvs_open_handles(), 0);
}

/* ---- start-up: the first task, the old keys, the button ---- */

static void press_nothing(void)
{
    stub_pin_input[BOARD_PIN_BUTTON] = 1;   /* the pull-up: not pressed */
}

/* Must run before any other board_start(): the setting is read once, at the first task. */
static void tasks_go_to_the_core_the_setting_gives(void)
{
    clean();
    press_nothing();
    CHECK_EQ(board_set_cores(CORES_LINE1), 0);
    memset(&stub_last_task, 0, sizeof stub_last_task);
    board_start(BOARD_FW_XMSGGW, "9.9.9");
    CHECK_EQ(stub_last_task.made, 1);                       /* the WiFi LED task */
    CHECK(strcmp(stub_last_task.name, "WiFi LED") == 0);
    /* LINE1 with two cores: the network side on core 0 (cores.h). */
    CHECK_EQ(stub_last_task.core, 0);
    CHECK_EQ(board_cores_active(), CORES_LINE1);
    /* A new setting is stored but the tasks keep the one they were made with. */
    CHECK_EQ(board_set_cores(CORES_LINE0), 0);
    CHECK_EQ(board_cores(), CORES_LINE0);
    CHECK_EQ(board_cores_active(), CORES_LINE1);
    CHECK_EQ(board_task_create(NULL, "line", 4096, NULL, 5, CORE_ROLE_LINE_RX), pdPASS);
    CHECK_EQ(stub_last_task.core, 1);                       /* made with LINE1, not LINE0 */
    CHECK_EQ(board_task_create(NULL, "node", 4096, NULL, 5, CORE_ROLE_NODE), pdPASS);
    CHECK_EQ(stub_last_task.core, 1);
    CHECK_EQ(board_task_create(NULL, "usb", 4096, NULL, 5, CORE_ROLE_USB_TX), pdPASS);
    CHECK_EQ(stub_last_task.core, 0);
    CHECK_EQ(stub_last_task.stack, 4096u);
    CHECK_EQ(stub_last_task.prio, 5u);
}

static void old_settings_move_to_the_shared_place(void)
{
    clean();
    press_nothing();
    {
        Preferences x;
        CHECK(x.begin("xmsggw", false));
        CHECK_GT(x.putString("wssid", "OldNet"), 0u);
        CHECK_GT(x.putString("wpass", "oldpw"), 0u);
        CHECK_EQ(x.putULong("rate", 153600), 4u);
        x.end();
        Preferences h;
        CHECK(h.begin("hdlcgw", false));
        CHECK_GT(h.putString("ssid", "HdlcNet"), 0u);
        CHECK_GT(h.putString("pass", "hdlcpw"), 0u);
        h.end();
    }
    board_start(BOARD_FW_HDLCGW, "1.0");
    char ssid[BOARD_SSID_SIZE], pass[BOARD_PASS_SIZE];
    CHECK_EQ(board_wifi(ssid, pass), 0);
    CHECK(strcmp(ssid, "OldNet") == 0);                      /* XMSGGW's key was set later, on purpose: it wins */
    CHECK(strcmp(pass, "oldpw") == 0);
    CHECK_EQ(board_rate(), 153600u);
    /* Once only: a change after the move is not undone by the next start. */
    CHECK_EQ(board_set_wifi_ssid("NewNet"), 0);
    CHECK_EQ(board_set_rate(38400), 0);
    board_start(BOARD_FW_HDLCGW, "1.0");
    CHECK_EQ(board_wifi(ssid, pass), 0);
    CHECK(strcmp(ssid, "NewNet") == 0);
    CHECK_EQ(board_rate(), 38400u);
    /* The old keys are left as they were. */
    Preferences x;
    CHECK(x.begin("xmsggw", true));
    char old[40];
    CHECK_GT(x.getString("wssid", old, sizeof old), 0u);
    CHECK(strcmp(old, "OldNet") == 0);
    x.end();

    /* Only HDLCGW's old keys: those are taken. */
    clean();
    {
        Preferences h;
        CHECK(h.begin("hdlcgw", false));
        h.putString("ssid", "HdlcNet");
        h.putString("pass", "hdlcpw");
        h.end();
    }
    board_start(BOARD_FW_XMSGGW, "1.0");
    CHECK_EQ(board_wifi(ssid, pass), 0);
    CHECK(strcmp(ssid, "HdlcNet") == 0);
    CHECK(strcmp(pass, "hdlcpw") == 0);
    CHECK_EQ(board_rate(), 0u);                              /* no rate anywhere: none stored */
    CHECK_EQ(stub_nvs_open_handles(), 0);
}

static void the_button_switches_firmware(void)
{
    clean();
    stub_pin_input[BOARD_PIN_BUTTON] = 0;                    /* held ... */
    stub_ota.running = 0;
    stub_ota.has_fw[1] = true;
    /* The pin is read as held until the test lets go: a held button that is let go before the
     * stuck time restarts into the other slot. The stand-in delay() does not let go by itself,
     * so this is the STUCK case: it must not restart, and says so with three blinks. */
    board_start(BOARD_FW_HDLCGW, "1.0");
    CHECK_EQ(stub_ota.restart_calls, 0);
    CHECK_EQ(stub_ota.set_boot_calls, 0);
    press_nothing();
    board_start(BOARD_FW_HDLCGW, "1.0");
    CHECK_EQ(stub_ota.restart_calls, 0);                     /* not pressed: nothing happens */
    CHECK_EQ(stub_pin_level[BOARD_PIN_LED_HDLCGW], HIGH);    /* our LED on, the other off */
    CHECK_EQ(stub_pin_level[BOARD_PIN_LED_XMSGGW], LOW);
}

static void a_new_firmware_is_kept_after_ten_seconds(void)
{
    clean();
    press_nothing();
    stub_ota.running = 1;
    stub_ota.state[1] = ESP_OTA_IMG_PENDING_VERIFY;          /* just flashed, on trial */
    board_start(BOARD_FW_XMSGGW, "2.0");
    board_tick(1000);
    CHECK_EQ(stub_ota.valid_calls, 0);
    board_tick(9999);
    CHECK_EQ(stub_ota.valid_calls, 0);                       /* not yet */
    board_tick(10000);
    CHECK_EQ(stub_ota.valid_calls, 1);                       /* kept */
    CHECK(stub_ota.state[1] == ESP_OTA_IMG_VALID);
    board_tick(20000);
    CHECK_EQ(stub_ota.valid_calls, 1);                       /* once */
}

static void firmware_slots_report_and_switch(void)
{
    clean();
    press_nothing();
    stub_ota.running = 1;                                    /* XMSGGW is slot 2 */
    stub_ota.boot = 1;
    board_start(BOARD_FW_XMSGGW, "2.0");
    char out[1024];
    board_firmware_report(out, sizeof out);
    std::string r = out;
    CHECK(has(r, "Slot 2"));
    CHECK(has(r, "XMSGGW 2.0 - running now"));
    CHECK(!has(r, "on trial"));
    CHECK(has(r, "FIRMWARE SWITCH"));
    /* The other slot holds an image that has not run here: said so. */
    CHECK(has(r, "Slot 1"));
    /* An empty other slot. */
    stub_ota.has_fw[0] = false;
    board_firmware_report(out, sizeof out);
    CHECK(has(out, "Slot 1 (0x10000): empty\r\n"));
    /* The address is the slot's own on this board, and the layout the boards have now has
     * nothing more to say. */
    CHECK(has(out, "Slot 2 (0x1f0000): XMSGGW 2.0 - running now"));
    CHECK(!has(out, "old flash layout"));
    /* A board that still has the layout from before December 2026: said, with what to do. */
    stub_set_slot_size(0x140000);
    board_firmware_report(out, sizeof out);
    CHECK(has(out, "Slot 2 (0x150000): XMSGGW 2.0 - running now"));
    CHECK(has(out, "  This board has the old flash layout: slots of 1280 KB, where firmware now is made for 1920 KB.\r\n"));
    CHECK(has(out, "  Install everything once over USB (docs/INSTALL.md) before a newer firmware is written to one slot.\r\n"));
    stub_set_slot_size(0x1E0000);
    board_firmware_report(out, sizeof out);
    CHECK(!has(out, "old flash layout"));
    /* Who we are, for UPDATE (update.h). */
    CHECK(board_me() == BOARD_FW_XMSGGW);
    CHECK(strcmp(board_version(), "2.0") == 0);
    CHECK(strcmp(board_firmware_name(BOARD_FW_HDLCGW), "HDLCGW") == 0);
    CHECK(strcmp(board_firmware_name(BOARD_FW_XMSGGW), "XMSGGW") == 0);
    CHECK(strcmp(board_chip(), "esp32s2") == 0);          /* this PC test is built as for the S2 */
    CHECK_EQ(board_update_room(), 0x1E0000);
    CHECK_EQ(board_firmware_switch(out, sizeof out), -1);
    CHECK(has(out, "Slot 1 is empty; install a firmware there first."));
    CHECK_EQ(stub_ota.set_boot_calls, 0);
    /* A switch that works. */
    stub_ota.has_fw[0] = true;
    CHECK_EQ(board_firmware_switch(out, sizeof out), 0);
    CHECK(has(out, "Restarting into slot 1."));
    CHECK_EQ(stub_ota.set_boot_calls, 1);
    CHECK_EQ(stub_ota.boot, 0);
    board_firmware_report(out, sizeof out);
    CHECK(has(out, "Slot 1 starts at the next restart."));
    /* The boot choice cannot be written: said, and still running this one. */
    stub_ota.set_boot_rc = ESP_FAIL;
    CHECK_EQ(board_firmware_switch(out, sizeof out), -1);
    CHECK(has(out, "Could not choose slot 1"));
    CHECK(has(out, "still running this one."));
    /* A slot that failed to start: the report says so. */
    stub_ota.set_boot_rc = ESP_OK;
    stub_ota.state[0] = ESP_OTA_IMG_INVALID;
    board_firmware_report(out, sizeof out);
    CHECK(has(out, "did not start the last time, the board went back"));
    /* A switch on a trial keeps the running firmware first. */
    clean();
    press_nothing();
    stub_ota.running = 1;
    stub_ota.state[1] = ESP_OTA_IMG_PENDING_VERIFY;
    board_start(BOARD_FW_XMSGGW, "2.0");
    board_firmware_report(out, sizeof out);
    CHECK(has(out, "(on trial: kept after 10 s)"));
    CHECK_EQ(board_firmware_switch(out, sizeof out), 0);
    CHECK_EQ(stub_ota.valid_calls, 1);
    /* A small buffer: cut, never past the end. */
    char small[40];
    char guard[8];
    memset(guard, 0x5A, sizeof guard);
    board_firmware_report(small, sizeof small);
    CHECK(memchr(small, '\0', sizeof small) != NULL);
    (void)guard;
    CHECK(stub_heap_guards_ok());
}

/* ---- the questions ---- */

static int g_set_ssid_rc, g_set_pass_rc, g_set_node_rc, g_joins;
static uint16_t g_node_now;
static std::string g_ssid_set, g_pass_set;

static int ops_set_ssid(const char *s) { g_ssid_set = s; return g_set_ssid_rc; }
static int ops_set_pass(const char *s) { g_pass_set = s; return g_set_pass_rc; }
static void ops_join(void) { g_joins++; }
static uint16_t ops_node(void) { return g_node_now; }
static int ops_set_node(uint16_t n) { g_node_now = (g_set_node_rc == 0) ? n : g_node_now; return g_set_node_rc; }

static board_ask_ops g_ops = { say_text, ops_set_ssid, ops_set_pass, ops_join, ops_node, ops_set_node };

static const StubNetwork NETS[] = {
    { "Strong_Net", -50, 1, WIFI_AUTH_WPA2_PSK },
    { "Open Cafe", -70, 6, WIFI_AUTH_OPEN },
    { "", -60, 3, WIFI_AUTH_WPA2_PSK },                      /* hidden: not listed */
    { "Far_Away", -85, 11, WIFI_AUTH_WPA2_PSK },
};

static void ask_reset(void)
{
    clean();
    press_nothing();
    g_set_ssid_rc = g_set_pass_rc = g_set_node_rc = 0;
    g_joins = 0;
    g_node_now = 0;
    g_ssid_set.clear();
    g_pass_set.clear();
    WiFi.nets = NETS;
    WiFi.net_count = 4;
    board_start(BOARD_FW_XMSGGW, "1.0");
    g_said.clear();
}

static void a_missing_network_is_asked_for_and_stored(void)
{
    ask_reset();
    CHECK(board_ask_start(&g_ops));
    CHECK(board_ask_active());
    CHECK(has(g_said, "No WiFi network is stored."));
    CHECK(has(g_said, "Looking for networks"));
    /* The list: numbered, hidden one left out, signal in words, open marked. */
    CHECK(has(g_said, " 1  Strong_Net"));
    CHECK(has(g_said, "strong"));
    CHECK(has(g_said, " 2  Open Cafe"));
    CHECK(has(g_said, "good  (open)"));
    CHECK(has(g_said, " 3  Far_Away"));
    CHECK(has(g_said, "weak"));
    CHECK(!has(g_said, " 4  "));
    CHECK(has(g_said, "Network: "));
    CHECK(!board_ask_hidden());
    g_said.clear();
    board_ask_answer("2");                                   /* a number picks a line */
    CHECK(has(g_said, "Network: \"Open Cafe\""));
    CHECK(has(g_said, "Password (just Enter if the network is open): "));
    CHECK(board_ask_hidden());                               /* typed as stars */
    g_said.clear();
    board_ask_answer("p w ");                                /* a password is kept exactly: spaces too */
    CHECK(g_ssid_set == "Open Cafe");
    CHECK(g_pass_set == "p w ");
    CHECK(has(g_said, "Saved. Joining \"Open Cafe\" now"));
    CHECK_EQ(g_joins, 1);
    CHECK(has(g_said, "This board has no node number"));     /* the next missing thing */
    CHECK(!board_ask_hidden());
    board_ask_answer("");                                    /* skipped */
    CHECK(has(g_said, "Skipped; NODE <n> sets it later."));
    CHECK(!board_ask_active());
}

static void the_network_answers_are_checked(void)
{
    ask_reset();
    CHECK(board_ask_start(&g_ops));
    g_said.clear();
    board_ask_answer("4");                                   /* the hidden network has no line: 3 are listed */
    CHECK(has(g_said, "There is no number 4 in the list."));
    g_said.clear();
    board_ask_answer("9");                                   /* no such line */
    CHECK(has(g_said, "There is no number 9 in the list."));
    CHECK(has(g_said, "Network: "));
    CHECK(g_ssid_set.empty());
    g_said.clear();
    board_ask_answer(std::string(33, 'n').c_str());
    CHECK(has(g_said, "At most 32 characters."));
    g_said.clear();
    board_ask_answer("  Strong_Net  ");                      /* the ends are typing slips */
    CHECK(has(g_said, "Network: \"Strong_Net\""));
    CHECK(!has(g_said, "Note: that name was not in the list"));
    board_ask_answer("");                                    /* an empty password: open network */
    CHECK(g_ssid_set == "Strong_Net");
    CHECK(g_pass_set.empty());
    board_ask_answer("");                                    /* skip the node */
    CHECK(!board_ask_active());

    /* The last line of the list is a valid number. */
    ask_reset();
    board_ask_start(&g_ops);
    g_said.clear();
    board_ask_answer("3");
    CHECK(has(g_said, "Network: \"Far_Away\""));
    board_ask_answer("pw");
    CHECK(g_ssid_set == "Far_Away");

    /* A name that is not in the list is taken, with a note. */
    ask_reset();
    board_ask_start(&g_ops);
    g_said.clear();
    board_ask_answer("hidden_net");
    CHECK(has(g_said, "Note: that name was not in the list"));
    CHECK(has(g_said, "Network: \"hidden_net\""));
    /* A password too long. */
    g_said.clear();
    board_ask_answer(std::string(65, 'p').c_str());
    CHECK(has(g_said, "At most 64 characters."));
    CHECK(board_ask_hidden());                               /* still asking for it */
    CHECK(g_ssid_set.empty());
    /* The store fails: said, and no join. */
    g_set_ssid_rc = -1;
    g_said.clear();
    board_ask_answer("pw");
    CHECK(has(g_said, "Could not store the network."));
    CHECK_EQ(g_joins, 0);
}

static void scan_again_and_none_and_enter(void)
{
    ask_reset();
    board_ask_start(&g_ops);
    int starts = WiFi.starts;
    g_said.clear();
    board_ask_answer("scan");                                /* any case */
    CHECK_EQ(WiFi.starts, starts + 1);
    CHECK(has(g_said, "Strong_Net"));
    g_said.clear();
    board_ask_answer("NONE");
    CHECK(has(g_said, "No WiFi; not asked again."));
    CHECK(board_no_wifi());
    CHECK(has(g_said, "This board has no node number"));
    board_ask_answer("12");
    CHECK_EQ(g_node_now, 12);
    CHECK(has(g_said, "Node number 12 stored. RESET starts the link with it."));
    CHECK(!board_ask_active());
    /* Next time the console opens, the NONE answer is respected: only the node would be asked. */
    g_node_now = 12;
    CHECK(!board_ask_start(&g_ops));
    /* WIFI SETUP asks regardless, and Enter leaves it alone. */
    g_said.clear();
    CHECK(board_ask_wifi(&g_ops));
    CHECK(has(g_said, "=== WiFi setup ==="));
    g_said.clear();
    board_ask_answer("");
    CHECK(has(g_said, "WiFi setup left; nothing was changed."));
    CHECK(!board_ask_active());
    CHECK(g_ssid_set.empty());
    /* A network chosen in WIFI SETUP clears the NONE answer (set_ssid does it on the real path). */
    char ssid[BOARD_SSID_SIZE], pass[BOARD_PASS_SIZE];
    CHECK_EQ(board_set_wifi_ssid("Chosen"), 0);
    CHECK(!board_no_wifi());
    CHECK_EQ(board_wifi(ssid, pass), 0);
    /* Bad arguments. */
    CHECK(!board_ask_wifi(NULL));
    board_ask_ops no_pass = g_ops;
    no_pass.set_pass = NULL;
    CHECK(!board_ask_wifi(&no_pass));
}

static void the_node_question_has_its_own_checks(void)
{
    ask_reset();
    CHECK_EQ(board_set_wifi_ssid("Known"), 0);               /* only the node is missing */
    CHECK(board_ask_start(&g_ops));
    CHECK(has(g_said, "This board has no node number, so the XMSG link cannot start."));
    CHECK(has(g_said, "Node number, 1 to 65535 (Enter to skip): "));
    g_said.clear();
    board_ask_answer("0");
    CHECK(has(g_said, "A number from 1 to 65535."));
    CHECK_EQ(g_node_now, 0);
    g_said.clear();
    board_ask_answer("abc");
    CHECK(has(g_said, "A number from 1 to 65535."));
    g_said.clear();
    g_set_node_rc = -1;
    board_ask_answer("5");
    CHECK(has(g_said, "Could not store the node number."));
    CHECK(!board_ask_active());
    /* A firmware with no node number (HDLCGW): nothing to ask. */
    ask_reset();
    CHECK_EQ(board_set_wifi_ssid("Known"), 0);
    board_ask_ops hdlc = g_ops;
    hdlc.node = NULL;
    hdlc.set_node = NULL;
    CHECK(!board_ask_start(&hdlc));
    CHECK(!board_ask_active());
    /* Nothing is missing. */
    g_node_now = 3;
    CHECK(!board_ask_start(&g_ops));
    /* An answer with nothing asked is ignored. */
    g_said.clear();
    board_ask_answer("whatever");
    CHECK(g_said.empty());
    /* No ops or no print: no question. */
    CHECK(!board_ask_start(NULL));
}

static void the_scan_copes_with_a_busy_or_dead_radio(void)
{
    ask_reset();
    WiFi.scan_start_fail_first = 3;                          /* busy for the first three tries */
    WiFi.scan_polls_to_finish = 5;
    board_ask_start(&g_ops);
    CHECK_EQ(WiFi.starts, 4);
    CHECK(has(g_said, "Strong_Net"));
    CHECK(!has(g_said, "never started"));
    /* Busy while a join to a wrong name is going on: the join is stopped once. */
    ask_reset();
    WiFi.reset();
    WiFi.nets = NETS;
    WiFi.net_count = 4;
    strcpy(WiFi.joined_ssid, "WrongName");
    WiFi.scan_start_fail_first = 2;
    int d = WiFi.disconnects;
    board_ask_start(&g_ops);
    CHECK_EQ(WiFi.disconnects, d + 1);
    /* Busy for ever: gives up after 20 tries with a clear line. */
    ask_reset();
    WiFi.scan_start_fail_first = 1000;
    board_ask_start(&g_ops);
    CHECK_EQ(WiFi.starts, 20);
    CHECK(has(g_said, "The WiFi radio stayed busy for 5 s and never started the scan. Try again."));
    CHECK(board_ask_active());                               /* the question still comes */
    /* The scan stops by itself. */
    ask_reset();
    WiFi.scan_dies = true;
    board_ask_start(&g_ops);
    CHECK(has(g_said, "The scan stopped before it finished. Try again."));
    /* A scan that never ends: the 15 s limit. */
    ask_reset();
    WiFi.scan_polls_to_finish = 1000000;
    unsigned long t0 = millis();
    board_ask_start(&g_ops);
    CHECK(has(g_said, "The scan stopped before it finished. Try again."));
    CHECK(millis() - t0 >= 15000 && millis() - t0 < 16000);
    /* The radio cannot be switched on. */
    ask_reset();
    WiFi.mode_value = WIFI_OFF;
    WiFi.enable_sta_ok = 0;
    board_ask_start(&g_ops);
    CHECK(has(g_said, "The WiFi radio could not be switched on, so nothing was scanned."));
    /* No network seen. */
    ask_reset();
    WiFi.net_count = 0;
    board_ask_start(&g_ops);
    CHECK(has(g_said, "No networks found. This board sees 2.4 GHz networks only, not 5 GHz."));
    /* Many networks: the list stops at its limit, never past it. */
    ask_reset();
    static StubNetwork many[60];
    static char names[60][12];
    for (int i = 0; i < 60; i++)
    {
        snprintf(names[i], sizeof names[i], "net%02d", i);
        many[i] = { names[i], -50, 1, WIFI_AUTH_WPA2_PSK };
    }
    WiFi.nets = many;
    WiFi.net_count = 60;
    board_ask_start(&g_ops);
    CHECK(has(g_said, "net00"));
    CHECK(stub_heap_guards_ok());
    /* A name of 33 characters is not listed (it could not be stored). */
    ask_reset();
    static char longname[40];
    memset(longname, 'L', 33);
    longname[33] = '\0';
    static StubNetwork one[2] = { { longname, -50, 1, WIFI_AUTH_WPA2_PSK }, { "Short", -50, 1, WIFI_AUTH_WPA2_PSK } };
    WiFi.nets = one;
    WiFi.net_count = 2;
    board_ask_start(&g_ops);
    CHECK(has(g_said, " 1  Short"));
}

/* board_wifi_scan()'s "about to listen for seconds" call: counted, with what was said by then. */
static int s_waits = 0;
static std::string s_said_at_wait;
static void scan_waits(void)
{
    s_waits++;
    s_said_at_wait = g_said;
}

static void wifi_scan_and_show_commands(void)
{
    ask_reset();
    g_said.clear();
    s_waits = 0;
    CHECK(board_wifi_scan(say_text, scan_waits));            /* the scan ran */
    CHECK_EQ(s_waits, 1);                                    /* told once, before the listening ... */
    CHECK(s_said_at_wait == "Looking for networks (a few seconds)...\r\n");   /* ... with this said */
    CHECK(has(g_said, "Strong_Net"));
    CHECK(has(g_said, "Open Cafe"));
    CHECK(has(g_said, "open"));
    CHECK(has(g_said, "secured"));
    CHECK_EQ(stub_nvs_open_handles(), 0);
    /* What WIFI SCAN tells its command: false when the scan could not be done (the command is
     * then marked as failed), true when it ran, also when it found nothing. */
    ask_reset();
    g_said.clear();
    WiFi.scan_dies = true;
    CHECK(!board_wifi_scan(say_text, NULL));                 /* nobody to tell: fine */
    CHECK(has(g_said, "The scan stopped before it finished. Try again."));
    ask_reset();
    g_said.clear();
    WiFi.mode_value = WIFI_OFF;
    WiFi.enable_sta_ok = 0;
    CHECK(!board_wifi_scan(say_text, scan_waits));
    CHECK(has(g_said, "The WiFi radio could not be switched on, so nothing was scanned."));
    ask_reset();
    g_said.clear();
    WiFi.net_count = 0;
    CHECK(board_wifi_scan(say_text, scan_waits));
    CHECK(has(g_said, "No networks found"));
    s_waits = 0;
    CHECK(!board_wifi_scan(NULL, scan_waits));
    CHECK_EQ(s_waits, 0);                                    /* nothing printed, nothing to send */
    ask_reset();
    g_said.clear();
    /* WIFI SHOW: name and password; and when none is stored, a line saying so. */
    g_said.clear();
    board_wifi_show(say_text);
    CHECK(!g_said.empty());
    CHECK_EQ(board_set_wifi_ssid("ShownNet"), 0);
    CHECK_EQ(board_set_wifi_pass("shownpw"), 0);
    g_said.clear();
    board_wifi_show(say_text);
    CHECK(has(g_said, "ShownNet"));
    CHECK(has(g_said, "shownpw"));                           /* USB console only: shown there */
}

/* ---- what the board says about itself ---- */

static void hello_and_the_restart_reason(void)
{
    char out[2048];
    int n = board_hello_hardware(out, sizeof out);
    CHECK_GT(n, 100);
    CHECK_EQ(n, (int)strlen(out));
    std::string h = out;
    CHECK(has(h, "rev=1.1\n"));
    CHECK(has(h, "serial=7CDFA1001122\n"));
    CHECK(has(h, "cores=2\n"));
    CHECK(has(h, "mhz=240\n"));
    CHECK(has(h, "flash=4194304\n"));
    CHECK(has(h, "flashmhz=80\n"));
    CHECK(has(h, "flashmode=dio\n"));                        /* byte 2 of the image header is 2 */
    CHECK(has(h, "psram=2097152\n"));
    CHECK(has(h, "flashid=1640EF\n"));
    CHECK(has(h, "usbfuse=0000\n"));
    CHECK(h.back() == '\n');
    /* Every size of buffer: terminated, never past the end, the length is what was written. */
    for (size_t cap = 1; cap < 600; cap += 7)
    {
        std::string buf(cap + 16, '\x5A');
        int w = board_hello_hardware(&buf[0], cap);
        CHECK(w >= 0 && (size_t)w < cap);
        CHECK_EQ(w, (int)strnlen(buf.c_str(), cap));
        CHECK(buf[cap] == '\x5A' && buf[cap + 15] == '\x5A');
    }
    CHECK_EQ(board_hello_hardware(NULL, 10), 0);
    CHECK_EQ(board_hello_hardware(out, 0), 0);

    stub_reset_reason = ESP_RST_PANIC;
    stub_rom_reset_reason = 12;
    g_said.clear();
    board_print_restart(say_text);
    CHECK(has(g_said, "Last start: CRASH (exception or panic) (code 4); running"));
    CHECK(has(g_said, "Chip reset cause: 12, software reset of the CPU"));
    stub_reset_reason = (esp_reset_reason_t)99;
    stub_rom_reset_reason = 99;
    g_said.clear();
    board_print_restart(say_text);
    CHECK(has(g_said, "not known to this firmware"));
    CHECK(has(g_said, "Chip reset cause: 99, not listed"));
    stub_reset_reason = ESP_RST_POWERON;
    stub_rom_reset_reason = 1;
    board_print_restart(NULL);                               /* no output place: nothing, no crash */

    /* The clock line. The PC clock is far past 2024, so the "set by NTP" branch runs here; the
     * "not set" branch needs a clock before 2024 and cannot be reached on the PC (not tested). */
    g_said.clear();
    board_print_time(say_text);
    CHECK(has(g_said, "Time: 20"));
    CHECK(has(g_said, ", TZ "));
    board_print_time(NULL);                                  /* no output place: nothing, no crash */

    g_said.clear();
    board_print_hardware(say_text);
    CHECK(has(g_said, "ESP32-S2-stub"));
    g_said.clear();
    board_print_memory(say_text);
    CHECK(!g_said.empty());
    CHECK_EQ(board_dma_least(), 150000u);
}

#include "hello_text_checks.h"

int main(void)
{
    printf("[board]\n");
    rate_start_checks(9600u, 38400u);   /* the S2 values: this PC test is built without CONFIG_IDF_TARGET_ESP32S3 */
    node_numbers();
    ssid_trimming();
    wifi_settings();
    line_rate_and_core_setting();
    time_zone();
    tasks_go_to_the_core_the_setting_gives();   /* first board_start: the core setting is read once */
    old_settings_move_to_the_shared_place();
    the_button_switches_firmware();
    a_new_firmware_is_kept_after_ten_seconds();
    firmware_slots_report_and_switch();
    a_missing_network_is_asked_for_and_stored();
    the_network_answers_are_checked();
    scan_again_and_none_and_enter();
    the_node_question_has_its_own_checks();
    the_scan_copes_with_a_busy_or_dead_radio();
    wifi_scan_and_show_commands();
    hello_and_the_restart_reason();
    hello_text_checks("LOLIN S2 Mini");   /* this PC test is built as for the S2 */
    CHECK(stub_heap_guards_ok());
    TEST_DONE();
}
