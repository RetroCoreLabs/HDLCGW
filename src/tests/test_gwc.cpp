/* PC test of XMSGGW/gw_console.cpp: the console on telnet lines - the welcome text, login,
 * the node-number question, commands through the real command table, hang up, full places.
 * The real gw_console, users, settings, term, names and commands files run here; the telnet
 * task, USB task and board are scripted stand-ins (stubs/fw_stubs.cpp). */
#include <string.h>
#include <string>
#include <Arduino.h>
#include "gw_console.h"
#include "settings.h"
#include "users.h"
#include "Preferences.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "fw_stubs.h"
#include "test_util.h"

static uint32_t g_now = 1000;

/* Run the console for ms milliseconds of node-task passes. */
static void run(uint32_t ms)
{
    for (uint32_t i = 0; i < ms; i++)
    {
        g_now++;
        stub_set_millis(g_now);          /* gw_console_restart reads millis(), the pass gets now */
        gw_console_pass(NULL, g_now);
    }
}

/* The client types, then the board runs, and what came back is returned. */
static std::string say(int c, const char *text, uint32_t ms = 40)
{
    fw_tel_clear(c);
    fw_tel_type(c, text);
    run(ms);
    return fw_tel_screen(c);
}

static bool has(const std::string &s, const char *part)
{
    return s.find(part) != std::string::npos;
}

static void start_clean(void)
{
    stub_nvs_erase_all();
}

static void welcome_and_login(void)
{
    start_clean();
    CHECK_EQ(gw_console_init(), 0);
    fw_tel_open(0);
    run(60);
    std::string w = fw_tel_screen(0);
    CHECK(has(w, "Welcome to XMSGGW"));
    CHECK(has(w, "no node number"));
    /* The PC has a real clock: a date, "20yy-..", where the board before NTP says "not set". */
    CHECK(has(w, "Time: 20") || has(w, "Time: not set"));
    CHECK(has(w, "Up: 0 d 00:"));
    CHECK(fw_tel_state(0) == TELNET_CONN_OPEN);

    /* A wrong user and a wrong password: the same answer for both, no hint which was wrong. */
    std::string r = say(0, "nosuchuser\r");
    r += say(0, "wrongpass\r", 3000);
    CHECK(has(r, "Login incorrect"));
    CHECK(!has(r, "No such user"));
    CHECK(!fw_tel_closed(0));
}

/* Log in as admin with the first-start password and set a new one. */
static void admin_login(int c, const char *new_pw)
{
    std::string r = say(c, "admin\r");
    CHECK(has(r, "password:"));
    r = say(c, "admin\r");
    CHECK(has(r, "You must set a new password before going on."));
    r = say(c, (std::string(new_pw) + "\r").c_str());
    CHECK(has(r, "again:"));
    r = say(c, (std::string(new_pw) + "\r").c_str());
    CHECK(has(r, "password changed"));
    CHECK(has(r, "XMSG> "));
}

static void add_user(const char *name, const char *pw, AuthLevel level)
{
    AuthUser u;
    memset(&u, 0, sizeof u);
    CHECK_EQ(auth_user_make(&u, name, pw, 10, users_random()), 0);
    u.level = level;
    CHECK_EQ(users_put(&u), 0);
}

/* Leave nothing open for the next scenario: every client goes, the board notices. */
static void everybody_leaves(void)
{
    for (int i = 0; i < TELNET_TASK_USERS; i++)
    {
        if (fw_tel_state(i) != TELNET_CONN_FREE)
        {
            fw_tel_hangup(i);
        }
    }
    run(20);
    for (int i = 0; i < TELNET_TASK_USERS; i++)
    {
        CHECK(fw_tel_state(i) == TELNET_CONN_FREE);
    }
}

static void a_new_password_must_be_typed_twice_the_same(void)
{
    start_clean();
    CHECK_EQ(gw_console_init(), 0);
    fw_tel_open(0);
    run(60);
    say(0, "admin\r");
    say(0, "admin\r");
    say(0, "newpass1\r");
    std::string r = say(0, "different\r");
    CHECK(!has(r, "password changed"));
    CHECK(!has(r, "XMSG> "));
    /* The old password still works: nothing was stored. */
    AuthUser u;
    CHECK_EQ(users_lookup("admin", &u), 0);
    CHECK(auth_user_check(&u, "admin"));
    CHECK(!auth_user_check(&u, "newpass1"));
    everybody_leaves();
}

