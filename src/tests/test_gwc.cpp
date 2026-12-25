/* PC test of XMSGGW/gw_console.cpp: the console on telnet lines - the welcome text, login,
 * the node-number question, commands through the real command table, hang up, full places.
 * The real gw_console, users, settings, term, names and commands files run here; the telnet
 * task, USB task and board are scripted stand-ins (stubs/fw_stubs.cpp). */
#include <string.h>
#include <string>
#include <Arduino.h>
#include "gw_console.h"
#include "settings.h"
#include "sintran_accounts.h"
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
    /* The same for UPDATE: asking GitHub is every user's, fetching is the administrator's. */
    r = say(0, "UPDATE CHECK\r", 100);
    CHECK(has(r, "update-check"));
    r = say(0, "UPDATE GET\r", 100);
    CHECK(has(r, "UPDATE has no 'GET'."));
    CHECK(!has(r, "update-get"));
    /* STAT is allowed for a user and runs through the job runner. */
    int runs = g_job_runs;
    r = say(0, "STAT\r", 100);
    CHECK(has(r, "Frames           good      bad        bytes"));   /* a person: the short form */
    CHECK(has(r, "More: STAT LINE, STAT LINK"));
    CHECK_EQ(g_job_runs, runs + 1);
    r = say(0, "stat line\r", 100);                                  /* one group, also a user's */
    CHECK(has(r, "  Transmit clock               38400 bit/s"));
    CHECK_EQ(g_job_runs, runs + 2);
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
    CHECK(has(r, "BAUD <<bit/s>!MAX!DEFAULT>") && has(r, "Show or set the speed") && has(r, "BAUD MAX"));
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

/* One file as SINTRAN would send it. */
static FaFileEntry a_file(const char *name, const char *type, uint16_t index)
{
    FaFileEntry e;
    memset(&e, 0, sizeof e);
    snprintf(e.name, sizeof e.name, "%s", name);
    snprintf(e.type, sizeof e.type, "%s", type);
    e.header = 0x8000u;
    e.object_index = index;
    e.next_version = index;      /* one version only: its own index */
    e.prev_version = index;
    e.open_total = 1;
    e.pages = 2;
    e.bytes = 3000;
    e.has_bytes = true;
    return e;
}

/* LIST-FILES, FILE-STAT and COPY-TERM (the real file_console.cpp): each is a row of the
 * console's command list with its own function. A wrong line is answered at once; a good one
 * asks SINTRAN (a scripted job here) and the answer comes later, the prompt after it. */
