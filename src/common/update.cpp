/**************************************************************************
** UPDATE - the other firmware, fetched from GitHub over WiFi            **
**                                                                       **
** See update.h. This file is the logic and the commands: read the list, **
** pick the file for the other firmware on this chip, fetch it in        **
** pieces, check length and SHA-256, and let board.cpp write and check   **
** the slot. It runs in a task of its own (a secure connection needs     **
** more stack than a console task has, and a fetch takes most of a       **
** minute); the commands only start it and show how far it is.           **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#include "update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "board.h"
#include "cores.h"
#include "libxmsg/auth/auth_hash.h"

/** What the task was asked to do. */
typedef enum
{
    JOB_NONE,
    JOB_CHECK,   /* read the list and say what is there */
    JOB_GET      /* that, then fetch the file into the other slot */
} job_kind;

/* One job: what was asked, how far it is and how it went. The task writes it while `running`
 * is true; the console reads the result fields only once it is false, and `got` (one word,
 * written by the task alone) at any time, for the progress line. */
typedef struct
{
    volatile bool running;
    job_kind kind;
    bool ok;                /* it did what was asked */
    bool slot_emptied;      /* the other slot was opened for writing, so its old firmware is gone */
    char why[160];          /* when not ok: why, a part of a sentence */
    char version[24];       /* the release on GitHub */
    update_file file;       /* the file for the other firmware on this chip */
    volatile uint32_t got;  /* bytes fetched so far */
    uint32_t ms;            /* how long it took */
    uint32_t low_mark;      /* least internal RAM free while it ran */
    uint32_t stack_used;    /* most stack the task used */
} update_job;

static update_job g_job;

/** @brief The firmware this one fetches: the other one. */
static board_firmware other_firmware(void)
{
    return (board_me() == BOARD_FW_HDLCGW) ? BOARD_FW_XMSGGW : BOARD_FW_HDLCGW;
}

/** @brief The other slot's number as people count it (1 or 2): HDLCGW belongs in 1. */
static int other_slot_number(void)
{
    return (other_firmware() == BOARD_FW_HDLCGW) ? 1 : 2;
}

/* ---- the list ---- */

/**
 * @brief One hex digit's value.
 * @return 0..15, or -1 when it is not a hex digit.
 */
static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }
    return -1;
}

/**
 * @brief The start of the next line.
 * @return The character after the line's end; the NUL when this was the last line.
 */
static const char *next_line(const char *p)
{
    while (*p != '\0' && *p != '\n')
    {
        p++;
    }
    return (*p == '\n') ? p + 1 : p;
}

/**
 * @brief Whether a line starts with a word followed by a space.
 * @return The character after the space, or NULL when the line starts with something else.
 */
static const char *after_word(const char *line, const char *word)
{
    size_t n = strlen(word);

    if (strncmp(line, word, n) != 0 || line[n] != ' ')
    {
        return NULL;
    }
    return line + n + 1u;
}

/** @brief Whether this character ends a line's last word. */
static bool at_line_end(char c)
{
    return c == '\0' || c == '\n' || c == '\r';
}

bool update_list_version(const char *list, char *version, size_t cap)
{
    const char *p;

    for (p = list; *p != '\0'; p = next_line(p))
    {
        const char *v = after_word(p, "version");
        size_t n = 0;

        if (v == NULL)
        {
            continue;
        }
        while (!at_line_end(v[n]) && v[n] != ' ')
        {
            n++;
        }
        if (n == 0u || n >= cap)
        {
            return false;
        }
        memcpy(version, v, n);
        version[n] = '\0';
        return true;
    }
    return false;
}

bool update_list_find(const char *list, const char *name, update_file *out)
{
    const char *p;

    for (p = list; *p != '\0'; p = next_line(p))
    {
        const char *v = after_word(p, name);
        uint32_t size = 0;
        int digits = 0;

        if (v == NULL)
        {
            continue;
        }
        while (*v >= '0' && *v <= '9' && digits < 9)
        {
            size = size * 10u + (uint32_t)(*v - '0');
            v++;
            digits++;
        }
        if (digits == 0 || *v != ' ' || strlen(name) >= sizeof out->name)
        {
            return false;
        }
        v++;
        for (size_t i = 0; i < sizeof out->sha256; i++)
        {
            int hi = hex_value(v[2u * i]);
            int lo = (hi < 0) ? -1 : hex_value(v[2u * i + 1u]);
            if (lo < 0)
            {
                return false;
            }
            out->sha256[i] = (uint8_t)((hi << 4) | lo);
        }
        if (!at_line_end(v[2u * sizeof out->sha256]))
        {
            return false;
        }
        (void)snprintf(out->name, sizeof out->name, "%s", name);
        out->size = size;
        return true;
    }
    return false;
}