static void admin_is_asked_for_the_node_number(void)
{
    start_clean();
    CHECK_EQ(gw_console_init(), 0);
    fw_tel_open(0);
    run(60);
    admin_login(0, "newpass1");
    std::string r = fw_tel_screen(0);
    CHECK(has(r, "This gateway has no node number"));
    r = say(0, "70000\r");
    CHECK(has(r, "A node number is 1 to 65535; NODE <n> sets it later."));
    CHECK_EQ(settings_node(), 0);                  /* not stored */
    r = say(0, "102\r");                           /* the question is gone: this is a command now */
    CHECK(!has(r, "Node number 102 stored"));
    CHECK_EQ(settings_node(), 0);
    everybody_leaves();

    /* A second admin session: asked again, since there is still no number. A number stores. */
    fw_tel_open(1);
    run(60);
    r = say(1, "admin\r");
    r = say(1, "newpass1\r");
    CHECK(has(r, "This gateway has no node number"));
    r = say(1, "102\r");
    CHECK(has(r, "Node number 102 stored. RESTART starts the link with it."));
    CHECK_EQ(settings_node(), 102);
    /* Not asked any more, and the welcome text names the node. The text is rebuilt once a
     * second (banner_refresh), so a connection within the same second as the change still
     * reads "no node number"; wait the second out. */
    run(1100);
    fw_tel_open(2);
    run(60);
    CHECK(has(fw_tel_screen(2), "node 102"));
    r = say(2, "admin\r");
    r = say(2, "newpass1\r");
    CHECK(!has(r, "This gateway has no node number"));
    everybody_leaves();
}

static void a_command_answers_the_question_by_being_one(void)
{
    start_clean();
    CHECK_EQ(gw_console_init(), 0);
    fw_tel_open(0);
    run(60);
    admin_login(0, "newpass1");
    std::string r = say(0, "NODE\r");
    CHECK(has(r, "stored node number 0, running as"));
    r = say(0, "NODE 77\r");
    CHECK(has(r, "node number 77 stored; RESTART to use it"));
    CHECK_EQ(settings_node(), 77);
    r = say(0, "NODE 0\r");
    CHECK(has(r, "NODE takes a number from 1 to 65535"));
    r = say(0, "NODE 65536\r");
    CHECK(has(r, "NODE takes a number from 1 to 65535"));
    CHECK_EQ(settings_node(), 77);
    /* The question was dropped by the first NODE: a number typed now is no answer to it. */
    r = say(0, "102\r", 100);
    CHECK(has(r, "Unknown command '102'"));
    CHECK_EQ(settings_node(), 77);
    everybody_leaves();
}

static void an_ordinary_user_may_not_do_admin_things(void)
{
    start_clean();
    CHECK_EQ(gw_console_init(), 0);
    add_user("bob", "bobpw", AUTH_LEVEL_USER);
    fw_tel_open(0);
    run(60);
    say(0, "bob\r");
    std::string r = say(0, "bobpw\r");
    CHECK(has(r, "Logged in."));
    CHECK(!has(r, "This gateway has no node number"));     /* only an admin is asked */
    /* The administrator's commands do not exist for a user: the same answer as for a word
     * that is no command, from whichever table the command comes (the console core's USERS,
     * the gateway's BAUD, this console's NODE and RESTART). Nothing is posted to the console
     * task for them. */
    int posted = g_job_runs;
    const char *refused[] = { "USERS", "BAUD 9600", "NODE 5", "RESTART", "CLOC OFF" };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++)
    {
        r = say(0, (std::string(refused[i]) + "\r").c_str(), 100);
        CHECK(has(r, "Unknown command"));
    }
    /* FIRMWARE is every user's to look at; its SWITCH is the administrator's. */
    r = say(0, "FIRMWARE SWITCH\r", 100);
    CHECK(has(r, "FIRMWARE has no 'SWITCH'."));
    CHECK_EQ(g_job_runs, posted);
    CHECK_EQ(settings_node(), 0);
    /* STAT is allowed for a user and runs through the job runner. */
    int runs = g_job_runs;
    r = say(0, "STAT\r", 100);
    CHECK(has(r, "Line 38400 bit/s"));
    CHECK_EQ(g_job_runs, runs + 1);
    r = say(0, "FROBNICATE\r", 100);
    CHECK(has(r, "Unknown command 'FROBNICATE'. HELP lists the commands."));
    everybody_leaves();
}

