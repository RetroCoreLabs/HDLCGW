/* See fw_stubs.h. */
#include "fw_stubs.h"

#include <stdio.h>
#include <string.h>

#include <Arduino.h>

#include "console_out.h"
#include "file_job.h"
#include "ftp_server.h"
#include "libhdlc/esp32s2/spi_rx_task.h"
#include "libhdlc/esp32s2/spi_tx_task.h"



uint32_t g_line_rate = 38400;
bool g_clock_on = true;
uint32_t g_set_rate_calls = 0;
int g_board_rate_rc = 0;       /* what board_set_rate answers */
bool g_wifi_scan_ok = true;    /* false: board_wifi_scan says the scan could not be done */
int g_cores_rc = 0;            /* not 0: board_set_cores answers it (the store failed) */
int g_wifi_ssid_rc = 0;        /* not 0: board_set_wifi_ssid answers it (the store failed) */
int g_firmware_switch_rc = 0;  /* not 0: board_firmware_switch refuses and answers it */
uint32_t g_board_rate = 0;
char g_tz[BOARD_TZ_SIZE] = "";
node_status g_node;
telnet_task_stats g_tel;
char g_ssid[BOARD_SSID_SIZE] = "";
char g_pass[BOARD_PASS_SIZE] = "";
int g_restarts = 0, g_restarts_download = 0;
int g_start = 0, g_stop = 0, g_reach = 0, g_reconnect = 0;
int g_node_store_rc = 0;
int g_wifi_switch_sets = 0;   /* wifi_station_set_enabled() calls */
bool g_wifi_setup_ok = true;

uint8_t g_console_out_log_level = 3;
console_mode g_console_mode = CONSOLE_DEBUG;

void console_out_flush(void) {}

void spi_tx_task_set_bit_rate(uint32_t r) { g_line_rate = r; g_set_rate_calls++; }
uint32_t spi_tx_task_bit_rate(void) { return g_line_rate; }
void spi_tx_task_set_clock_enabled(bool e) { g_clock_on = e; }
bool spi_tx_task_clock_enabled(void) { return g_clock_on; }
void spi_rx_task_get_stats(spi_rx_task_stats *o) { memset(o, 0, sizeof *o); o->bytes = 77; }

void node_task_get_status(node_status *o) { *o = g_node; }
void node_task_request_start(void) { g_start++; }
void node_task_request_stop(void) { g_stop++; }
void node_task_request_reach(void) { g_reach++; }
const uint8_t *node_task_last_frame(int *len, bool *ok) { *len = 0; *ok = false; return NULL; }
const uint8_t *node_task_last_bad_frame(int, int *len) { *len = 0; return NULL; }

void telnet_task_get_stats(telnet_task_stats *o) { *o = g_tel; }
void telnet_task_reconnect(void) { g_reconnect++; }
/* The WiFi switch of the shared station (common/wifi_station.h): the telnet stats carry it. */
void wifi_station_set_enabled(bool on) { g_tel.wifi_on = on; g_wifi_switch_sets++; }
void wifi_station_reconnect(void) { g_reconnect++; }
/* WIFI JOIN's trial (wifi_station_try): the test reads what was asked for, and may make the
 * station answer "one is already running" (g_wifi_try_rc = -2). */
int g_wifi_try_rc = 0, g_wifi_tries = 0;
char g_wifi_try_ssid[BOARD_SSID_SIZE] = "", g_wifi_try_pass[BOARD_PASS_SIZE + 8] = "";
int wifi_station_try(const char *ssid, const char *pass)
{
    if (strlen(pass) >= BOARD_PASS_SIZE)
    {
        return -1;   /* as the real one */
    }
    if (g_wifi_try_rc != 0)
    {
        return g_wifi_try_rc;
    }
    g_wifi_tries++;
    snprintf(g_wifi_try_ssid, sizeof g_wifi_try_ssid, "%s", ssid);
    snprintf(g_wifi_try_pass, sizeof g_wifi_try_pass, "%s", pass);
    return 0;
}
/* The network shown next to a state: the trial's while g_wifi_trying, else the stored one. */
bool g_wifi_trying = false;
bool wifi_station_trying(void) { return g_wifi_trying; }
int board_wifi(char *ssid, char *pass);
int wifi_station_network(char *ssid, size_t cap)
{
    char stored[BOARD_SSID_SIZE], pass[BOARD_PASS_SIZE];
    int rc = board_wifi(stored, pass);
    if (g_wifi_trying)
    {
        snprintf(ssid, cap, "%s", g_wifi_try_ssid);
        return 0;
    }
    snprintf(ssid, cap, "%s", (rc == 0) ? stored : "");
    return rc;
}
/* As the real one (common/board.cpp, tested in test_board): spaces at the ends dropped. */
int board_trim_ssid(const char *in, char *out, size_t cap)
{
    size_t n;
    while (*in == ' ') in++;
    n = strlen(in);
    while (n > 0 && in[n - 1] == ' ') n--;
    if (n == 0 || n >= cap) return -1;
    memcpy(out, in, n);
    out[n] = '\0';
    return (int)n;
}
uint32_t usb_tx_task_dropped(void) { return 5; }
uint32_t host_input_usb_rx_bytes(void) { return 11; }
uint32_t host_input_usb_rx_dropped(void) { return 22; }
uint32_t host_input_dropped(void) { return 33; }
uint32_t host_input_overlong(void) { return 44; }
bool host_input_wifi_setup(void) { return g_wifi_setup_ok; }

