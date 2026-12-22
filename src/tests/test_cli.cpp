/* PC test of common/cli.cpp, the command engine both firmwares share, against a small table
 * of its own: finding a command (full name, shortened, unclear, typo), sub-commands, the
 * flags, every form of help, and the output helpers. */
#include <stdio.h>
#include <string>
#include <string.h>
#include "cli.h"
#include "cli_view.h"
#include "test_util.h"

static std::string g_out;      /* what the engine printed */
static std::string g_ran;      /* which handlers ran, with their arguments: "status();join(a b);" */

static void say(const char *text) { g_out += text; }
static void note(const char *who, const char *args)
{
    g_ran += who;
    g_ran += "(";
    g_ran += (args != NULL) ? args : "<null>";
    g_ran += ");";
}
static void h_status(const char *a) { note("status", a); }
static void h_stat(const char *a) { note("stat", a); }
static void h_setup(const char *a) { note("setup", a); }
static void h_send(const char *a) { note("send", a); }
static void h_reset(const char *a) { note("reset", a); }
static void h_wifi(const char *a) { note("wifi", a); }
static void h_join(const char *a) { note("join", a); }
static void h_scan(const char *a) { note("scan", a); }
static void h_pass(const char *a) { note("pass", a); }
static void h_clear(const char *a) { note("clear", a); }
static void h_remote(const char *a) { note("remote", a); }
static void h_off(const char *a) { note("off", a); }
static void h_old(const char *a) { note("old", a); }
static void h_baud(const char *a) { note("baud", a); }
static void explain_baud(void) { say("  the limits of this chip\r\n"); }

static const cli_command WIFI_SUBS[] = {
    { "JOIN", 0, 0, "<name> <password>", "Connect in one step", "A name with spaces: SETUP.", h_join, NULL, NULL },
    { "SCAN", 0, 0, "", "List the networks", NULL, h_scan, NULL, NULL },
    { "PASS", 0, CLI_LITERAL, "<password>", "Store the password", NULL, h_pass, NULL, NULL },
    { "CLEAR", 0, CLI_EXACT, "", "Erase the settings", NULL, h_clear, NULL, NULL },
    CLI_END
};
static const cli_command REMOTE_SUBS[] = {
    { "OFF", 0, 0, "", "No TCP", NULL, h_off, NULL, NULL },
    CLI_END
};
static const cli_command ROWS[] = {
    { "SETUP", 0, CLI_SHORT, "", "Guided setup", NULL, h_setup, NULL, NULL },
    { "STATUS", 0, CLI_SHORT, "", "Health on one screen", "Each row ends in OK.\nSecond line.", h_status, NULL, NULL },
    { "STAT", 1, 0, "", "Every counter", NULL, h_stat, NULL, NULL },
    { "SEND", 1, 0, "<hex bytes>", "Send raw bytes", NULL, h_send, NULL, NULL },
    { "WIFI", 0, CLI_SHORT, "", "The WiFi network", "Example: WIFI JOIN Home pw", h_wifi, WIFI_SUBS, NULL },
    { "REMOTE", 0, CLI_FREE, "<host> <port>", "Frames over TCP", NULL, h_remote, REMOTE_SUBS, NULL },
    { "BAUD", 1, 0, "[<bit/s>]", "Line speed", NULL, h_baud, NULL, explain_baud },
    { "RESET", 2, CLI_EXACT, "", "Restart the board", NULL, h_reset, NULL, NULL },
    { "OLDNAME", 2, CLI_HIDDEN, "", "An old spelling", NULL, h_old, NULL, NULL },
    CLI_END
};
static const char *const GROUPS[] = { "Start here", "Line", "Board", "Empty group", NULL };
static const cli_table T = { "TESTGW", ROWS, GROUPS, say, "First time: SETUP.\nSecond footer line." };

static std::string run(const char *line)
{
    g_out.clear();
    g_ran.clear();
    cli_run(&T, line);
    return g_out;
}
static std::string help(const char *args)
{
    g_out.clear();
    cli_help(&T, args);
    return g_out;
}
static bool has(const std::string &s, const char *p) { return s.find(p) != std::string::npos; }

