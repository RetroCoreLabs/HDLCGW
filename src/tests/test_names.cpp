/* PC test of names.cpp, the firmware file, unchanged.
 *
 * Two REAL libxmsg nodes sit on libxmsg's in-memory wire: node A (system 100) plays the host and
 * answers XROUT name questions from a table; node B (system 102) is the gateway, and the code
 * under test (names_init, names_pass, names_lookup, names_list, names_copy) runs on it exactly as
 * the node task runs it. Nothing of names.cpp is replaced; only the chip (PSRAM allocation,
 * spinlock, clock) and the console's "a walk of a user is running" flag are stand-ins.
 *
 * The 64-name limit (NAMES_MAX) is NOT tested here: libxmsg's own XROUT answers at most
 * XROUT_NAME_ROWS_MAX (24) rows, so this host cannot send 65 system names. Listed as untested,
 * not as passed. */
#include <stdio.h>
#include <string.h>

#include <Arduino.h>
#include <libxmsg.h>
#include <libxmsg/xmsg/xmsg_node.h>
#include <libxmsg/xrout/xrout_name.h>

#include "console_out.h"
#include "names.h"
extern "C" {
#include "pair/test_pair.h"
}
#include "test_util.h"

extern "C" const char *stub_console_text(void);

/* ---- the one thing names.cpp asks of gw_console.cpp ---- */
static bool g_console_walk = false;
bool gw_console_walk_busy(void) { return g_console_walk; }

/* ---- two nodes on a wire ---- */
typedef struct
{
    uint16_t node[4];
    uint16_t value[4];
    bool has[4];
} Store;

static int store_load(void *ctx, uint16_t node, uint16_t *next)
{
    Store *s = (Store *)ctx;
    for (int i = 0; i < 4; i++)
        if (s->has[i] && s->node[i] == node) { *next = s->value[i]; return 0; }
    return -1;
}
static int store_save(void *ctx, uint16_t node, uint16_t next)
{
    Store *s = (Store *)ctx;
    for (int i = 0; i < 4; i++)
        if (!s->has[i] || s->node[i] == node)
        { s->has[i] = true; s->node[i] = node; s->value[i] = next; return 0; }
    return -1;
}

static XmsgNode g_a; /* 100, the host */
static XmsgNode g_b; /* 102, the gateway */
static TestPair g_pair;
static TestPairPort g_pa, g_pb;
static Store g_sa, g_sb;

static void node_init(XmsgNode *n, uint16_t id, Store *st, XmsgTransportPort *tp, bool answer)
{
    XmsgNodeConfig cfg;
    XmsgPorts ports;
    xmsg_node_config_default(&cfg, id);
    cfg.lapb.t1_ms = 50;
    cfg.lapb.t3_ms = 2000;
    cfg.settle_ms = 20;
    cfg.answer_names = answer;
    if (id == 100) snprintf(cfg.system_name, sizeof cfg.system_name, "D100");
    memset(&ports, 0, sizeof ports);
    ports.transport = *tp;
    ports.flags1.ctx = st;
    ports.flags1.load = store_load;
    ports.flags1.save = store_save;
    CHECK_EQ(xmsg_node_init(n, &cfg, &ports, NULL), XMSG_OK);
}

static uint32_t g_now;

/* One millisecond: the clock, both nodes, the wire, and the firmware's own node-task call. */
static void tick(void)
{
    uint8_t chunk[256];
    size_t n;
    g_now++;
    stub_set_millis(g_now);
    xmsg_node_tick(&g_a, g_now);
    xmsg_node_tick(&g_b, g_now);
    while ((n = test_pair_read(&g_pair, 0, chunk, sizeof chunk)) > 0) xmsg_node_feed(&g_a, chunk, n, g_now);
    while ((n = test_pair_read(&g_pair, 1, chunk, sizeof chunk)) > 0) xmsg_node_feed(&g_b, chunk, n, g_now);
    names_pass(&g_b, g_now);
}

static void run(uint32_t ms) { for (uint32_t i = 0; i < ms; i++) tick(); }

static void put_row(uint16_t sys, uint16_t port, const char *name)
{
    XroutNameRow r;
    CHECK_EQ(xrout_name_row_set(&r, sys, port, name, XROUT_NAME_NO_FREE), XMSG_OK);
    CHECK_EQ(xmsg_node_name_put(&g_a, &r), XMSG_OK);
}

/* Wait until the firmware's walk has ended (or give up after max_ms). */
static bool wait_walk_end(uint32_t max_ms)
{
    for (uint32_t i = 0; i < max_ms; i++)
    {
        tick();
        if (!names_busy()) return true;
    }
    return false;
}

static bool contains(const char *hay, const char *needle) { return strstr(hay, needle) != NULL; }

