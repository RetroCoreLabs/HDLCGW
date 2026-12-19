/* PC test of term.cpp, the firmware file, unchanged: the terminal sessions (TAD CONNECT-TO).
 *
 * Node B (102) is the gateway: term_open / term_pass / term_read / term_type run on it exactly
 * as the node task and the console call them. Node A (100) is a simulated SINTRAN host that runs
 * libxmsg's own TAD responder, so the whole connect, banner, typing, echo, hang-up ladder runs
 * over a real LAPB link between two real nodes. Only the chip (clock, mutex, PSRAM, NVS) and the
 * console's "walk busy" flag are stand-ins. */
#include <stdio.h>
#include <string.h>

#include <Arduino.h>
#include <libxmsg.h>
#include <libxmsg/tad/tad_responder.h>

#include "freertos/semphr.h"
#include "names.h"
#include "settings.h"
#include "term.h"
extern "C" {
#include "pair/test_pair.h"
}
#include "test_util.h"

bool gw_console_walk_busy(void) { return false; }

/* ---- two nodes on a wire ---- */
typedef struct { uint16_t node[4]; uint16_t value[4]; bool has[4]; } Store;
static int store_load(void *c, uint16_t n, uint16_t *next)
{
    Store *s = (Store *)c;
    for (int i = 0; i < 4; i++) if (s->has[i] && s->node[i] == n) { *next = s->value[i]; return 0; }
    return -1;
}
static int store_save(void *c, uint16_t n, uint16_t next)
{
    Store *s = (Store *)c;
    for (int i = 0; i < 4; i++)
        if (!s->has[i] || s->node[i] == n) { s->has[i] = true; s->node[i] = n; s->value[i] = next; return 0; }
    return -1;
}

static XmsgNode g_a;   /* 100: the host */
static XmsgNode g_b;   /* 102: the gateway */
static TestPair g_pair;
static TestPairPort g_pa, g_pb;
static Store g_sa, g_sb;
static uint32_t g_now;

/* ---- the host's side of one session ---- */
static TadResponder g_resp;
static struct
{
    uint8_t typed[2048];
    size_t typed_len;
    unsigned calls;
    char target[24];
    int state_log[16];
    int state_n;
    bool regrant;       /* grant the next input as soon as one arrives */
    bool refuse;
} g_host;

static int host_incoming(void *, const TadResponderCaller *who)
{
    g_host.calls++;
    snprintf(g_host.target, sizeof g_host.target, "%s", who->target);
    return g_host.refuse ? 4 : 0;
}
static void host_state(void *, TadResponderState st, int)
{
    if (g_host.state_n < 16) g_host.state_log[g_host.state_n++] = (int)st;
    if (st == TAD_RESP_RUNNING)
    {
        /* what the real host does once the asker is up: echo on, a banner, then input granted */
        (void)tad_responder_echo(&g_resp, 0x01);
        const char *b = "HELLO FROM D100\r\n";
        (void)tad_responder_write(&g_resp, (const uint8_t *)b, strlen(b));
        (void)tad_responder_login_state(&g_resp, TAD_SYCN_LOGGED_IN);
        (void)tad_responder_grant_input(&g_resp);   /* RFI: the user may type */
    }
}
static void host_text_in(void *, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n && g_host.typed_len < sizeof g_host.typed; i++)
        g_host.typed[g_host.typed_len++] = b[i];
    if (g_host.regrant) (void)tad_responder_grant_input(&g_resp);
}

static void host_on_letter(void *, const XmsgDatagram *dg, uint32_t now)
{
    (void)tad_responder_offer(&g_resp, &g_a, dg, now);
}

static void host_reset(void)
{
    memset(&g_host, 0, sizeof g_host);
    TadResponderConfig rc;
    TadResponderCallbacks cb;
    tad_responder_config_default(&rc);
    memset(&cb, 0, sizeof cb);
    cb.incoming = host_incoming;
    cb.state = host_state;
    cb.text_in = host_text_in;
    CHECK_EQ(tad_responder_init(&g_resp, &rc, &cb), XMSG_OK);
}

static void tick(void)
{
    uint8_t chunk[256];
    size_t n;
    g_now++;
    stub_set_millis(g_now);
    term_pass(&g_b, g_now);              /* the firmware's own node-task call */
    xmsg_node_tick(&g_a, g_now);
    xmsg_node_tick(&g_b, g_now);
    while ((n = test_pair_read(&g_pair, 0, chunk, sizeof chunk)) > 0) xmsg_node_feed(&g_a, chunk, n, g_now);
    while ((n = test_pair_read(&g_pair, 1, chunk, sizeof chunk)) > 0) xmsg_node_feed(&g_b, chunk, n, g_now);
}
static void run(uint32_t ms) { for (uint32_t i = 0; i < ms; i++) tick(); }

template <typename F> static bool until(uint32_t max_ms, F f)
{
    for (uint32_t i = 0; i < max_ms; i++) { if (f()) return true; tick(); }
    return f();
}