/* One list for every table (2026-12-22): the console core's commands, the file commands, this
 * console's own and the gateway's are found, explained and checked for rights by one engine
 * (libxmsg cli/cli.h). */
static void one_list_of_commands_from_four_tables(void)
{
    start_clean();
    CHECK_EQ(gw_console_init(), 0);
    add_user("bob", "bobpw", AUTH_LEVEL_USER);
    fw_tel_open(0);
    fw_tel_open(1);
    run(60);
    admin_login(0, "newpass1");
    say(1, "bob\r");
    say(1, "bobpw\r");

    /* Plain HELP is the short list with this gateway's own last lines; HELP ALL has every
     * table's rows under headings. */
    std::string r = say(0, "HELP\r", 100);
    CHECK(has(r, "XMSGGW - the commands you need (HELP ALL lists every one)"));
    CHECK(has(r, "CONNECT") && has(r, "STATUS") && has(r, "NODE") && has(r, "WIFI"));
    CHECK(has(r, "First time: SETUP, NODE <n>, RESTART, then STATUS."));
    CHECK(!has(r, "  SINTRAN  ") && !has(r, "LIST-FILES"));
    r = say(0, "HELP ALL\r", 100);
    CHECK(has(r, "XMSGGW - every command"));
    CHECK(has(r, "Sessions and systems") && has(r, "Files on a SINTRAN machine"));
    CHECK(has(r, "  CONNECT  ") && has(r, "  LIST-FILES  ") && has(r, "  SINTRAN  ")
          && has(r, "  BAUD  ") && has(r, "  RESTART  ") && has(r, "  USERS  ") && has(r, "  NODE  "));
    /* A user's list has no administrator's command from any of the tables. */
    r = say(1, "HELP ALL\r", 100);
    CHECK(has(r, "CONNECT") && has(r, "LIST-FILES") && has(r, "STATUS") && has(r, "FIRMWARE"));
    CHECK(!has(r, "  BAUD  ") && !has(r, "  SINTRAN  ") && !has(r, "  RESTART  ")
          && !has(r, "  USERS  ") && !has(r, "  NODE  "));
    /* A short form of a gateway command: found by the console, run by the console task. */
    int runs = g_job_runs;
    r = say(0, "bau\r", 100);
    CHECK_EQ(g_job_runs, runs + 1);
    CHECK(!has(r, "Unknown command"));
    r = say(1, "statu\r", 100);
    CHECK_EQ(g_job_runs, runs + 2);
    CHECK(has(r, "Line ") && has(r, "Board "));

    /* A start that fits commands of three tables is listed, and nothing runs. */
    r = say(0, "LI\r", 100);
    CHECK(has(r, "'LI' fits more than one: LIST, LIST-FILES, LINK. Type more of the word."));
    CHECK_EQ(g_job_runs, runs + 2);

    /* Help for a gateway command is written at once, to the user who asked, with the limits
     * of this chip; the console task is not asked. */
    r = say(0, "BAUD ?\r", 100);
    /* (The test line is a 7-bit one, so [ | ] come out as < ! >: the console's rule for
     * Norwegian TDV terminals holds for the engine's text too.) */
    CHECK(has(r, "BAUD <<bit/s>!MAX!DEFAULT>") && has(r, "Line speed") && has(r, "BAUD MAX"));
    CHECK_EQ(g_job_runs, runs + 2);
    r = say(1, "wifi ?\r", 100);
    CHECK(has(r, "WIFI SCAN") && !has(r, "WIFI JOIN <name>"));

    /* What is for the USB console is refused on telnet, also for the administrator; a
     * command that cannot be undone needs its full name. */
    r = say(0, "WIFI SHOW\r", 100);
    CHECK(has(r, "WIFI SHOW is for the USB console only."));
    r = say(0, "TERM CONNECT 100\r", 100);
    CHECK(has(r, "TERM is for the USB console only."));
    r = say(0, "FIRMWARE SWIT\r", 100);
    CHECK(has(r, "Type SWITCH in full"));
    r = say(0, "RESTAR\r", 100);
    CHECK(has(r, "Type RESTART in full"));
    CHECK_EQ(g_job_runs, runs + 2);

    /* The view is each user's own, and a posted command runs with it: the administrator's
     * STATUS has the extra lines after ADVANCED ON, the user's does not. */
    std::string short_status = say(0, "STATUS\r", 100);
    r = say(0, "ADVANCED ON\r", 100);
    CHECK(has(r, "View: full."));
    std::string full_status = say(0, "STATUS\r", 100);
    CHECK(full_status.size() > short_status.size());
    std::string bobs = say(1, "STATUS\r", 100);
    CHECK(bobs.size() < full_status.size());
    everybody_leaves();
}