int main(void)
{
    printf("[names]\n");
    XmsgTransportPort ta, tb;
    char out[2048];

    /* names_pass / lookup before names_init: must do nothing and not crash. */
    names_pass(&g_b, 0);
    uint16_t sys = 0;
    CHECK_EQ(names_lookup("D101", &sys), -1);
    CHECK_EQ(names_list(out, sizeof out), 0);
    CHECK_EQ(names_copy(NULL, 4), 0);

    CHECK_EQ(names_init(), 0);
    CHECK_EQ(names_init(), 0);   /* a second call must keep the tables, not leak */

    test_pair_init(&g_pair);
    test_pair_transport(&g_pair, 0, &g_pa, &ta);
    test_pair_transport(&g_pair, 1, &g_pb, &tb);
    node_init(&g_a, 100, &g_sa, &ta, true);
    node_init(&g_b, 102, &g_sb, &tb, true);
    put_row(100, 0x0401, "*TADADM");    /* a named port: must NOT become a system name */
    put_row(101, 0x0001, "D101");
    put_row(103, 0x0001, "D103");
    put_row(200, 0x0001, "D200.");      /* trailing dot: names.cpp must drop it */

    /* Link not up yet: no walk may start. */
    run(200);
    CHECK(!names_busy());
    CHECK_EQ(names_list(out, sizeof out), 0);
    CHECK(contains(out, "never read from the host"));
    CHECK(contains(out, "no walk yet"));

    /* Bring the link up; names_pass must start the walk on its own. */
    xmsg_node_link_start(&g_a, g_now);
    xmsg_node_link_start(&g_b, g_now);
    bool started = false;
    for (int i = 0; i < 5000 && !started; i++) { tick(); started = names_busy(); }
    CHECK(started);
    CHECK(wait_walk_end(10000));

    /* The table: system names only, dot dropped, case ignored on lookup. */
    CHECK_EQ(names_lookup("D101", &sys), 0);  CHECK_EQ(sys, 101);
    CHECK_EQ(names_lookup("d103", &sys), 0);  CHECK_EQ(sys, 103);
    CHECK_EQ(names_lookup("D200", &sys), 0);  CHECK_EQ(sys, 200);
    CHECK_EQ(names_lookup("D100", &sys), 0);  CHECK_EQ(sys, 100);   /* the host's own-name row */
    CHECK_EQ(names_lookup("D200.", &sys), -1);
    CHECK_EQ(names_lookup("*TADADM", &sys), -1);
    CHECK_EQ(names_lookup("NOSUCH", &sys), -1);
    CHECK_EQ(names_lookup(NULL, &sys), -1);
    CHECK_EQ(names_lookup("D101", NULL), -1);

    int n = names_list(out, sizeof out);
    CHECK_EQ(n, 4);
    CHECK(contains(out, "D101"));
    CHECK(contains(out, "D200"));
    CHECK(!contains(out, "*TADADM"));
    CHECK(contains(out, "(read "));
    CHECK(contains(out, "s ago)"));

    NamesEntry ent[8];
    CHECK_EQ(names_copy(ent, 8), 4);
    CHECK_EQ(names_copy(ent, 2), 2);
    CHECK_EQ(names_copy(ent, 0), 0);
    CHECK_EQ(names_copy(NULL, 8), 0);

    /* names_list into a small buffer: no overrun, the count is still right-ish, text ends. */
    {
        char guard[40];
        memset(guard, 0xA5, sizeof guard);
        char *small = guard;               /* first 24 bytes are the buffer, the rest is guard */
        int m = names_list(small, 24);
        CHECK(m > 0);
        CHECK(strlen(small) < 24);
        for (int i = 24; i < 40; i++) CHECK_EQ((unsigned char)guard[i], 0xA5);
    }

    /* A console walk (LIST / NAMES of a user) running blocks a new walk. */
    put_row(104, 0x0001, "D104");
    g_console_walk = true;
    names_refresh();
    run(500);
    CHECK(!names_busy());
    CHECK_EQ(names_lookup("D104", &sys), -1);
    g_console_walk = false;
    bool again = false;
    for (int i = 0; i < 2000 && !again; i++) { tick(); again = names_busy(); }
    CHECK(again);
    CHECK(wait_walk_end(10000));
    CHECK_EQ(names_lookup("D104", &sys), 0);  CHECK_EQ(sys, 104);

    /* A name removed on the host disappears after the next complete walk. */
    CHECK_EQ(xmsg_node_name_remove(&g_a, 103, 0x0001), XMSG_OK);
    names_refresh();
    bool st2 = false;
    for (int i = 0; i < 2000 && !st2; i++) { tick(); st2 = names_busy(); }
    CHECK(st2);
    CHECK(wait_walk_end(10000));
    CHECK_EQ(names_lookup("D103", &sys), -1);

    /* A walk that FAILS must keep the old table (a part of a table would hide names). */
    TestFaults drop;
    memset(&drop, 0, sizeof drop);
    drop.drop_every = 1;
    test_pair_set_faults(&g_pair, 0, &drop);
    test_pair_set_faults(&g_pair, 1, &drop);
    names_refresh();
    bool st3 = false;
    for (int i = 0; i < 2000 && !st3; i++) { tick(); st3 = names_busy(); }
    CHECK(st3);
    CHECK(wait_walk_end(30000));
    CHECK_EQ(names_lookup("D101", &sys), 0);   /* still there */
    names_list(out, sizeof out);
    CHECK(contains(out, "last walk failed"));
    test_pair_set_faults(&g_pair, 0, NULL);
    test_pair_set_faults(&g_pair, 1, NULL);

    TEST_DONE();
}