static void the_file_commands_run_from_their_rows(void)
{
    start_clean();
    CHECK_EQ(gw_console_init(), 0);
    fw_file_reset();
    CHECK_EQ(settings_alias_set("D100", 100), 0);
    add_user("bob", "bobpw", AUTH_LEVEL_USER);
    fw_tel_open(0);
    fw_tel_open(1);
    run(60);
    admin_login(0, "newpass1");          /* leaves the node-number question waiting */
    say(1, "bob\r");
    say(1, "bobpw\r");

    /* Wrong lines: answered at once with the prompt, and SINTRAN is not asked. */
    std::string r = say(1, "LIST-FILES\r", 100);
    CHECK(has(r, "give a machine: LIST-FILES D100(SYSTEM).\r\nXMSG> "));
    r = say(1, "LIST-FILES NOSUCH(SYSTEM)\r", 100);
    CHECK(has(r, "unknown machine (NAMES lists them).\r\nXMSG> "));
    r = say(1, "LIST-FILES D100\r", 100);               /* bob has no SINTRAN account */
    CHECK(has(r, "give the SINTRAN user, D100(SYSTEM), or ask an admin for a SINTRAN account."));
    r = say(1, "COPY-TERM D100(SYSTEM)\r", 100);
    CHECK(has(r, "give the file: D100(SYSTEM).NAME:TYPE.\r\nXMSG> "));
    r = say(1, "COPY-TERM D100(SYSTEM).CHATKT\r", 100);
    CHECK(has(r, "give the file with its type: NAME:TYPE."));
    r = say(1, "LIST-FILES D100(SYSTEM(open\r", 100);
    CHECK(has(r, "the password is not closed with ')', or is too long."));
    CHECK_EQ(g_fj.starts, 0);
    /* Help comes from the row, and asks nothing. */
    r = say(1, "LIST-FILES ?\r", 100);
    CHECK(has(r, "LIST-FILES D100(SYSTEM).:MODE") && has(r, "The escape key stops a command"));
    r = say(1, "HELP COPY-TERM\r", 100);
    CHECK(has(r, "COPY-TERM D100(SYSTEM).LOAD-MODE:MODE"));
    CHECK_EQ(g_fj.starts, 0);

    /* A good line, by a short form of the word: SINTRAN is asked, no prompt yet. */
    r = say(1, "list-f d100(system(Secret)).:mode\r", 100);
    CHECK_EQ(g_fj.starts, 1);
    CHECK(g_fj.list);
    CHECK_EQ(g_fj.system, 100);
    CHECK_EQ(strcmp(g_fj.user, "SYSTEM"), 0);           /* upper case, as SINTRAN has it */
    CHECK_EQ(strcmp(g_fj.password, "Secret"), 0);       /* a password keeps its case */
    CHECK_EQ(strcmp(g_fj.spec, ":MODE"), 0);
    CHECK(!has(r, "XMSG> "));
    r = say(1, "WHO\r", 100);
    CHECK(has(r, "the command is still running; the escape key stops it"));
    /* One file command at a time for the whole gateway; and the administrator's file command
     * dropped the node-number question, so a number typed after it is no answer to it. */
    r = say(0, "FILE-STAT D100(SYSTEM)\r", 100);
    CHECK(has(r, "Another file command is running on the gateway; try again.\r\nXMSG> "));
    CHECK_EQ(g_fj.starts, 1);
    r = say(0, "102\r", 100);
    CHECK(has(r, "Unknown command '102'"));
    CHECK_EQ(settings_node(), 0);

    /* SINTRAN answers: the directory, two files, then the end. */
    snprintf(g_fj_status.directory, sizeof g_fj_status.directory, "PACK-ONE");
    snprintf(g_fj_status.user, sizeof g_fj_status.user, "SYSTEM");
    FaFileEntry e = a_file("CHATKT", "MODE", 215);
    fw_file_entry(&e);
    e = a_file("LOAD-MODE", "MODE", 38);
    fw_file_entry(&e);
    r = say(1, "", 50);
    CHECK(has(r, "FILE 215 : D100.(PACK-ONE:SYSTEM)CHATKT:MODE;1\r\n"));
    CHECK(has(r, "FILE 38 : D100.(PACK-ONE:SYSTEM)LOAD-MODE:MODE;1\r\n"));
    CHECK(!has(r, "OPENED"));                            /* the short list has no statistics */
    CHECK(!has(r, "XMSG> "));
    g_fj_status.state = FILE_JOB_ENDED;
    r = say(1, "", 50);
    CHECK(has(r, "XMSG> "));
    CHECK(!has(r, "No such file"));
    CHECK_EQ(g_fj.releases, 1);
    r = say(1, "WHO\r", 100);                            /* the console is the user's again */
    CHECK(has(r, "bob "));

    /* The long word SINTRAN users know, typed in full: the statistics of each file. */
    r = say(1, "FILE-STATISTICS D100(SYSTEM).CHATKT:MODE\r", 100);
    CHECK_EQ(g_fj.starts, 2);
    CHECK(g_fj.list);
    CHECK_EQ(strcmp(g_fj.spec, "CHATKT:MODE"), 0);
    CHECK_EQ(strcmp(g_fj.password, ""), 0);
    snprintf(g_fj_status.directory, sizeof g_fj_status.directory, "PACK-ONE");
    e = a_file("CHATKT", "MODE", 215);
    fw_file_entry(&e);
    g_fj_status.state = FILE_JOB_ENDED;
    r = say(1, "", 50);
    CHECK(has(r, "FILE 215 : D100.(PACK-ONE:SYSTEM)CHATKT:MODE;1\r\n"));
    CHECK(has(r, "           OPENED 1 TIME\r\n"));
    CHECK(has(r, "           2 PAGES , 3000 BYTES IN FILE\r\n"));
    CHECK(has(r, "XMSG> "));
    CHECK_EQ(g_fj.releases, 2);

    /* Nothing matched, and SINTRAN refusing: said in words, then the prompt. */
    r = say(1, "FILE-STAT D100(SYSTEM).NOPE:MODE\r", 100);
    g_fj_status.state = FILE_JOB_ENDED;
    r = say(1, "", 50);
    CHECK(has(r, "No such file.\r\nXMSG> "));
    r = say(1, "LIST-FILES D100(SYSTEM)\r", 100);
    g_fj_status.state = FILE_JOB_ENDED;
    g_fj_status.result = -7;
    r = say(1, "", 50);
    CHECK(has(r, "Scripted reason -7.\r\nXMSG> "));
    CHECK_EQ(g_fj.releases, 4);

    /* COPY-TERM reads one file: its bytes with bit 7 cleared, then the prompt on its own line. */
    r = say(1, "copy-t D100(SYSTEM).LOAD-MODE:MODE\r", 100);
    CHECK_EQ(g_fj.starts, 5);
    CHECK(!g_fj.list);
    CHECK_EQ(strcmp(g_fj.spec, "LOAD-MODE:MODE"), 0);
    fw_file_bytes("@LO\xC1" "D\r\n", 7);                 /* 0xC1 is 'A' with bit 7 set */
    g_fj_status.state = FILE_JOB_ENDED;
    r = say(1, "", 50);
    CHECK(has(r, "@LOAD\r\n\r\nXMSG> "));
    CHECK_EQ(g_fj.releases, 5);

    /* The escape key stops a running command: SINTRAN's job is let go, the prompt is back. */
    r = say(1, "LIST-FILES D100(SYSTEM)\r", 100);
    CHECK_EQ(g_fj.starts, 6);
    r = say(1, "\x1b", 50);
    CHECK(has(r, "<cancelled>\r\nXMSG> "));
    CHECK_EQ(g_fj.releases, 6);
    e = a_file("LATE", "SYMB", 9);                       /* what arrives after is not shown */
    fw_file_entry(&e);
    r = say(1, "", 50);
    CHECK(!has(r, "LATE"));

    /* With the user left out, the gateway user's stored SINTRAN account is used. */
    CHECK_EQ(sintran_accounts_init(), 0);                /* the sketch's setup() does this on the board */
    CHECK_EQ(sintran_account_set("bob", "RONNY", "pw1"), 0);
    fw_file_reset();
    r = say(1, "LIST-FILES D100 :SYMB\r", 100);
    CHECK_EQ(g_fj.starts, 1);
    CHECK_EQ(strcmp(g_fj.user, "RONNY"), 0);
    CHECK_EQ(strcmp(g_fj.password, "pw1"), 0);
    CHECK_EQ(strcmp(g_fj.spec, ":SYMB"), 0);
    /* The user leaves while it runs: the job is let go. */
    fw_tel_hangup(1);
    run(20);
    CHECK_EQ(g_fj.releases, 1);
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
    the_file_commands_run_from_their_rows();
    two_users_see_each_other_in_who();
    exit_closes_the_connection();
    CHECK(stub_heap_guards_ok());
    CHECK_EQ(stub_sem_held_count(), 0);
    a_restart_says_goodbye_then_restarts();   /* last: it leaves the restart flag set */
    TEST_DONE();
}