static void node_init(XmsgNode *n, uint16_t id, Store *st, XmsgTransportPort *tp, bool host)
{
    XmsgNodeConfig cfg;
    XmsgPorts ports;
    XmsgNodeCallbacks cb;
    xmsg_node_config_default(&cfg, id);
    cfg.lapb.t1_ms = 50;
    cfg.settle_ms = 20;
    memset(&ports, 0, sizeof ports);
    ports.transport = *tp;
    ports.flags1.ctx = st;
    ports.flags1.load = store_load;
    ports.flags1.save = store_save;
    memset(&cb, 0, sizeof cb);
    if (host) cb.on_letter = host_on_letter;
    CHECK_EQ(xmsg_node_init(n, &cfg, &ports, &cb), XMSG_OK);
}

static bool link_ready(void) { return xmsg_node_is_ready(&g_a) && xmsg_node_is_ready(&g_b); }

static bool text_is(int slot, const char *want)
{
    uint8_t buf[256];
    int n = term_read(slot, buf, (int)sizeof buf);
    return n == (int)strlen(want) && memcmp(buf, want, (size_t)n) == 0;
}

int main(void)
{
    printf("[term]\n");
    uint8_t buf[600];
    term_status st;

    /* ---- before term_init: nothing works, nothing crashes ---- */
    CHECK_EQ(term_open(0, "100", NULL), -1);
    CHECK_EQ(term_open_to(0, "D100", 100, NULL), -1);
    CHECK_EQ(term_type(0, (const uint8_t *)"a", 1), -1);
    CHECK_EQ(term_type_one(0, (const uint8_t *)"a", 1), 0);
    CHECK_EQ(term_read(0, buf, 10), 0);
    term_get_status(0, &st);
    CHECK_EQ(strcmp(st.state, "none"), 0);
    CHECK(!st.open);
    term_hangup(0);
    term_escape(0);
    term_pass(&g_b, 0);

    CHECK_EQ(term_init(), 0);
    CHECK_EQ(term_init(), 0);          /* a second call keeps the slots */

    /* ---- argument checks ---- */
    CHECK_EQ(term_open(-1, "100", NULL), -1);
    CHECK_EQ(term_open(TERM_SLOTS, "100", NULL), -1);
    CHECK_EQ(term_open(0, "", NULL), -1);
    CHECK_EQ(term_open(0, "1234567890123456", NULL), -1);   /* 16 chars: no room for the NUL */
    CHECK_EQ(term_open(0, "0", NULL), -2);                  /* system 0 is not a system */
    CHECK_EQ(term_open(0, "65536", NULL), -2);              /* above 16 bits */
    CHECK_EQ(term_open(0, "99999999999999999999", NULL), -1);
    CHECK_EQ(term_open(0, "NOSUCH", NULL), -2);             /* no number, no alias, no host name */
    CHECK_EQ(term_open_to(0, "D100", 0, NULL), -1);         /* number 0 */
    CHECK_EQ(term_open_to(0, NULL, 100, NULL), -1);
    CHECK_EQ(term_open_to(0, "", 100, NULL), -1);
    CHECK_EQ(term_open_to(TERM_SLOTS, "D100", 100, NULL), -1);
    term_get_status(0, &st);
    CHECK(!st.open);                                        /* none of those queued anything */

    /* ---- not connected: typing and reading ---- */
    CHECK_EQ(term_type(0, (const uint8_t *)"a", 1), -1);
    CHECK_EQ(term_read(0, buf, 10), 0);

    /* ---- the link and a host ---- */
    XmsgTransportPort ta, tb;
    host_reset();
    test_pair_init(&g_pair);
    test_pair_transport(&g_pair, 0, &g_pa, &ta);
    test_pair_transport(&g_pair, 1, &g_pb, &tb);
    node_init(&g_a, 100, &g_sa, &ta, true);
    node_init(&g_b, 102, &g_sb, &tb, false);

    /* Asked for before the link is up: it waits (open, state not started), no crash. */
    CHECK_EQ(settings_alias_set("HOSTA", 100), 0);
    CHECK_EQ(term_open(0, "HOSTA", "ronny"), 0);
    CHECK_EQ(term_open(0, "100", NULL), -1);                /* the slot is taken already */
    term_get_status(0, &st);
    CHECK(st.open);
    run(100);
    term_get_status(0, &st);
    CHECK(st.open);                                         /* still waiting for the link */
    CHECK_EQ(g_host.calls, 0u);

    xmsg_node_link_start(&g_a, g_now);
    xmsg_node_link_start(&g_b, g_now);
    CHECK(until(5000, link_ready));

    /* The session comes up; the host sees what the user typed as the system name. */
    CHECK(until(20000, [] { return g_host.calls > 0; }));
    CHECK_EQ(strcmp(g_host.target, "HOSTA"), 0);
    CHECK(until(20000, [] { return tad_responder_state(&g_resp) == TAD_RESP_RUNNING; }));
    CHECK(until(5000, [] { term_status s; term_get_status(0, &s); return s.bytes_in > 0; }));
    run(300);
    CHECK(text_is(0, "HELLO FROM D100\r\n"));
    CHECK_EQ(term_read(0, buf, sizeof buf), 0);             /* read once: gone */
    term_get_status(0, &st);
    CHECK(st.open);
    CHECK(st.echo);
    CHECK_EQ(st.lost_in, 0u);

    /* Typed text reaches the host once it has granted input. */
    CHECK(until(5000, [] { return tad_responder_input_granted(&g_resp); }));
    CHECK_EQ(term_type(0, (const uint8_t *)"abc\r", 4), 4);
    CHECK(until(5000, [] { return g_host.typed_len >= 4; }));
    CHECK_EQ(g_host.typed_len, 4u);
    CHECK_EQ(memcmp(g_host.typed, "abc\x0D", 4), 0);
    term_get_status(0, &st);
    CHECK_EQ(st.queued_out, 0);
    CHECK(st.bytes_out >= 4u);

    /* term_type_one takes text only when nothing earlier waits. */
    g_host.regrant = false;
    run(200);                                               /* the grant was used; none given now */
    CHECK(!tad_responder_input_granted(&g_resp));
    CHECK_EQ(term_type_one(0, (const uint8_t *)"xy", 2), 2);
    CHECK_EQ(term_type_one(0, (const uint8_t *)"zz", 2), 0);   /* "xy" still waits */
    term_get_status(0, &st);
    CHECK_EQ(st.queued_out, 2);
    CHECK_EQ(term_type_one(0, (const uint8_t *)"q", 0), 0);
    CHECK_EQ(term_type_one(0, (const uint8_t *)"q", -3), 0);

    /* term_type fills the 256-byte buffer and says how much it took. */
    {
        static uint8_t big[400];
        memset(big, 'k', sizeof big);
        CHECK_EQ(term_type(0, big, 400), 254);              /* 2 bytes were already waiting */
        term_get_status(0, &st);
        CHECK_EQ(st.queued_out, 256);
        CHECK_EQ(term_type(0, big, 10), 0);                 /* full */
    }

    /* Grant input: the waiting 256 bytes go out in order and arrive whole. */
    g_host.typed_len = 0;
    g_host.regrant = true;
    (void)tad_responder_grant_input(&g_resp);
    CHECK(until(20000, [] { return g_host.typed_len >= 256; }));
    CHECK_EQ(g_host.typed_len, 256u);
    CHECK_EQ(memcmp(g_host.typed, "xy", 2), 0);
    for (size_t i = 2; i < 256; i++) CHECK_EQ(g_host.typed[i], 'k');
    term_get_status(0, &st);
    CHECK_EQ(st.queued_out, 0);

    /* The host's echo switch (a password prompt turns echo off). */
    CHECK_EQ(tad_responder_echo(&g_resp, 0xFF), XMSG_OK);
    CHECK(until(5000, [] { term_status s; term_get_status(0, &s); return !s.echo; }));
    CHECK_EQ(tad_responder_echo(&g_resp, 0x01), XMSG_OK);
    CHECK(until(5000, [] { term_status s; term_get_status(0, &s); return s.echo; }));

    /* Host text that nobody reads: the 2048-byte buffer fills, the rest is counted, not lost
     * silently, and what is kept is the FIRST 2048 bytes in order. */
    {
        static uint8_t chunk[200];
        for (int i = 0; i < 200; i++) chunk[i] = (uint8_t)('A' + (i % 26));
        for (int round = 0; round < 14; round++)           /* 2800 bytes */
        {
            CHECK(tad_responder_write(&g_resp, chunk, sizeof chunk) > 0);
            run(120);
        }
        run(500);
        term_get_status(0, &st);
        CHECK(st.lost_in > 0u);
        static uint8_t back[3000];
        int total = 0, n;
        while ((n = term_read(0, back + total, 100)) > 0) total += n;   /* small reads */
        CHECK_EQ(total, 2048);
        for (int i = 0; i < 2048; i++) CHECK_EQ(back[i], (uint8_t)('A' + ((i % 200) % 26)));
    }

    /* ---- hang up ---- */
    term_hangup(0);
    CHECK(until(20000, [] { term_status s; term_get_status(0, &s); return !s.open; }));
    CHECK(until(5000, [] { return tad_responder_state(&g_resp) == TAD_RESP_CLOSED; }));
    CHECK_EQ(term_type(0, (const uint8_t *)"a", 1), -1);

    /* The slot can be used again, and a host refusal ends it as failed. */
    host_reset();
    g_host.refuse = true;
    CHECK_EQ(term_open_to(0, "D100", 100, "TADUSER"), 0);
    CHECK(until(20000, [] { return g_host.calls > 0; }));
    CHECK(until(20000, [] { term_status s; term_get_status(0, &s); return !s.open; }));
    term_get_status(0, &st);
    CHECK_EQ(strcmp(st.state, "failed"), 0);
    CHECK_EQ(st.error, 4);                                  /* the host's refusal code */

    /* term_hangup cancels a connect that has not started. */
    CHECK_EQ(term_open_to(1, "D100", 100, NULL), 0);
    term_hangup(1);
    term_get_status(1, &st);
    CHECK(!st.open);

    /* The mutex is never left held. */
    CHECK_EQ(stub_sem_held_count(), 0);

    TEST_DONE();
}