int g_cores_stored = CORES_FLOAT;      /* what is stored */
int g_cores_active = CORES_FLOAT;      /* what this run's tasks were made with */
int board_cores(void) { return g_cores_stored; }
int board_cores_active(void) { return g_cores_active; }
int board_set_cores(int m)
{
    if (m != -1 && (m < 0 || m >= CORES_MODES)) return -1;
    if (g_cores_rc != 0) return g_cores_rc;
    g_cores_stored = (m == -1) ? BOARD_CORES_DEFAULT : m;
    return 0;
}

int board_set_rate(uint32_t r) { g_board_rate = r; return g_board_rate_rc; }
void board_timezone(char *out, size_t cap)
{
    snprintf(out, cap, "%s", g_tz[0] ? g_tz : "CET-1CEST,M3.5.0,M10.5.0/3");
}
int board_set_timezone(const char *tz)
{
    if (strlen(tz) >= BOARD_TZ_SIZE) return -1;   /* board.h: shorter than BOARD_TZ_SIZE */
    snprintf(g_tz, sizeof g_tz, "%s", tz);
    return 0;
}
int board_wifi(char *ssid, char *pass)
{
    snprintf(ssid, BOARD_SSID_SIZE, "%s", g_ssid);
    snprintf(pass, BOARD_PASS_SIZE, "%s", g_pass);
    return g_ssid[0] ? 0 : -1;
}
int board_set_wifi_ssid(const char *s)
{
    if (strlen(s) < 1 || strlen(s) > 32) return -1;
    if (g_wifi_ssid_rc != 0) return g_wifi_ssid_rc;
    snprintf(g_ssid, sizeof g_ssid, "%s", s);
    return 0;
}
int board_set_wifi_pass(const char *p)
{
    if (strlen(p) > 64) return -1;
    snprintf(g_pass, sizeof g_pass, "%s", p);
    return 0;
}
bool board_wifi_scan(void (*print)(const char *), void (*waiting)(void))
{
    print("SCAN-BEGINS\r\n");
    waiting();
    print("SCAN-LIST\r\n");
    return g_wifi_scan_ok;
}
void board_wifi_show(void (*print)(const char *)) { print("SHOW-WIFI\r\n"); }
void board_print_restart(void (*print)(const char *)) { print("restart-info\r\n"); }
void board_print_hardware(void (*print)(const char *)) { print("hardware-info\r\n"); }
void board_print_time(void (*print)(const char *)) { print("time-info\r\n"); }
void board_firmware_report(char *out, size_t cap) { snprintf(out, cap, "slots-report\r\n"); }
int board_firmware_switch(char *out, size_t cap)
{
    if (g_firmware_switch_rc != 0) { snprintf(out, cap, "not switching\r\n"); return g_firmware_switch_rc; }
    snprintf(out, cap, "switching\r\n");
    return 0;
}
/* UPDATE (common/update.h; the real file is tested in test_update.cpp): the rows are found
 * and say that they ran. */
#include "update.h"
void update_show(const CliCall *call, const char *) { cli_printf(call, "update-shown\r\n"); }
static void stub_update_check(const CliCall *call, const char *) { cli_printf(call, "update-check\r\n"); }
static void stub_update_get(const CliCall *call, const char *) { cli_printf(call, "update-get\r\n"); }
const CliCommand UPDATE_SUBS[] = {
    { "CHECK", 0, 0, "", "Ask GitHub what the newest release is", NULL, stub_update_check, NULL, NULL },
    { "GET", 0, CLI_ADMIN, "", "Fetch the other firmware from GitHub into its slot", NULL, stub_update_get, NULL, NULL },
    CLI_END
};


