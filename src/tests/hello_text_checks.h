/* The text of a HELLO_REPLY (board_hello_text), checked the same way by test_board (built as
 * for the S2) and test_board_s3: only the board's name differs. Included after test_util.h. */
#include <string>

/* The value of one key, the way a host reads it: the line that starts "key=", up to its end. */
static std::string hello_value(const std::string &text, const char *key)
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

static void hello_text_checks(const char *board_name)
{
    static char text[1024];
    std::string t;
    size_t n;

    board_start(BOARD_FW_HDLCGW, "9.8.7");
    n = board_hello_text("Dec 24 2026 10:00:00", 1024u, "cmd,log,stat,event,clock,wifi,state", text, sizeof text);
    t = std::string(text, n);
    CHECK(hello_value(t, "name") == "HDLCGW");
    CHECK(hello_value(t, "version") == "9.8.7");
    CHECK(hello_value(t, "build") == "Dec 24 2026 10:00:00");
    CHECK(hello_value(t, "maxframe") == "1024");
    CHECK(hello_value(t, "caps") == "cmd,log,stat,event,clock,wifi,state");
    CHECK(hello_value(t, "chip") == "ESP32-S2-stub");          /* what the chip stand-in answers */
    /* The board the firmware was built for; until 0.3.5 this said "LOLIN S2 Mini" on an S3 too. */
    if (hello_value(t, "board") != board_name)
    {
        printf("  board=[%s], expected [%s]\n", hello_value(t, "board").c_str(), board_name);
    }
    CHECK(hello_value(t, "board") == board_name);
    /* The first keys in the order they always had, so a dump reads the same. */
    CHECK(t.compare(0, 26, "name=HDLCGW\nversion=9.8.7\n") == 0);
    /* The hardware facts follow as whole lines; the text ends at a line end and holds no
     * end mark. */
    CHECK(hello_value(t, "cores") != "(no such key)");
    CHECK(hello_value(t, "ramfree") != "(no such key)");
    CHECK(hello_value(t, "psram") != "(no such key)");
    CHECK(hello_value(t, "vddspi") != "(no such key)");
    CHECK(n > 0u && text[n - 1u] == '\n');
    CHECK(t.find('\0') == std::string::npos);

    /* The other firmware: its own name and version, the same keys. */
    board_start(BOARD_FW_XMSGGW, "1.2.3");
    n = board_hello_text("b", 1024u, "cmd,log,stat,event,clock,state", text, sizeof text);
    t = std::string(text, n);
    CHECK(hello_value(t, "name") == "XMSGGW");
    CHECK(hello_value(t, "version") == "1.2.3");
    CHECK(hello_value(t, "caps") == "cmd,log,stat,event,clock,state");

    /* Little room: what fits, nothing past it. */
    memset(text, '#', sizeof text);
    n = board_hello_text("b", 1024u, "c", text, 20);
    CHECK(n <= 20u);
    CHECK_EQ(text[20], '#');
    CHECK(hello_value(std::string(text, n), "name") == "XMSGGW");
    CHECK_EQ((int)board_hello_text("b", 1024u, "c", text, 0), 0);
}