/* ---- the work ---- */

/**
 * @brief Open one file of the folder and see that the server has it.
 * @param[in]  name    The file's name there.
 * @param[out] length  Its length as the server gives it, -1 when it does not say.
 * @return true open; false not, and g_job.why says.
 */
static bool open_file(const char *name, int64_t *length)
{
    char url[160];
    int status = 0;
    int rc;

    (void)snprintf(url, sizeof url, "%s%s", UPDATE_BASE, name);
    rc = update_http_open(url, &status, length);
    if (rc != 0)
    {
        (void)snprintf(g_job.why, sizeof g_job.why, "no secure connection to GitHub for %s (error 0x%x)",
                       name, (unsigned)rc);
        return false;
    }
    if (status != 200)
    {
        (void)snprintf(g_job.why, sizeof g_job.why, "GitHub answered %d for %s", status, name);
        update_http_close();
        return false;
    }
    return true;
}

/**
 * @brief Read the list and find the release's version and the file for the other firmware
 *        on this chip (g_job.version, g_job.file).
 * @return true found; false not, and g_job.why says.
 */
static bool read_list(void)
{
    char list[UPDATE_LIST_MAX + 1u];
    char name[40];
    size_t used = 0;
    int64_t length;
    int n;

    if (!open_file(UPDATE_LIST, &length))
    {
        return false;
    }
    while (used < UPDATE_LIST_MAX &&
           (n = update_http_read((uint8_t *)list + used, (int)(UPDATE_LIST_MAX - used))) > 0)
    {
        used += (size_t)n;
    }
    update_http_close();
    list[used] = '\0';
    if (!update_list_version(list, g_job.version, sizeof g_job.version))
    {
        (void)snprintf(g_job.why, sizeof g_job.why, "the list on GitHub (%s) has no version line", UPDATE_LIST);
        return false;
    }
    (void)snprintf(name, sizeof name, "%s-%s.bin", board_firmware_name(other_firmware()), board_chip());
    if (!update_list_find(list, name, &g_job.file))
    {
        (void)snprintf(g_job.why, sizeof g_job.why, "release %s on GitHub has no %s", g_job.version, name);
        return false;
    }
    return true;
}

/**
 * @brief Fetch g_job.file into the other slot and check it.
 * @return true the slot holds it; false not, and g_job.why says.
 */