static void finding_a_command(void)
{
    /* The full name, any case, spaces before it; arguments reach the handler without the
     * spaces in front, and with the ones behind (a password may end in a space). */
    run("STATUS");
    CHECK(g_ran == "status(<null>);");
    run("  status  ");
    CHECK(g_ran == "status(<null>);");
    run("SEND   01 02 ");
    CHECK(g_ran == "send(01 02 );");
    CHECK(run("").empty() && g_ran.empty());
    CHECK(run("    ").empty() && g_ran.empty());

    /* STAT is STAT although STATUS starts the same; STATU can only be STATUS. */
    run("STAT");
    CHECK(g_ran == "stat(<null>);");
    run("statu");
    CHECK(g_ran == "status(<null>);");
    run("wi sc");
    CHECK(g_ran == "scan(<null>);");

    /* A start that fits several is listed, nothing runs. One letter is never enough. */
    std::string r = run("ST");
    CHECK(g_ran.empty());
    CHECK(has(r, "'ST' fits more than one: STATUS, STAT. Type more of the word."));
    r = run("S");
    CHECK(g_ran.empty());
    CHECK(has(r, "Unknown command 'S'."));

    /* A typo is answered with the closest name and not run. */
    r = run("STATSU");
    CHECK(g_ran.empty());
    CHECK(has(r, "Unknown command 'STATSU'. Did you mean STATUS? HELP lists the commands."));
    r = run("XYZZY");
    CHECK(has(r, "Unknown command 'XYZZY'. HELP lists the commands."));
    CHECK(!has(r, "Did you mean"));

    /* A one-way command is not run from a short form. */
    r = run("RES");
    CHECK(g_ran.empty());
    CHECK(has(r, "Type RESET in full"));
    run("reset");
    CHECK(g_ran == "reset(<null>);");

    /* A hidden row works by its full name only and is never suggested or listed. */
    run("OLDNAME x");
    CHECK(g_ran == "old(x);");
    r = run("OLDNA");
    CHECK(g_ran.empty());
    CHECK(!has(r, "OLDNAME"));

    /* cli_find, as XMSGGW's rights check uses it. */
    int n = -1;
    CHECK(cli_find(&T, "statu rest", &n) == &ROWS[1]);
    CHECK_EQ(n, 1);
    CHECK(cli_find(&T, "ST", &n) == NULL);
    CHECK_EQ(n, 2);
    CHECK(cli_find(&T, "NOPE", &n) == NULL);
    CHECK_EQ(n, 0);
    CHECK(cli_find(&T, NULL, NULL) == NULL);
}

static void sub_commands(void)
{
    run("WIFI");
    CHECK(g_ran == "wifi(<null>);");
    run("WIFI JOIN  Home  secret pw ");
    CHECK(g_ran == "join(Home  secret pw );");
    run("wifi scan");
    CHECK(g_ran == "scan(<null>);");

    /* A word that is no sub-command: named, with the list, nothing runs. */
    std::string r = run("WIFI BOGUS 1");
    CHECK(g_ran.empty());
    CHECK(has(r, "WIFI has no 'BOGUS'. It takes: JOIN, SCAN, PASS, CLEAR. WIFI ? explains them."));
    r = run("WIFI SCNA");
    CHECK(has(r, "WIFI has no 'SCNA'. Did you mean WIFI SCAN?"));

    /* A one-way sub-command needs its full name too. */
    r = run("WIFI CLE");
    CHECK(g_ran.empty());
    CHECK(has(r, "Type CLEAR in full"));
    run("WIFI CLEAR");
    CHECK(g_ran == "clear(<null>);");

    /* A command that also takes free words: its sub-commands by full name only, anything
     * else to its own handler. A host called "of" is a host, not OFF. */
    run("REMOTE OFF");
    CHECK(g_ran == "off(<null>);");
    run("REMOTE of 1362");
    CHECK(g_ran == "remote(of 1362);");
    run("REMOTE 192.168.1.180 10362");
    CHECK(g_ran == "remote(192.168.1.180 10362);");
}