/* ---- the USB text console and its job runner (console_task.h) ---- */
bool console_task_usb_take_open(void) { return false; }
int console_task_usb_read(uint8_t *, int) { return 0; }
void console_task_usb_closed(void) {}
bool console_task_usb_take_lost(void) { return false; }

/* The job runner: the real one runs the line in the console task and hands the text back to the
 * node task. Here the line runs (the REAL commands_process) when the node task first asks for
 * the result, which is "a little later" as on the board. */
extern const char *stub_console_text(void);
extern void stub_console_clear(void);
void commands_run(const char *line, uint8_t rights);
static enum { JB_IDLE, JB_POSTED, JB_DONE } s_job = JB_IDLE;
static char s_job_line[160];
static char s_job_out[4096];
static int s_job_place = -1;
static uint8_t s_job_rights = 0;
static bool s_job_cancelled = false;
int g_job_runs = 0;

bool console_task_job_post(int place, const char *line, uint8_t rights)
{
    if (s_job != JB_IDLE || line == NULL) return false;
    snprintf(s_job_line, sizeof s_job_line, "%s", line);
    s_job_place = place;
    s_job_rights = rights;
    s_job_cancelled = false;
    s_job = JB_POSTED;
    return true;
}
const char *console_task_job_result(int *place)
{
    if (s_job == JB_POSTED)
    {
        stub_console_clear();
        commands_run(s_job_line, s_job_rights);   /* with the rights of the user who typed it */
        snprintf(s_job_out, sizeof s_job_out, "%s", stub_console_text());
        g_job_runs++;
        s_job = JB_DONE;
    }
    if (s_job != JB_DONE) return NULL;
    if (s_job_cancelled) { s_job = JB_IDLE; return NULL; }
    *place = s_job_place;
    return s_job_out;
}
void console_task_job_release(void) { s_job = JB_IDLE; }
void console_task_job_cancel(int place)
{
    if (s_job != JB_IDLE && s_job_place == place) s_job_cancelled = true;
}
bool board_ask_active(void) { return false; }
void board_print_memory(void (*print)(const char *)) { print("memory-info\r\n"); }
void board_restart_into_download(void) {}
int board_parse_node(const char *text, uint16_t *node)
{
    /* NOT the board's parser (common/board.cpp is not built here): enough for the commands that
     * call it to run. Numbers 1..65535 only. */
    unsigned long v = 0;
    if (text[0] == '\0') return -2;
    for (size_t i = 0; text[i]; i++)
    {
        if (text[i] < '0' || text[i] > '9') return -2;
        v = v * 10 + (unsigned long)(text[i] - '0');
        if (v > 99999) v = 99999;
    }
    if (v < 1 || v > 65535) return -1;
    *node = (uint16_t)v;
    return 0;
}
void ftp_server_get_stats(ftp_server_stats *o) { memset(o, 0, sizeof *o); }

/* ---- a scripted SINTRAN file job (file_job.h) ----
 * The real file_console.cpp runs in the tests; this stands in for the job that carries its
 * request to SINTRAN and the answer back. Same rules as the real one: start is refused while
 * the job is not IDLE; what "SINTRAN" sent is taken in order; release frees the job. */
fw_file_job g_fj;
file_job_status g_fj_status;
struct FileJob { int unused; };
static FileJob s_fj_job;
#define FW_FJ_ENTRIES 16
static FaFileEntry s_fj_entries[FW_FJ_ENTRIES];
static int s_fj_entry_n = 0, s_fj_entry_at = 0;
static char s_fj_bytes[2048];
static size_t s_fj_bytes_n = 0, s_fj_bytes_at = 0;