static bool fetch_file(void)
{
    AuthSha256 sha;
    uint8_t digest[AUTH_SHA256_SIZE];
    char name[40];
    uint8_t *buf;
    int64_t length;
    int n;

    if (g_job.file.size > board_update_room())
    {
        /* Said before anything is opened or erased; board_update_begin has the full text. */
        (void)board_update_begin(g_job.file.size, g_job.why, sizeof g_job.why);
        board_update_abort();
        return false;
    }
    if (!open_file(g_job.file.name, &length))
    {
        return false;
    }
    if (length >= 0 && (uint64_t)length != g_job.file.size)
    {
        (void)snprintf(g_job.why, sizeof g_job.why, "%s is %lu bytes on GitHub and the list says %lu",
                       g_job.file.name, (unsigned long)length, (unsigned long)g_job.file.size);
        update_http_close();
        return false;
    }
    /* Internal RAM: the flash write runs with the cache off, when PSRAM cannot be read. */
    buf = (uint8_t *)heap_caps_malloc(UPDATE_CHUNK, MALLOC_CAP_INTERNAL);
    if (buf == NULL)
    {
        (void)snprintf(g_job.why, sizeof g_job.why, "no %u bytes of memory to fetch with", (unsigned)UPDATE_CHUNK);
        update_http_close();
        return false;
    }
    /* From here the other slot's old firmware is gone. */
    if (board_update_begin(g_job.file.size, g_job.why, sizeof g_job.why) != 0)
    {
        free(buf);
        update_http_close();
        return false;
    }
    g_job.slot_emptied = true;
    auth_sha256_init(&sha);
    while (g_job.got < g_job.file.size &&
           (n = update_http_read(buf, (int)UPDATE_CHUNK)) > 0)
    {
        if ((uint32_t)n > g_job.file.size - g_job.got)
        {
            /* A server that sends on past the list's length: the listed bytes are the file,
             * and their SHA-256 decides whether they are the right ones. */
            n = (int)(g_job.file.size - g_job.got);
        }
        auth_sha256_update(&sha, buf, (size_t)n);
        if (board_update_write(buf, (size_t)n, g_job.why, sizeof g_job.why) != 0)
        {
            free(buf);
            update_http_close();
            board_update_abort();
            return false;
        }
        g_job.got += (uint32_t)n;
    }
    free(buf);
    update_http_close();
    if (g_job.got != g_job.file.size)
    {
        (void)snprintf(g_job.why, sizeof g_job.why, "the connection broke after %lu of %lu bytes",
                       (unsigned long)g_job.got, (unsigned long)g_job.file.size);
        board_update_abort();
        return false;
    }
    auth_sha256_final(&sha, digest);
    if (memcmp(digest, g_job.file.sha256, sizeof digest) != 0)
    {
        (void)snprintf(g_job.why, sizeof g_job.why,
                       "the SHA-256 of what arrived is not the one in the list (it starts %02x%02x%02x%02x, "
                       "the list says %02x%02x%02x%02x)",
                       digest[0], digest[1], digest[2], digest[3], g_job.file.sha256[0],
                       g_job.file.sha256[1], g_job.file.sha256[2], g_job.file.sha256[3]);
        board_update_abort();
        return false;
    }
    (void)snprintf(name, sizeof name, "%s %s", board_firmware_name(other_firmware()), g_job.version);
    return board_update_end(name, g_job.why, sizeof g_job.why) == 0;
}