static void asking_for_help(void)
{
    cli_set_advanced(false);

    /* The short list: only the rows marked short, the names in one column, the footer. */
    std::string h = help(NULL);
    CHECK(has(h, "TESTGW - the commands you need (HELP ALL lists every one)\r\n"));
    CHECK(has(h, "  SETUP   Guided setup\r\n"));
    CHECK(has(h, "  STATUS  Health on one screen\r\n"));
    CHECK(has(h, "  WIFI    The WiFi network\r\n"));
    CHECK(!has(h, "SEND"));
    CHECK(!has(h, "RESET"));
    CHECK(has(h, "First time: SETUP.\r\nSecond footer line.\r\n"));
    CHECK(help("") == h);
    CHECK(run("?") == h);

    /* Every command: under the group headings, a group with no row gets no heading, a
     * hidden row is not there. The full view makes this the plain HELP. */
    std::string all = help("ALL");
    CHECK(has(all, "TESTGW - every command\r\n"));
    CHECK(has(all, "\r\nStart here\r\n  SETUP   Guided setup\r\n"));
    CHECK(has(all, "\r\nLine\r\n  STAT    Every counter\r\n  SEND    Send raw bytes\r\n"));
    CHECK(has(all, "\r\nBoard\r\n  RESET   Restart the board\r\n"));
    CHECK(!has(all, "Empty group"));
    CHECK(!has(all, "OLDNAME"));
    CHECK(help("all") == all);
    cli_set_advanced(true);
    CHECK(help(NULL) == all);
    cli_set_advanced(false);

    /* One command: usage line, summary, long text line by line. All three spellings. */
    std::string one = help("STATUS");
    CHECK(has(one, "STATUS\r\n  Health on one screen\r\n\r\n  Each row ends in OK.\r\n  Second line.\r\n"));
    CHECK(run("STATUS ?") == one);
    CHECK(g_ran.empty());                          /* asking for help runs nothing */
    CHECK(run("STATUS HELP") == one);
    CHECK(run("? STATUS") == one);
    CHECK(help("statu") == one);
    CHECK(has(help("SEND"), "SEND <hex bytes>\r\n  Send raw bytes\r\n"));

    /* A command with sub-commands lists them in columns, then its long text. */
    std::string w = help("WIFI");
    CHECK(has(w, "WIFI\r\n  The WiFi network\r\n"));
    CHECK(has(w, "  WIFI JOIN <name> <password>  Connect in one step\r\n"));
    CHECK(has(w, "  WIFI SCAN                    List the networks\r\n"));
    CHECK(has(w, "\r\n  Example: WIFI JOIN Home pw\r\n"));
    CHECK(run("WIFI ?") == w);

    /* A sub-command, both ways. */
    std::string j = help("WIFI JOIN");
    CHECK(has(j, "WIFI JOIN <name> <password>\r\n  Connect in one step\r\n\r\n  A name with spaces: SETUP.\r\n"));
    CHECK(run("WIFI JOIN ?") == j);
    CHECK(g_ran.empty());
    CHECK(has(help("WIFI NOPE"), "WIFI has no 'NOPE'. Here is WIFI:"));

    /* Text as typed: after PASS a "?" is the password, not a question. */
    run("WIFI PASS ?");
    CHECK(g_ran == "pass(?);");

    /* The run-time part of a command's help. */
    CHECK(has(help("BAUD"), "BAUD [<bit/s>]\r\n  Line speed\r\n\r\n  the limits of this chip\r\n"));

    /* Help for what does not exist. */
    CHECK(has(help("STATSU"), "Unknown command 'STATSU'. Did you mean STATUS?"));
    CHECK(has(help("ST"), "'ST' fits more than one"));
}

static void helpers(void)
{
    CHECK_EQ(cli_on_off("ON"), 1);
    CHECK_EQ(cli_on_off("on  "), 1);
    CHECK_EQ(cli_on_off("Off"), 0);
    CHECK_EQ(cli_on_off(NULL), -1);
    CHECK_EQ(cli_on_off("   "), -1);
    CHECK_EQ(cli_on_off("MAYBE"), -2);
    CHECK_EQ(cli_on_off("ON X"), -2);
    CHECK_EQ(cli_on_off("ONE"), -2);

    g_out.clear();
    cli_heading(say, "Line");
    cli_field(say, "Bytes received", "%u of %d", 12u, 40);
    CHECK(g_out == "Line\r\n  Bytes received               12 of 40\r\n");

    /* Nothing to print to, nothing to read: no crash. */
    cli_run(NULL, "STATUS");
    cli_run(&T, NULL);
    cli_help(NULL, NULL);
    cli_heading(NULL, "x");
    cli_field(NULL, "x", "y");
}

int main(void)
{
    printf("[cli]\n");
    finding_a_command();
    sub_commands();
    asking_for_help();
    helpers();
    TEST_DONE();
}
