/* PC test of common/cli_view.cpp: the view flag, the STATUS line format, the short list check. */
#include <stdio.h>
#include <string>
#include <string.h>
#include "cli_view.h"
#include "test_util.h"

static std::string g_out;
static void say(const char *text) { g_out += text; }

int main(void)
{
    printf("[cli_view]\n");

    /* The short view is the start state. */
    CHECK(!cli_advanced());
    cli_set_advanced(true);
    CHECK(cli_advanced());
    cli_set_advanced(false);
    CHECK(!cli_advanced());

    CHECK_EQ(strcmp(cli_state_name(CLI_STATE_OK), "OK"), 0);
    CHECK_EQ(strcmp(cli_state_name(CLI_STATE_WAIT), "WAIT"), 0);
    CHECK_EQ(strcmp(cli_state_name(CLI_STATE_PROBLEM), "PROBLEM"), 0);
    CHECK_EQ(strcmp(cli_state_name(CLI_STATE_OFF), "off"), 0);
    CHECK_EQ(strcmp(cli_state_name((cli_state)99), "?"), 0);

    /* Columns: label padded to 8, state padded to 8, then the text, CR LF. */
    g_out.clear();
    cli_status_begin();
    cli_status_line(say, "Line", CLI_STATE_OK, "307200 bit/s");
    CHECK_EQ(strcmp(g_out.c_str(), "Line     OK       307200 bit/s\r\n"), 0);

    /* All fine: Healthy. */
    g_out.clear();
    cli_status_end(say);
    CHECK_EQ(strcmp(g_out.c_str(), "Healthy.\r\n"), 0);

    /* WAIT and off are not faults. */
    cli_status_begin();
    cli_status_line(NULL, "WiFi", CLI_STATE_OFF, "off");
    cli_status_line(NULL, "Remote", CLI_STATE_WAIT, "connecting");
    g_out.clear();
    cli_status_end(say);
    CHECK_EQ(strcmp(g_out.c_str(), "Healthy.\r\n"), 0);

    /* The FIRST problem is the one named, not the last. */
    cli_status_begin();
    cli_status_line(NULL, "Line", CLI_STATE_PROBLEM, "3 bad frames");
    cli_status_line(NULL, "WiFi", CLI_STATE_PROBLEM, "no network");
    g_out.clear();
    cli_status_end(say);
    CHECK_EQ(strcmp(g_out.c_str(), "Look at: Line - 3 bad frames\r\n"), 0);

    /* A new STATUS forgets the old problem. */
    cli_status_begin();
    g_out.clear();
    cli_status_end(say);
    CHECK_EQ(strcmp(g_out.c_str(), "Healthy.\r\n"), 0);

    /* "1 time", every other count "times" (0 too). */
    CHECK_EQ(strcmp(cli_times(1), "time"), 0);
    CHECK_EQ(strcmp(cli_times(0), "times"), 0);
    CHECK_EQ(strcmp(cli_times(2), "times"), 0);
    CHECK_EQ(strcmp(cli_times(4000000000u), "times"), 0);

    /* NULL arguments do not crash. */
    cli_status_line(NULL, NULL, CLI_STATE_OK, NULL);
    cli_status_end(NULL);

    /* The short list check ignores case and stops at the NULL. */
    static const char *const LIST[] = { "STATUS", "WIFI", NULL };
    CHECK(cli_on_list("status", LIST));
    CHECK(cli_on_list("WiFi", LIST));
    CHECK(!cli_on_list("RXDMA", LIST));
    CHECK(!cli_on_list("", LIST));
    CHECK(!cli_on_list(NULL, LIST));
    CHECK(!cli_on_list("WIFI", NULL));

    TEST_DONE();
}