void update_run(void)
{
    uint32_t start = millis();

    g_job.ok = read_list() && (g_job.kind != JOB_GET || fetch_file());
    g_job.ms = millis() - start;
    g_job.low_mark = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    g_job.stack_used = UPDATE_STACK - (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    g_job.running = false;
}

/**
 * @brief The task: do the job, end.
 * @param[in] param  Unused.
 */
static void update_task(void *param)
{
    (void)param;
    update_run();
    vTaskDelete(NULL);
}

/* ---- the commands ---- */

/**
 * @brief Say how far the running job is.
 * @param[in] call  Where the text goes.
 */
static void show_running(const CliCall *call)
{
    if (g_job.kind == JOB_GET && g_job.file.size != 0u)
    {
        cli_printf(call, "Fetching %s from GitHub: %lu of %lu KB. UPDATE shows how far it is.\r\n",
                   g_job.file.name, (unsigned long)(g_job.got / 1024u),
                   (unsigned long)(g_job.file.size / 1024u));
    }
    else
    {
        cli_printf(call, "Asking GitHub; UPDATE shows the answer in a few seconds.\r\n");
    }
}

/**
 * @brief Start a job.
 * @param[in] call  Where the text goes.
 * @param[in] kind  What to do.
 */
static void start(const CliCall *call, job_kind kind)
{
    if (g_job.running)
    {
        show_running(call);
        if (g_job.kind != kind)
        {
            /* One job at a time. Asking for the same one again just shows how far it is;
             * asking for the OTHER one is not carried out, and the line says so. */
            cli_printf(call, "That runs first; give the command again when it is done.\r\n");
            cli_fail(call);
        }
        return;
    }
    if (WiFi.status() != WL_CONNECTED)
    {
        cli_printf(call, "WiFi is not joined (WIFI SETUP); GitHub cannot be reached.\r\n");
        cli_fail(call);
        return;
    }
    memset(&g_job, 0, sizeof g_job);
    g_job.kind = kind;
    g_job.running = true;
    if (board_task_create(update_task, "Update", UPDATE_STACK, NULL, 1, CORE_ROLE_NETWORK) != pdPASS)
    {
        g_job.running = false;
        g_job.kind = JOB_NONE;
        cli_printf(call, "No %u bytes of memory for the task that does it; nothing was tried.\r\n",
                   (unsigned)UPDATE_STACK);
        cli_fail(call);
        return;
    }
    if (kind == JOB_GET)
    {
        cli_printf(call, "Fetching %s from GitHub into slot %d; this firmware keeps running.\r\n"
                         "UPDATE shows how far it is.\r\n",
                   board_firmware_name(other_firmware()), other_slot_number());
    }
    else
    {
        cli_printf(call, "Asking GitHub; UPDATE shows the answer in a few seconds.\r\n");
    }
}

void update_show(const CliCall *call, const char *args)
{
    const char *other = board_firmware_name(other_firmware());
    board_update_times times;

    (void)args;
    if (g_job.running)
    {
        show_running(call);
        return;
    }
    if (g_job.kind == JOB_NONE)
    {
        cli_printf(call, "UPDATE CHECK asks GitHub for the newest release. UPDATE GET fetches %s into slot %d.\r\n",
                   other, other_slot_number());
        return;
    }
    cli_heading(call, "Firmware on GitHub");
    if (g_job.version[0] != '\0')
    {
        cli_field(call, "Newest release", "%s", g_job.version);
    }
    cli_field(call, "This board runs", "%s %s (%s)", board_firmware_name(board_me()), board_version(),
              board_chip());
    if (!g_job.ok)
    {
        cli_field(call, "Result", "FAILED: %s", g_job.why);
        if (g_job.slot_emptied)
        {
            cli_field(call, "Slot", "slot %d is EMPTY now: its old %s was erased for the new one",
                      other_slot_number(), other);
        }
    }
    else if (g_job.kind == JOB_GET)
    {
        cli_field(call, "Result", "%s %s is in slot %d: %lu bytes in %lu s, SHA-256 right, accepted by the chip",
                  other, g_job.version, other_slot_number(), (unsigned long)g_job.file.size,
                  (unsigned long)(g_job.ms / 1000u));
        /* What the flash calls cost: while one runs the chip runs nothing that lives in
         * flash, and the line receiver's task was seen held up (BUGS.md B8). */
        board_update_get_times(&times);
        cli_field(call, "Flash", "erase %lu ms, %lu writes in %lu ms (the longest %lu us), check %lu ms",
                  (unsigned long)times.erase_ms, (unsigned long)times.writes,
                  (unsigned long)times.write_total_ms, (unsigned long)times.write_longest_us,
                  (unsigned long)times.check_ms);
    }
    else
    {
        cli_field(call, "UPDATE GET fetches", "%s, %lu bytes, into slot %d", g_job.file.name,
                  (unsigned long)g_job.file.size, other_slot_number());
    }
    cli_field(call, "Memory", "%lu bytes of internal RAM free at the lowest; task stack %lu of %u",
              (unsigned long)g_job.low_mark, (unsigned long)g_job.stack_used, (unsigned)UPDATE_STACK);
    if (!g_job.ok)
    {
        cli_printf(call, "%s\r\n", g_job.slot_emptied ? "UPDATE GET tries again; this firmware is untouched."
                                                      : "Nothing was changed on the board.");
    }
    else if (g_job.kind == JOB_GET)
    {
        cli_printf(call, "FIRMWARE SWITCH starts it.\r\n");
    }
    else
    {
        cli_printf(call, "FIRMWARE shows what the slots hold now.\r\n");
    }
}

/** @brief UPDATE CHECK. */
static void update_check(const CliCall *call, const char *args)
{
    (void)args;
    start(call, JOB_CHECK);
}

/** @brief UPDATE GET. */
static void update_get(const CliCall *call, const char *args)
{
    (void)args;
    start(call, JOB_GET);
}

// clang-format off
const CliCommand UPDATE_SUBS[] =
{
    { "CHECK", 0, 0, "", "Ask GitHub what the newest release is",
      "Starts it; UPDATE a few seconds later shows the answer. Nothing is changed on the board.",
      update_check, NULL, NULL },
    { "GET",   0, CLI_ADMIN, "", "Fetch the other firmware from GitHub into its slot",
      "The other slot's old firmware is erased as the new one is written, so a fetch that\n"
      "fails leaves that slot empty until UPDATE GET works. This firmware keeps running and is\n"
      "not touched; what was fetched starts only with FIRMWARE SWITCH. Each erased piece holds\n"
      "up the line receiver for about 26 ms: within its buffer up to 307200 bit/s.",
      update_get, NULL, NULL },
    CLI_END
};
// clang-format on