static void two_users_see_each_other_in_who(void)
{
    start_clean();
    CHECK_EQ(gw_console_init(), 0);
    add_user("bob", "bobpw", AUTH_LEVEL_USER);
    add_user("eve", "evepw", AUTH_LEVEL_USER);
    fw_tel_open(0);
    fw_tel_open(1);
    run(60);
    say(0, "bob\r");
    say(0, "bobpw\r");
    say(1, "eve\r");
    say(1, "evepw\r");
    std::string r = say(0, "WHO\r");
    CHECK(has(r, "bob "));
    CHECK(has(r, "eve "));
    CHECK(has(r, "192.168.1.20:50000"));
    CHECK(has(r, "192.168.1.21:50001"));
    /* eve leaves: her place is free again and WHO no longer lists her. */
    fw_tel_hangup(1);
    run(20);
    CHECK(fw_tel_state(1) == TELNET_CONN_FREE);
    r = say(0, "WHO\r");
    CHECK(has(r, "bob "));
    CHECK(!has(r, "eve "));
    everybody_leaves();
}

static void exit_closes_the_connection(void)
{
    start_clean();
    CHECK_EQ(gw_console_init(), 0);
    add_user("bob", "bobpw", AUTH_LEVEL_USER);
    fw_tel_open(0);
    run(60);
    say(0, "bob\r");
    say(0, "bobpw\r");
    CHECK(!fw_tel_closed(0));
    say(0, "EXIT\r", 100);
    CHECK(fw_tel_closed(0));
    run(20);
    CHECK(fw_tel_state(0) == TELNET_CONN_FREE);
    everybody_leaves();
}

static void a_restart_says_goodbye_then_restarts(void)
{
    start_clean();
    CHECK_EQ(gw_console_init(), 0);
    fw_tel_open(0);
    run(60);
    admin_login(0, "newpass1");
    say(0, "99\r");
    int before = ESP.restarts;
    std::string r = say(0, "RESTART\r", 100);
    CHECK(has(r, "restarting; every session ends"));
    CHECK_EQ(ESP.restarts, before);                /* not yet: the text must reach the user */
    CHECK(!fw_tel_closed(0));
    r = say(0, "", 600);                           /* after 500 ms: the goodbye and the close */
    CHECK(has(r, "XMSGGW: restarting now. Connection closed."));
    CHECK(fw_tel_closed(0));
    CHECK_EQ(ESP.restarts, before);
    run(900);                                      /* after 800 ms more: the restart itself */
    /* The real ESP.restart() never returns; the stand-in does, so the pass calls it again on
     * every following pass. One or more calls is the restart. */
    CHECK(ESP.restarts > before);
}

int main(void)
{
    printf("[gw_console]\n");
    welcome_and_login();
    everybody_leaves();
    a_new_password_must_be_typed_twice_the_same();
    admin_is_asked_for_the_node_number();
    a_command_answers_the_question_by_being_one();
    an_ordinary_user_may_not_do_admin_things();
    one_list_of_commands_from_four_tables();
    two_users_see_each_other_in_who();
    exit_closes_the_connection();
    CHECK(stub_heap_guards_ok());
    CHECK_EQ(stub_sem_held_count(), 0);
    a_restart_says_goodbye_then_restarts();   /* last: it leaves the restart flag set */
    TEST_DONE();
}
