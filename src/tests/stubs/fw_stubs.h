/* Stand-ins for the firmware's other tasks and the board file, shared by the PC tests of the
 * files that call them (commands, gw_console). Each answers from the variables below, which a
 * test sets, and records what it was asked. */
#ifndef FW_STUBS_H
#define FW_STUBS_H
#include <stddef.h>
#include <stdint.h>
#include "console_task.h"
#include "file_job.h"
#include "node_task.h"
#include "telnet_task.h"
#include "../common/board.h"

extern uint32_t g_line_rate;
extern bool g_clock_on;
extern uint32_t g_set_rate_calls;
extern int g_board_rate_rc;
extern int g_cores_rc;
extern bool g_wifi_scan_ok;
extern int g_wifi_ssid_rc;
extern int g_firmware_switch_rc;
extern uint32_t g_board_rate;
extern char g_tz[BOARD_TZ_SIZE];
extern node_status g_node;
extern telnet_task_stats g_tel;
extern int g_wifi_switch_sets;
extern char g_ssid[BOARD_SSID_SIZE];
extern char g_pass[BOARD_PASS_SIZE];
extern int g_restarts, g_restarts_download;
extern int g_start, g_stop, g_reach, g_reconnect;
extern bool g_wifi_trying;                /* wifi_station_network() gives the trial's name */
extern int g_wifi_try_rc, g_wifi_tries;   /* wifi_station_try(): what it answers, how often it was asked */
extern char g_wifi_try_ssid[], g_wifi_try_pass[];
extern int g_node_store_rc;
extern bool g_wifi_setup_ok;
extern uint8_t g_console_out_log_level;
extern console_mode g_console_mode;
extern int g_cores_stored;
extern int g_cores_active;

extern int g_job_runs;   /* commands the console handed to the job runner */

/* A scripted SINTRAN file job (file_job.h): what the file commands asked for, and what
 * "SINTRAN" answers. A test sets g_fj_status and feeds entries or bytes. */
typedef struct
{
    int starts;            /* file_job_start calls */
    int releases;          /* file_job_release calls */
    bool list;             /* the last accepted start: list, or read one file */
    uint16_t system;
    char user[24];
    char password[24];
    char spec[64];
} fw_file_job;
extern fw_file_job g_fj;
extern file_job_status g_fj_status;
void fw_file_reset(void);                                 /* the job free, nothing waiting */
void fw_file_entry(const FaFileEntry *e);                 /* SINTRAN sent one file's entry */
void fw_file_bytes(const char *bytes, size_t n);          /* SINTRAN sent file bytes */

/* Scripted telnet connections (the telnet task's side the console talks to). */
#define FW_TEL_RX 512
#define FW_TEL_TX 8192
void fw_tel_open(int i);                                  /* a client connects: state NEW */
void fw_tel_type(int i, const char *text);                /* the client types */
const char *fw_tel_screen(int i);                         /* everything written to the client */
void fw_tel_clear(int i);
bool fw_tel_closed(int i);                                /* the console asked to close it */
void fw_tel_hangup(int i);                                /* the client leaves: state GONE */
telnet_conn_state fw_tel_state(int i);

#endif