void fw_file_reset(void)
{
    memset(&g_fj, 0, sizeof g_fj);
    memset(&g_fj_status, 0, sizeof g_fj_status);
    s_fj_entry_n = s_fj_entry_at = 0;
    s_fj_bytes_n = s_fj_bytes_at = 0;
}
void fw_file_entry(const FaFileEntry *e)
{
    if (s_fj_entry_n < FW_FJ_ENTRIES)
    {
        s_fj_entries[s_fj_entry_n++] = *e;
        g_fj_status.entries++;
    }
}
void fw_file_bytes(const char *bytes, size_t n)
{
    if (s_fj_bytes_n + n <= sizeof s_fj_bytes)
    {
        memcpy(&s_fj_bytes[s_fj_bytes_n], bytes, n);
        s_fj_bytes_n += n;
        g_fj_status.bytes += (uint32_t)n;
    }
}
FileJob *file_job_create(const char *, size_t, size_t) { return &s_fj_job; }
int file_job_start(FileJob *, bool list, uint16_t system, const char *user, const char *password,
                   const char *spec)
{
    g_fj.starts++;
    if (g_fj_status.state != FILE_JOB_IDLE)
    {
        return -1;
    }
    g_fj.list = list;
    g_fj.system = system;
    snprintf(g_fj.user, sizeof g_fj.user, "%s", user);
    snprintf(g_fj.password, sizeof g_fj.password, "%s", password);
    snprintf(g_fj.spec, sizeof g_fj.spec, "%s", spec);
    g_fj_status.state = FILE_JOB_RUNNING;
    return 0;
}
void file_job_get(FileJob *, file_job_status *out) { *out = g_fj_status; }
size_t file_job_take_bytes(FileJob *, uint8_t *out, size_t max)
{
    size_t n = s_fj_bytes_n - s_fj_bytes_at;
    if (n > max) n = max;
    memcpy(out, &s_fj_bytes[s_fj_bytes_at], n);
    s_fj_bytes_at += n;
    return n;
}
bool file_job_take_entry(FileJob *, FaFileEntry *out)
{
    if (s_fj_entry_at >= s_fj_entry_n) return false;
    *out = s_fj_entries[s_fj_entry_at++];
    return true;
}
void file_job_release(FileJob *)
{
    /* The real job is IDLE once SINTRAN's client is over; here that is at once. */
    g_fj.releases++;
    memset(&g_fj_status, 0, sizeof g_fj_status);
    s_fj_entry_n = s_fj_entry_at = 0;
    s_fj_bytes_n = s_fj_bytes_at = 0;
}
void file_job_reason(const file_job_status *st, char *out, size_t cap)
{
    /* NOT the real wording (file_job.cpp is not built here): enough to see the reason shown. */
    snprintf(out, cap, "scripted reason %d", st->result);
}

/* ---- scripted telnet connections ---- */
static struct
{
    telnet_conn_state state;
    uint8_t rx[FW_TEL_RX];
    int rx_len;
    char tx[FW_TEL_TX];
    int tx_len;
    bool closed;
} s_tc[TELNET_TASK_USERS];

void fw_tel_open(int i) { memset(&s_tc[i], 0, sizeof s_tc[i]); s_tc[i].state = TELNET_CONN_NEW; }
void fw_tel_type(int i, const char *t)
{
    size_t n = strlen(t);
    if (s_tc[i].rx_len + (int)n <= FW_TEL_RX) { memcpy(&s_tc[i].rx[s_tc[i].rx_len], t, n); s_tc[i].rx_len += (int)n; }
}
const char *fw_tel_screen(int i) { s_tc[i].tx[s_tc[i].tx_len] = '\0'; return s_tc[i].tx; }
void fw_tel_clear(int i) { s_tc[i].tx_len = 0; s_tc[i].tx[0] = '\0'; }
bool fw_tel_closed(int i) { return s_tc[i].closed; }
void fw_tel_hangup(int i) { s_tc[i].state = TELNET_CONN_GONE; }
telnet_conn_state fw_tel_state(int i) { return s_tc[i].state; }

telnet_conn_state telnet_conn_get_state(int i) { return s_tc[i].state; }
void telnet_conn_opened(int i, char *peer, size_t cap)
{
    s_tc[i].state = TELNET_CONN_OPEN;
    if (peer != NULL && cap > 0) snprintf(peer, cap, "192.168.1.%d:5000%d", 20 + i, i);
}
int telnet_conn_read(int i, uint8_t *out, int max)
{
    int n = (s_tc[i].rx_len < max) ? s_tc[i].rx_len : max;
    memcpy(out, s_tc[i].rx, (size_t)n);
    memmove(s_tc[i].rx, &s_tc[i].rx[n], (size_t)(s_tc[i].rx_len - n));
    s_tc[i].rx_len -= n;
    return n;
}
int telnet_conn_write(int i, const uint8_t *b, int len)
{
    int room = FW_TEL_TX - 1 - s_tc[i].tx_len;
    int n = (len < room) ? len : room;
    memcpy(&s_tc[i].tx[s_tc[i].tx_len], b, (size_t)n);
    s_tc[i].tx_len += n;
    return n;
}
void telnet_conn_close(int i) { s_tc[i].closed = true; s_tc[i].state = TELNET_CONN_GONE; }
void telnet_conn_release(int i) { s_tc[i].state = TELNET_CONN_FREE; }
