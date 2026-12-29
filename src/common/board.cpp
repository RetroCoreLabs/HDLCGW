/**************************************************************************
** BOARD - what both firmwares on one HDLC-ESP32-S2 board share           **
**                                                                       **
** See board.h for the slots, the button, the LEDs and the settings.     **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#include "board.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <strings.h>

#include <Arduino.h>
#include <Preferences.h>
#include <soc/soc_caps.h>   /* SOC_CPU_CORES_NUM, for board_task_create */
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_app_desc.h>
#include <esp_ota_ops.h>
#include <esp_heap_caps.h>
#include <esp_partition.h>
#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_mac.h>
#include <esp_app_format.h>
#include <esp_efuse.h>
#include <esp_wifi.h>
#include <esp_efuse_table.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_rom_sys.h>
#include <esp32-hal-tinyusb.h>   /* usb_persist_restart() for board_restart_into_download() */
#include <stdlib.h>

#include "libhdlc/control_frame.h"   /* control_frame_line(): the key=value lines of HELLO */

/* The shared NVS namespace. Keys: "ssid", "pass", "rate"; "fw1"/"fw2" and
 * "id1"/"id2" (what each slot was last seen running); "mig" (the one-time copy
 * from the old per-firmware keys has been done). */
static const char *const NAMESPACE = "board";

static const char *const FW_NAME[2] = { "HDLCGW", "XMSGGW" };
static const uint8_t LED_PIN[2] = { BOARD_PIN_LED_HDLCGW, BOARD_PIN_LED_XMSGGW };

/* A slot this small is the flash layout the boards had until December 2026 (two slots of
 * 0x140000 bytes, the ESP32 core's "default"). Since then the layout is the core's
 * "min_spiffs": two slots of 0x1E0000 bytes, because a firmware that can fetch the other one
 * from GitHub does not fit in 0x140000 (XMSGGW came to 105 percent, measured 2026-12-23).
 * FIRMWARE says so on a board that still has the old layout. The code finds the slots by
 * type, never by address, so one firmware runs on both layouts. */
#define SLOT_SIZE_NOW 0x1E0000u

/* How many bytes of the image's ELF SHA-256 (esp_app_desc_t.app_elf_sha256,
 * written per build by esptool elf2image --elf-sha256-offset) identify it. */
#define ID_BYTES 8

/* The button counts as held after this long low at start, sampled every BUTTON_STEP_MS. */
#define BUTTON_HELD_MS 50u
#define BUTTON_STEP_MS 5u

/* A button still held after this long is taken as stuck or shorted and ignored. */
#define BUTTON_STUCK_MS 10000u


typedef enum
{
    ASK_NONE,
    ASK_SSID,
    ASK_PASS,
    ASK_NODE
} ask_step;

/* Everything this module keeps between calls. In PSRAM (board_start), not in
 * fixed variables: HDLCGW's internal RAM is full to the last few bytes (the
 * line and USB rings live there, hot_path.h), and these 60 bytes did not fit
 * (link error "dram0_0_seg overflowed by 40 bytes", 2026-11-12). Only the
 * pointer is in internal RAM. NULL before board_start() or when the 60 bytes
 * could not be had: then nothing here acts. */
/* Most networks the WiFi question lists (strongest first, as the scan gives them). */
#define SCAN_MAX 20

typedef struct
{
    board_firmware me;
    int slot;                    /* running slot, 0 or 1; -1 when not an OTA slot */
    volatile bool trial;         /* chosen by a switch and not yet kept */
    bool led_on;
    const char *version;         /* board_start()'s, a string literal of the caller */
    const board_ask_ops *ops;    /* board_ask_start()'s */
    ask_step ask;
    char new_ssid[BOARD_SSID_SIZE];   /* typed name, kept until the password is in */
    int found;                        /* networks the scan listed, 0..SCAN_MAX */
    char found_ssid[SCAN_MAX][BOARD_SSID_SIZE];   /* their names, for an answer by number */
    bool setup;                       /* the questions came from WIFI SETUP, not console start */
    volatile uint8_t wifi_cfg;        /* WIFI_CFG_*, for the WiFi LED (wifi_led_task) */
    bool update_open;                 /* board_update_begin() worked and nothing ended it yet */
    esp_ota_handle_t update;          /* the chip library's handle for that write */
    board_update_times update_times;  /* how long its flash calls took (defect B8) */
    uint64_t update_write_us;         /* all board_update_write() calls together */
} board_state;

/* What the stored settings say about WiFi, for the on-board LED. */
#define WIFI_CFG_NONE    0u   /* no network stored: blink fast */
#define WIFI_CFG_STORED  1u   /* a network stored: blink slowly until joined, then on */
#define WIFI_CFG_REFUSED 2u   /* the admin answered NONE (no WiFi wanted): off */

static board_state *S = NULL;

/** @brief Read again what the settings say about WiFi (S->wifi_cfg). */
static void refresh_wifi_cfg(void)
{
    char ssid[BOARD_SSID_SIZE];
    char pass[BOARD_PASS_SIZE];
    uint8_t cfg;
    if (S == NULL)
    {
        return;
    }
    if (board_no_wifi())
    {
        cfg = WIFI_CFG_REFUSED;
    }
    else
    {
        cfg = (board_wifi(ssid, pass) == 0) ? WIFI_CFG_STORED : WIFI_CFG_NONE;
    }
    memset(pass, 0, sizeof pass);
    S->wifi_cfg = cfg;
}

/* The on-board LED (LED_BUILTIN, GPIO 15 on the LOLIN S2 Mini) shows the WiFi
 * state, the same in both firmwares (Ronny, 2026-11-14):
 *   no network stored            blinks fast (5 times a second)
 *   stored, not joined           blinks slowly (once a second)
 *   joined                       steady on
 *   WiFi refused (NONE) or off   off
 * HIGH lights it (assumed from the core's LED_BUILTIN; not checked on the board). */
#define WIFI_LED_FAST_MS 100u
#define WIFI_LED_SLOW_MS 500u
#define WIFI_LED_TICK_MS 50u

/** @brief FreeRTOS task: drive the WiFi LED. Never returns. */
static void wifi_led_task(void *arg)
{
    uint32_t elapsed = 0;
    bool lit = false;
    (void)arg;
    pinMode(LED_BUILTIN, OUTPUT);
    for (;;)
    {
        uint8_t cfg = (S != NULL) ? S->wifi_cfg : WIFI_CFG_NONE;
        bool want;
        if (cfg == WIFI_CFG_REFUSED || (cfg == WIFI_CFG_STORED && WiFi.getMode() == WIFI_OFF))
        {
            want = false;   /* no WiFi wanted, or switched off (HDLCGW WIFI OFF) */
        }
        else if (cfg == WIFI_CFG_STORED && WiFi.status() == WL_CONNECTED)
        {
            want = true;
        }
        else
        {
            uint32_t half = (cfg == WIFI_CFG_NONE) ? WIFI_LED_FAST_MS : WIFI_LED_SLOW_MS;
            want = ((elapsed / half) % 2u) == 0u;
        }
        if (want != lit)
        {
            lit = want;
            digitalWrite(LED_BUILTIN, lit ? HIGH : LOW);
        }
        elapsed = elapsed + WIFI_LED_TICK_MS;
        vTaskDelay(pdMS_TO_TICKS(WIFI_LED_TICK_MS));
    }
}

/**
 * Keep a newly chosen firmware on trial (board.h). The Arduino core calls this
 * weak C function in initArduino(); its own answer, false, marks every new
 * firmware good at once, so the bootloader could never go back. With true the
 * core leaves the firmware PENDING_VERIFY and board_tick() keeps it after
 * BOARD_TRIAL_MS.
 */
extern "C" bool verifyRollbackLater(void)
{
    return true;
}

/**
 * @brief The app partition of one slot.
 * @param[in] slot  0 or 1.
 * @return The partition, or NULL when the table has none.
 */
static const esp_partition_t *slot_partition(int slot)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP,
                                    (esp_partition_subtype_t)(ESP_PARTITION_SUBTYPE_APP_OTA_0 + slot),
                                    NULL);
}

/**
 * @brief Which slot a partition is.
 * @return 0 or 1, or -1 when it is not one of the two OTA slots.
 */
static int partition_slot(const esp_partition_t *part)
{
    if (part == NULL || part->type != ESP_PARTITION_TYPE_APP)
    {
        return -1;
    }
    if (part->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0)
    {
        return 0;
    }
    if (part->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1)
    {
        return 1;
    }
    return -1;
}

/** @brief Turn both LEDs on or off, or just ours. */
static void leds(bool own, bool other)
{
    digitalWrite(LED_PIN[S->me], own ? HIGH : LOW);
    digitalWrite(LED_PIN[1 - (int)S->me], other ? HIGH : LOW);
}

/**
 * @brief Whether the button is held now: low for BUTTON_HELD_MS without a break.
 */
static bool button_held(void)
{
    uint32_t low_ms = 0;
    while (low_ms < BUTTON_HELD_MS)
    {
        if (digitalRead(BOARD_PIN_BUTTON) != LOW)
        {
            return false;
        }
        delay(BUTTON_STEP_MS);
        low_ms += BUTTON_STEP_MS;
    }
    return true;
}

/**
 * @brief Whether a slot holds a firmware image; fills its description.
 */
static bool slot_has_firmware(int slot, esp_app_desc_t *desc)
{
    const esp_partition_t *part = slot_partition(slot);
    return part != NULL && esp_ota_get_partition_description(part, desc) == ESP_OK;
}

/**
 * @brief Remember which firmware a slot holds, for FIRMWARE. Written only
 *        when it changed, to spare the flash.
 * @param[in] slot  0 or 1.
 * @param[in] name  What it is, "XMSGGW 0.4.0".
 * @param[in] id    The image's own mark (the first ID_BYTES of its ELF SHA-256): the name
 *                  counts only for as long as the slot holds that image.
 */
static void record_slot_as(int slot, const char *name, const uint8_t *id)
{
    Preferences p;
    char key[4] = { 'f', 'w', '1', '\0' };
    char ikey[4] = { 'i', 'd', '1', '\0' };
    char old[40];
    uint8_t old_id[ID_BYTES];

    if (slot < 0 || !p.begin(NAMESPACE, false))
    {
        return;
    }
    key[2] = (char)('1' + slot);
    ikey[2] = (char)('1' + slot);
    old[0] = '\0';
    if (p.isKey(key))
    {
        (void)p.getString(key, old, sizeof old);
    }
    if (strcmp(old, name) != 0)
    {
        (void)p.putString(key, name);
    }
    memset(old_id, 0, sizeof old_id);
    if (p.isKey(ikey))
    {
        (void)p.getBytes(ikey, old_id, sizeof old_id);
    }
    if (memcmp(old_id, id, ID_BYTES) != 0)
    {
        (void)p.putBytes(ikey, id, ID_BYTES);
    }
    p.end();
}

/**
 * @brief Remember that the running slot holds this firmware.
 * @param[in] version  Our version text.
 */
static void record_slot(const char *version)
{
    char name[40];

    (void)snprintf(name, sizeof name, "%s %s", FW_NAME[S->me], version);
    record_slot_as(S->slot, name, esp_app_get_description()->app_elf_sha256);
}

/**
 * @brief The name a slot was last seen running, when its image is still the same one.
 * @param[in]  slot  0 or 1.
 * @param[in]  desc  The image's description.
 * @param[out] name  At least 40 bytes; "" when not known.
 */
static void slot_name(int slot, const esp_app_desc_t *desc, char *name, size_t cap)
{
    Preferences p;
    char key[4] = { 'f', 'w', (char)('1' + slot), '\0' };
    char ikey[4] = { 'i', 'd', (char)('1' + slot), '\0' };
    uint8_t id[ID_BYTES];

    name[0] = '\0';
    if (!p.begin(NAMESPACE, true))
    {
        return;
    }
    if (p.isKey(key) && p.isKey(ikey) && p.getBytes(ikey, id, sizeof id) == sizeof id &&
        memcmp(id, desc->app_elf_sha256, ID_BYTES) == 0)
    {
        (void)p.getString(key, name, cap);
    }
    p.end();
}

/**
 * @brief Copy one string key from an old namespace, when it is there and not empty.
 * @return true when something was copied into out.
 */
static bool old_string(const char *ns, const char *key, char *out, size_t cap)
{
    Preferences p;
    out[0] = '\0';
    if (!p.begin(ns, true))
    {
        return false;
    }
    if (p.isKey(key))
    {
        (void)p.getString(key, out, cap);
    }
    p.end();
    return out[0] != '\0';
}

/**
 * @brief Once per board: copy the WiFi network and the line rate from the
 *        keys each firmware kept before (XMSGGW's first, it was set later and
 *        on purpose; then HDLCGW's). The old keys are left as they were, so an
 *        older build of either firmware still finds them.
 */
static void migrate_settings(void)
{
    Preferences p;
    char ssid[BOARD_SSID_SIZE];
    char pass[BOARD_PASS_SIZE];

    if (!p.begin(NAMESPACE, false))
    {
        return;
    }
    if (p.isKey("mig"))
    {
        p.end();
        return;
    }
    if (!p.isKey("ssid"))
    {
        bool found = old_string("xmsggw", "wssid", ssid, sizeof ssid);
        const char *ns = "xmsggw";
        const char *pkey = "wpass";
        if (!found)
        {
            found = old_string("hdlcgw", "ssid", ssid, sizeof ssid);
            ns = "hdlcgw";
            pkey = "pass";
        }
        if (found)
        {
            (void)old_string(ns, pkey, pass, sizeof pass);
            (void)p.putString("ssid", ssid);
            (void)p.putString("pass", pass);
            memset(pass, 0, sizeof pass);
        }
    }
    if (!p.isKey("rate"))
    {
        Preferences old;
        uint32_t rate = 0;
        if (old.begin("xmsggw", true))
        {
            rate = old.getULong("rate", 0);
            old.end();
        }
        if (rate != 0)
        {
            (void)p.putULong("rate", rate);
        }
    }
    (void)p.putUChar("mig", 1);
    p.end();
}

void board_start(board_firmware me, const char *version)
{
    esp_ota_img_states_t state;
    const esp_partition_t *running = esp_ota_get_running_partition();

    S = (board_state *)heap_caps_calloc(1, sizeof *S, MALLOC_CAP_SPIRAM);
    if (S == NULL)
    {
        S = (board_state *)calloc(1, sizeof *S);
    }
    if (S == NULL)
    {
        return;   /* no LEDs, no button, no switch; the firmware itself still runs */
    }
    S->led_on = true;
    S->ask = ASK_NONE;
    S->me = me;
    S->version = version;
    S->slot = partition_slot(running);
    pinMode(LED_PIN[0], OUTPUT);
    pinMode(LED_PIN[1], OUTPUT);
    leds(true, false);
    pinMode(BOARD_PIN_BUTTON, INPUT_PULLUP);

    S->trial = (running != NULL && esp_ota_get_state_partition(running, &state) == ESP_OK &&
               state == ESP_OTA_IMG_PENDING_VERIFY);

    record_slot(version);
    migrate_settings();
    refresh_wifi_cfg();
    (void)board_task_create(wifi_led_task, "WiFi LED", 2048, NULL, 1, CORE_ROLE_NETWORK);

    delay(2); /* let the pull-up lift the pin before the first read */
    if (S->slot >= 0 && button_held())
    {
        uint32_t held_ms = 0;
        esp_app_desc_t desc;
        leds(true, true);
        while (digitalRead(BOARD_PIN_BUTTON) == LOW && held_ms < BUTTON_STUCK_MS)
        {
            delay(10);
            held_ms += 10u;
        }
        if (held_ms < BUTTON_STUCK_MS && slot_has_firmware(1 - S->slot, &desc) &&
            esp_ota_set_boot_partition(slot_partition(1 - S->slot)) == ESP_OK)
        {
            leds(false, false);
            esp_restart();
        }
        /* Nothing to switch to, or the button is stuck: say so with three
         * quick blinks and carry on with this firmware. */
        for (int i = 0; i < 3; i++)
        {
            leds(false, false);
            delay(150);
            leds(true, false);
            delay(150);
        }
    }
}

void board_tick(uint32_t now_ms)
{
    if (S == NULL || !S->trial)
    {
        return;
    }
    if (now_ms >= BOARD_TRIAL_MS)
    {
        (void)esp_ota_mark_app_valid_cancel_rollback();
        S->trial = false;
        S->led_on = true;
        leds(true, false);
        return;
    }
    S->led_on = !S->led_on;
    leds(S->led_on, false);
}

/**
 * @brief One FIRMWARE line for a slot.
 */
static size_t report_slot(int slot, char *out, size_t cap)
{
    esp_app_desc_t desc;
    char name[40];
    esp_ota_img_states_t state;
    const esp_partition_t *part = slot_partition(slot);
    int n;

    /* Where the slot really is on THIS board (the two flash layouts differ, SLOT_SIZE_NOW). */
    unsigned long addr = (part != NULL) ? (unsigned long)part->address : 0ul;

    if (slot == S->slot)
    {
        n = snprintf(out, cap, "  Slot %d (0x%lx): %s %s - running now%s%s\r\n", slot + 1,
                     addr, FW_NAME[S->me], S->version,
                     S->trial ? " (on trial: kept after 10 s)" : "",
                     ((int)S->me != slot) ? " (it belongs in the other slot)" : "");
    }
    else if (!slot_has_firmware(slot, &desc))
    {
        n = snprintf(out, cap, "  Slot %d (0x%lx): empty\r\n", slot + 1, addr);
    }
    else
    {
        bool failed = part != NULL && esp_ota_get_state_partition(part, &state) == ESP_OK &&
                      (state == ESP_OTA_IMG_INVALID || state == ESP_OTA_IMG_ABORTED);
        slot_name(slot, &desc, name, sizeof name);
        n = snprintf(out, cap, "  Slot %d (0x%lx): %s%s\r\n", slot + 1, addr,
                     name[0] != '\0' ? name : "a firmware that has not run on this board yet",
                     failed ? " - did not start the last time, the board went back" : "");
    }
    if (n < 0)
    {
        return 0;
    }
    return ((size_t)n < cap) ? (size_t)n : cap - 1u;
}

void board_firmware_report(char *out, size_t cap)
{
    size_t used = 0;
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    int next = partition_slot(boot);
    int n;

    if (cap == 0)
    {
        return;
    }
    out[0] = '\0';
    if (S == NULL)
    {
        (void)snprintf(out, cap, "Firmware slots: not known (no memory at start).\r\n");
        return;
    }
    n = snprintf(out, cap, "Firmware (slot 1 = HDLCGW, slot 2 = XMSGGW):\r\n");
    used = (n > 0 && (size_t)n < cap) ? (size_t)n : cap - 1u;
    used += report_slot(0, out + used, cap - used);
    used += report_slot(1, out + used, cap - used);
    if (next >= 0 && next != S->slot)
    {
        n = snprintf(out + used, cap - used, "  Slot %d starts at the next restart.\r\n",
                     next + 1);
        used += (n > 0 && (size_t)n < cap - used) ? (size_t)n : 0u;
    }
    n = snprintf(out + used, cap - used,
                 "  FIRMWARE SWITCH, or hold the button while the board starts, "
                 "to run the other one.\r\n");
    used += (n > 0 && (size_t)n < cap - used) ? (size_t)n : 0u;
    {
        const esp_partition_t *part = slot_partition(0);
        if (part != NULL && part->size < SLOT_SIZE_NOW)
        {
            (void)snprintf(out + used, cap - used,
                           "  This board has the old flash layout: slots of %lu KB, where firmware "
                           "now is made for %lu KB.\r\n"
                           "  Install everything once over USB (docs/INSTALL.md) before a newer "
                           "firmware is written to one slot.\r\n",
                           (unsigned long)(part->size / 1024u), (unsigned long)(SLOT_SIZE_NOW / 1024u));
        }
    }
}

board_firmware board_me(void)
{
    return (S != NULL) ? S->me : BOARD_FW_HDLCGW;
}

const char *board_version(void)
{
    return (S != NULL && S->version != NULL) ? S->version : "";
}

const char *board_firmware_name(board_firmware fw)
{
    return FW_NAME[(fw == BOARD_FW_XMSGGW) ? 1 : 0];
}

const char *board_chip(void)
{
#if defined(CONFIG_IDF_TARGET_ESP32S3)
    return "esp32s3";
#else
    return "esp32s2";
#endif
}

uint32_t board_update_room(void)
{
    const esp_partition_t *part;

    if (S == NULL || S->slot < 0)
    {
        return 0;
    }
    part = slot_partition(1 - S->slot);
    return (part != NULL) ? (uint32_t)part->size : 0u;
}

int board_update_begin(uint32_t size, char *why, size_t cap)
{
    const esp_partition_t *part;
    esp_err_t err;
    int64_t started;

    if (S == NULL || S->slot < 0)
    {
        (void)snprintf(why, cap, "this firmware is not in slot 1 or 2, so there is no other slot to write");
        return -1;
    }
    if (S->update_open)
    {
        (void)snprintf(why, cap, "a firmware is being written already");
        return -1;
    }
    if (S->trial)
    {
        /* The chip library refuses a write while the running firmware is not kept yet. */
        (void)snprintf(why, cap, "this firmware is on trial for its first %u s; try again then",
                       (unsigned)(BOARD_TRIAL_MS / 1000u));
        return -1;
    }
    part = slot_partition(1 - S->slot);
    if (part == NULL)
    {
        (void)snprintf(why, cap, "the flash has no slot %d", 2 - S->slot);
        return -1;
    }
    if (size == 0u || size > part->size)
    {
        (void)snprintf(why, cap, "the file is %lu bytes and slot %d holds %lu%s",
                       (unsigned long)size, 2 - S->slot, (unsigned long)part->size,
                       (part->size < SLOT_SIZE_NOW)
                           ? " (the old flash layout: install everything once over USB, docs/INSTALL.md)"
                           : "");
        return -1;
    }
    memset(&S->update_times, 0, sizeof S->update_times);
    S->update_write_us = 0;
    started = esp_timer_get_time();
    /* OTA_WITH_SEQUENTIAL_WRITES, not `size`: with the size given the chip library erases the
     * whole file's room here, in 64 KB blocks, and each block erase held the task that empties
     * the line receiver about 90 ms (S3 on the PCB, 2026-12-26: 22 blocks in 1971 ms, 22 gaps
     * over 20 ms, the longest 98 ms; the receive ring is 2048 bytes, 53 ms at 307200 bit/s).
     * This way each 4 KB piece is erased when the write reaches it (defect B8). The size was
     * checked against the slot just above. */
    err = esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &S->update);
    S->update_times.erase_ms = (uint32_t)((esp_timer_get_time() - started) / 1000);
    if (err != ESP_OK)
    {
        (void)snprintf(why, cap, "slot %d could not be opened for writing (%s)", 2 - S->slot,
                       esp_err_to_name(err));
        return -1;
    }
    S->update_open = true;
    return 0;
}

int board_update_write(const uint8_t *data, size_t len, char *why, size_t cap)
{
    esp_err_t err;
    int64_t started;
    uint32_t took;

    if (S == NULL || !S->update_open)
    {
        (void)snprintf(why, cap, "no firmware write is open");
        return -1;
    }
    started = esp_timer_get_time();
    err = esp_ota_write(S->update, data, len);
    took = (uint32_t)(esp_timer_get_time() - started);
    S->update_times.writes++;
    S->update_write_us += took;
    S->update_times.write_total_ms = (uint32_t)(S->update_write_us / 1000u);
    if (took > S->update_times.write_longest_us)
    {
        S->update_times.write_longest_us = took;
    }
    if (err != ESP_OK)
    {
        (void)snprintf(why, cap, "the flash write failed (%s)", esp_err_to_name(err));
        return -1;
    }
    return 0;
}

int board_update_end(const char *name, char *why, size_t cap)
{
    esp_app_desc_t desc;
    esp_err_t err;
    int other;
    int64_t started;

    if (S == NULL || !S->update_open)
    {
        (void)snprintf(why, cap, "no firmware write is open");
        return -1;
    }
    other = 1 - S->slot;
    S->update_open = false;
    /* esp_ota_end reads the whole image back and checks it: its magic number, that it is
     * for this chip, every segment, and the SHA-256 the build put at its end. */
    started = esp_timer_get_time();
    err = esp_ota_end(S->update);
    S->update_times.check_ms = (uint32_t)((esp_timer_get_time() - started) / 1000);
    if (err != ESP_OK)
    {
        (void)snprintf(why, cap, "the chip does not accept what was written as a firmware for it (%s)",
                       esp_err_to_name(err));
        return -1;
    }
    if (slot_has_firmware(other, &desc))
    {
        record_slot_as(other, name, desc.app_elf_sha256);
    }
    return 0;
}

void board_update_get_times(board_update_times *out)
{
    if (S == NULL)
    {
        memset(out, 0, sizeof *out);
        return;
    }
    *out = S->update_times;
}

void board_update_abort(void)
{
    if (S != NULL && S->update_open)
    {
        S->update_open = false;
        (void)esp_ota_abort(S->update);
    }
}

int board_firmware_switch(char *out, size_t cap)
{
    esp_app_desc_t desc;
    esp_err_t err;
    int other;

    if (S == NULL || S->slot < 0)
    {
        (void)snprintf(out, cap, "This firmware is not in slot 1 or 2; nothing to switch.\r\n");
        return -1;
    }
    other = 1 - S->slot;
    if (!slot_has_firmware(other, &desc))
    {
        (void)snprintf(out, cap, "Slot %d is empty; install a firmware there first.\r\n",
                       other + 1);
        return -1;
    }
    /* We are running well enough to take a command: keep this one, so a
     * failed start of the other comes back here. */
    if (S->trial)
    {
        (void)esp_ota_mark_app_valid_cancel_rollback();
        S->trial = false;
    }
    err = esp_ota_set_boot_partition(slot_partition(other));
    if (err != ESP_OK)
    {
        (void)snprintf(out, cap, "Could not choose slot %d (%s); still running this one.\r\n",
                       other + 1, esp_err_to_name(err));
        return -1;
    }
    (void)snprintf(out, cap,
                   "Restarting into slot %d. If it restarts within 10 s, the board comes "
                   "back here.\r\n",
                   other + 1);
    return 0;
}

int board_wifi(char *ssid, char *pass)
{
    Preferences p;
    ssid[0] = '\0';
    pass[0] = '\0';
    if (p.begin(NAMESPACE, true))
    {
        if (p.isKey("ssid"))
        {
            (void)p.getString("ssid", ssid, BOARD_SSID_SIZE);
        }
        if (p.isKey("pass"))
        {
            (void)p.getString("pass", pass, BOARD_PASS_SIZE);
        }
        p.end();
    }
    return (ssid[0] != '\0') ? 0 : -1;
}

/**
 * @brief Store one string key in the shared namespace.
 * @return 0 or -1.
 */
static int put_text(const char *key, const char *value, size_t max)
{
    Preferences p;
    size_t len = strlen(value);
    size_t written = 0;
    bool opened;
    if (len > max)
    {
        return -1;
    }
    opened = p.begin(NAMESPACE, false);
    if (opened)
    {
        written = p.putString(key, value);
        p.end();
    }
    /* An empty password writes 0 bytes, so the open must be checked too. */
    return (opened && written == len) ? 0 : -1;
}

bool board_no_wifi(void)
{
    Preferences p;
    bool no = false;
    if (p.begin(NAMESPACE, true))
    {
        no = p.isKey("nowifi") && p.getUChar("nowifi", 0) != 0u;
        p.end();
    }
    return no;
}

/** @brief Store or clear the "no WiFi wanted" answer (key "nowifi"). */
static void set_no_wifi(bool no)
{
    Preferences p;
    if (!p.begin(NAMESPACE, false))
    {
        return;
    }
    if (no)
    {
        (void)p.putUChar("nowifi", 1);
    }
    else if (p.isKey("nowifi"))
    {
        (void)p.remove("nowifi");
    }
    p.end();
    refresh_wifi_cfg();
}

int board_trim_ssid(const char *in, char *out, size_t cap)
{
    size_t start = 0;
    size_t end;

    if (in == NULL || out == NULL || cap == 0u)
    {
        return -1;
    }
    end = strlen(in);
    while (start < end && (in[start] == ' ' || in[start] == '\t'))
    {
        start++;
    }
    while (end > start && (in[end - 1u] == ' ' || in[end - 1u] == '\t'))
    {
        end--;
    }
    if (end == start || end - start > cap - 1u)
    {
        out[0] = '\0';
        return -1;
    }
    memcpy(out, in + start, end - start);
    out[end - start] = '\0';
    return (int)(end - start);
}

int board_set_wifi_ssid(const char *typed)
{
    char ssid[BOARD_SSID_SIZE];
    int rc;

    if (board_trim_ssid(typed, ssid, sizeof ssid) < 0)
    {
        return -1;
    }
    /* A network named on purpose overrides an earlier "no WiFi" answer. */
    set_no_wifi(false);
    rc = put_text("ssid", ssid, BOARD_SSID_SIZE - 1u);
    refresh_wifi_cfg();
    return rc;
}

int board_set_wifi_pass(const char *pass)
{
    return put_text("pass", pass, BOARD_PASS_SIZE - 1u);
}

int board_clear_wifi(void)
{
    Preferences p;
    if (!p.begin(NAMESPACE, false))
    {
        return -1;
    }
    (void)p.remove("ssid");
    (void)p.remove("pass");
    (void)p.remove("nowifi");   /* back to the start: the console asks again */
    p.end();
    refresh_wifi_cfg();
    return 0;
}

uint32_t board_rate(void)
{
    Preferences p;
    uint32_t rate = 0;
    if (p.begin(NAMESPACE, true))
    {
        rate = p.getULong("rate", 0);
        p.end();
    }
    return rate;
}

uint32_t board_rate_start(void)
{
    uint32_t rate = board_rate();
    if (rate < BOARD_RATE_MIN || rate > BOARD_RATE_MAX)
    {
        return BOARD_RATE_DEFAULT;
    }
    return rate;
}

int board_set_rate(uint32_t rate)
{
    Preferences p;
    size_t written = 0;
    if (p.begin(NAMESPACE, false))
    {
        written = p.putULong("rate", rate);
        p.end();
    }
    return (written == sizeof rate) ? 0 : -1;
}

/* ------------------------------------------------------------ task cores */

static int s_cores_active = -1;   /* the setting the tasks of this run were made with; -1 = none yet */

int board_cores(void)
{
    Preferences p;
    int mode = BOARD_CORES_DEFAULT;
    if (p.begin(NAMESPACE, true))
    {
        uint8_t v = p.getUChar("cores", (uint8_t)BOARD_CORES_DEFAULT);
        p.end();
        if (v < CORES_MODES)
        {
            mode = (int)v;
        }   /* a value outside the list (a newer firmware's?) is ignored: the default */
    }
    return mode;
}

int board_cores_active(void)
{
    return (s_cores_active >= 0) ? s_cores_active : board_cores();
}

int board_set_cores(int mode)
{
    Preferences p;
    bool ok = false;
    if (mode != -1 && (mode < 0 || mode >= CORES_MODES))
    {
        return -1;
    }
    if (p.begin(NAMESPACE, false))
    {
        if (mode == -1)
        {
            (void)p.remove("cores");   /* back to the default */
            ok = true;
        }
        else
        {
            ok = (p.putUChar("cores", (uint8_t)mode) == 1u);
        }
        p.end();
    }
    return ok ? 0 : -1;
}

int board_task_create(void (*fn)(void *), const char *name, uint32_t stack, void *arg,
                      unsigned prio, int role)
{
    if (s_cores_active < 0)
    {
        s_cores_active = board_cores();   /* read once: every task of this run uses the same */
    }
    int core = cores_pick(s_cores_active, role, (int)SOC_CPU_CORES_NUM);
    return (int)xTaskCreatePinnedToCore(fn, name, stack, arg, (UBaseType_t)prio, NULL,
                                        (core == CORE_ANY) ? tskNO_AFFINITY : (BaseType_t)core);
}

void board_restart_into_download(void)
{
    /* The core's own call (esp32-hal-tinyusb.c, core 3.3.12): it registers a
     * shutdown handler that sets RTC_CNTL_FORCE_DOWNLOAD_BOOT and restarts, so
     * the chip comes up in the ROM download mode on USB (303A:0002) with no
     * button pressed. The same call the core makes for the 1200-baud touch. */
    usb_persist_restart(RESTART_BOOTLOADER);
}

/* -------------------------------------------------------- time zone and NTP */

void board_timezone(char *out, size_t cap)
{
    Preferences p;
    size_t n = 0;

    if (out == NULL || cap == 0u)
    {
        return;
    }
    out[0] = '\0';
    if (p.begin(NAMESPACE, true))
    {
        n = p.getString("tz", out, cap);
        p.end();
    }
    if (n == 0u || out[0] == '\0')
    {
        (void)snprintf(out, cap, "%s", BOARD_TZ_DEFAULT);
    }
}

int board_set_timezone(const char *tz)
{
    Preferences p;
    bool ok = false;

    if (tz != NULL && strlen(tz) >= BOARD_TZ_SIZE)
    {
        return -1;
    }
    if (p.begin(NAMESPACE, false))
    {
        if (tz == NULL || tz[0] == '\0')
        {
            (void)p.remove("tz");   /* back to the default */
            ok = true;
        }
        else
        {
            ok = (p.putString("tz", tz) == strlen(tz));
        }
        p.end();
    }
    if (ok)
    {
        board_apply_timezone();
    }
    return ok ? 0 : -1;
}

void board_apply_timezone(void)
{
    char tz[BOARD_TZ_SIZE];
    board_timezone(tz, sizeof tz);
    setenv("TZ", tz, 1);   /* newlib's local time reads this */
    tzset();
}

void board_time_start(void)
{
    static bool started = false;
    char tz[BOARD_TZ_SIZE];

    if (started)
    {
        return;   /* the core's SNTP client keeps asking by itself; a second call only restarts it */
    }
    started = true;
    board_timezone(tz, sizeof tz);
    configTzTime(tz, "pool.ntp.org", "time.google.com");
}

/* ------------------------------------------------- missing settings */



static const char ASK_SSID_TEXT[] =
    "\r\n"
    "Type the number of your network and press Enter.\r\n"
    "  (or: its name if it is not listed, SCAN to look again,\r\n"
    "   NONE for no WiFi at all, or just Enter to leave)\r\n"
    "\r\n"
    "Network: ";
static const char ASK_PASS_TEXT[] = "Password (just Enter if the network is open): ";
static const char ASK_NODE_TEXT[] = "Node number, 1 to 65535 (Enter to skip): ";

int board_parse_node(const char *text, uint16_t *node)
{
    uint32_t value = 0;
    size_t i = 0;
    if (text[0] == '\0')
    {
        return -2;
    }
    for (i = 0; text[i] != '\0'; i++)
    {
        if (text[i] < '0' || text[i] > '9')
        {
            return -2;
        }
        if (value <= 65535u)
        {
            value = (value * 10u) + (uint32_t)(text[i] - '0');
        }
    }
    if (value < 1u || value > 65535u)
    {
        return -1;
    }
    *node = (uint16_t)value;
    return 0;
}

/* A scan can fail to START when the radio is busy: just switched on, or in the
 * middle of joining a network (the WiFi task retries a join every few seconds).
 * The driver then answers WIFI_SCAN_FAILED (-2) at once, which is what made
 * WIFI SCAN "give up immediately". So: start the scan without waiting,
 * retry the start while it fails, and poll for the result with a deadline
 * (arduino-esp32 WiFiScan: scanNetworks(true) starts, scanComplete() gives
 * -1 while running, -2 when no scan runs, else the count). */
#define SCAN_START_TRIES   20u     /* 20 x 250 ms = 5 s to get the scan started */
#define SCAN_RETRY_MS      250u
#define SCAN_DEADLINE_MS   15000u  /* a full scan of all channels takes about 2..4 s */
#define SCAN_POLL_MS       100u

/** @brief The network the station is set to join (empty if none), joined or not.
 *  WiFi.SSID() is empty until joined (STA.cpp in core 3.3.12 reads the joined
 *  AP), so this asks the driver for the configured name instead. */
static void join_target(char *out, size_t cap)
{
    wifi_config_t cfg;
    out[0] = '\0';
    if (esp_wifi_get_config(WIFI_IF_STA, &cfg) == ESP_OK)
    {
        (void)snprintf(out, cap, "%.32s", (const char *)cfg.sta.ssid);
    }
}

/**
 * @brief Run one full WiFi scan and wait for it (up to about 20 s).
 *
 * Prints nothing unless the scan fails; then one line saying so.
 *
 * @param[in] print  Where a failure line goes.
 * @return Networks found (>= 0; read them with WiFi.SSID(i) and so on, then
 *         WiFi.scanDelete()), or WIFI_SCAN_FAILED.
 */
static int16_t scan_wait(void (*print)(const char *text))
{
    uint32_t waited = 0;
    uint32_t tries = 0;
    int16_t n;
    char target[BOARD_SSID_SIZE];

    if ((WiFi.getMode() & WIFI_MODE_STA) == 0)
    {
        if (!WiFi.enableSTA(true))   /* a scan needs the station side on */
        {
            print("The WiFi radio could not be switched on, so nothing was scanned.\r\n");
            return WIFI_SCAN_FAILED;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    join_target(target, sizeof target);
    WiFi.scanDelete();   /* drop an old result, or scanNetworks(true) returns it */
    for (;;)
    {
        n = WiFi.scanNetworks(true, true);
        if (n != WIFI_SCAN_FAILED)
        {
            break;
        }
        tries++;
        if (tries == 1u && WiFi.status() != WL_CONNECTED && target[0] != '\0')
        {
            /* The driver will not scan while a join is in progress, and the
             * WiFi task starts a new join every 20 s, so a board with a wrong
             * name stored never let a scan through (bench 2026-11-14, COM20).
             * Stop this attempt; the WiFi task starts the next one by itself.
             * Not printed: Ronny wants no radio details here. */
            (void)WiFi.disconnect(false, false);
            vTaskDelay(pdMS_TO_TICKS(200));
        }
        if (tries >= SCAN_START_TRIES)
        {
            print("The WiFi radio stayed busy for 5 s and never started the scan. Try again.\r\n");
            return WIFI_SCAN_FAILED;
        }
        vTaskDelay(pdMS_TO_TICKS(SCAN_RETRY_MS));
    }
    for (;;)
    {
        n = WiFi.scanComplete();
        if (n >= 0)
        {
            return n;
        }
        if (n == WIFI_SCAN_FAILED || waited >= SCAN_DEADLINE_MS)
        {
            print("The scan stopped before it finished. Try again.\r\n");
            WiFi.scanDelete();
            return WIFI_SCAN_FAILED;
        }
        vTaskDelay(pdMS_TO_TICKS(SCAN_POLL_MS));
        waited = waited + SCAN_POLL_MS;
    }
}

/**
 * @brief List the networks the board can see, numbered, and keep their names
 *        so the answer can be a number. Blocks about 3 s (the radio listens on
 *        every channel); HDLCGW's WIFI SCAN does the same from the console.
 *        Only called while no network is stored, so the WiFi task is not
 *        using the radio.
 */
/** @brief A signal strength in words, for people: dBm means nothing to most. */
static const char *signal_words(int32_t rssi)
{
    if (rssi >= -60)
    {
        return "strong";
    }
    if (rssi >= -75)
    {
        return "good";
    }
    return "weak";
}

static void scan_networks(void)
{
    char text[96];
    int16_t n;

    S->found = 0;
    S->ops->print("Looking for networks (a few seconds)...\r\n\r\n");
    n = scan_wait(S->ops->print);
    if (n < 0)
    {
        return;
    }
    if (n == 0)
    {
        S->ops->print("No networks found. This board sees 2.4 GHz networks only, not 5 GHz.\r\n");
        WiFi.scanDelete();
        return;
    }
    S->ops->print("   #  Network                           Signal\r\n");
    S->ops->print("  --  --------------------------------  -------\r\n");
    for (int16_t i = 0; i < n && S->found < SCAN_MAX; i++)
    {
        String name = WiFi.SSID((uint8_t)i);
        if (name.length() == 0u || name.length() > BOARD_SSID_SIZE - 1u)
        {
            continue;   /* a hidden network has no name to pick */
        }
        memcpy(S->found_ssid[S->found], name.c_str(), name.length() + 1u);
        S->found++;
        (void)snprintf(text, sizeof text, "  %2d  %-32s  %s%s\r\n", S->found, name.c_str(),
                       signal_words(WiFi.RSSI((uint8_t)i)),
                       (WiFi.encryptionType((uint8_t)i) == WIFI_AUTH_OPEN) ? "  (open)" : "");
        S->ops->print(text);
    }
    WiFi.scanDelete();
}

/** @brief Ask for the node number when this firmware has one and it is missing; else end. */
static bool ask_node_or_end(void)
{
    if (S->ops->node != NULL && S->ops->node() == 0u)
    {
        S->ask = ASK_NODE;
        S->ops->print("This board has no node number, so the XMSG link cannot start.\r\n");
        S->ops->print(ASK_NODE_TEXT);
        return true;
    }
    S->ask = ASK_NONE;
    return false;
}

bool board_ask_start(const board_ask_ops *ops)
{
    char ssid[BOARD_SSID_SIZE];
    char pass[BOARD_PASS_SIZE];
    int stored;

    if (S == NULL)
    {
        return false;
    }
    S->ops = ops;
    S->ask = ASK_NONE;
    if (ops == NULL || ops->print == NULL)
    {
        return false;
    }
    stored = board_wifi(ssid, pass);
    memset(pass, 0, sizeof pass);
    if (stored != 0 && !board_no_wifi() && ops->set_ssid != NULL && ops->set_pass != NULL)
    {
        S->ask = ASK_SSID;
        ops->print("No WiFi network is stored.\r\n");
        scan_networks();
        ops->print(ASK_SSID_TEXT);
        return true;
    }
    return ask_node_or_end();
}

bool board_ask_wifi(const board_ask_ops *ops)
{
    if (S == NULL || ops == NULL || ops->print == NULL || ops->set_ssid == NULL
        || ops->set_pass == NULL)
    {
        return false;
    }
    S->ops = ops;
    S->ask = ASK_SSID;
    S->setup = true;
    ops->print("\r\n=== WiFi setup ===\r\n\r\n");
    scan_networks();
    ops->print(ASK_SSID_TEXT);
    return true;
}

/* The flash mode the chip starts in: byte 2 (spi_mode, esp_image_spi_mode_t:
 * QIO, QOUT, DIO, DOUT, FAST_READ, SLOW_READ) of the bootloader's image header
 * at CONFIG_BOOTLOADER_OFFSET_IN_FLASH (esp_app_format.h, ESP-IDF in core
 * 3.3.12). Not ESP.getFlashChipMode(): in core 3.3.12 it tests the ESP32's
 * SPI register bits on every chip, and on the S2 it answered "slow read" for a
 * build made as DIO (boards.txt lolin_s2_mini.build.flash_mode=dio), measured
 * on the bench S2 on 2026-11-23. Returns 0..5, or -1 when it cannot be read. */
static int flash_boot_mode(void)
{
    uint8_t head[4] = { 0 };

    if (esp_flash_read(NULL, head, CONFIG_BOOTLOADER_OFFSET_IN_FLASH, sizeof head) != ESP_OK
        || head[0] != ESP_IMAGE_HEADER_MAGIC || head[2] > 5u)
    {
        return -1;
    }
    return (int)head[2];
}

/* What tells one S2 from another (the wafer version is "rev" already), for
 * defect B1 (WiFi transmit breaks USB on some boards, 2026-11-14..15): eFuse fields (names from esp_efuse_table.h for
 * the ESP32-S2, ESP-IDF in core 3.3.12) and the flash chip's JEDEC ID, which
 * names the flash maker in its top byte. Numbers only: what each value means
 * is in Espressif's ESP32-S2 datasheet and TRM, not checked here. Added
 * 2026-11-23 so good and failing boards can be compared (Ronny). */
typedef struct
{
    unsigned pkg;
    unsigned blk_major;
    unsigned blk_minor;
    unsigned emb_flash;
    unsigned emb_psram;
    unsigned dis_usb;
    unsigned dis_usb_dl;
    unsigned usb_exchg;
    unsigned usb_ext_phy;
    unsigned vdd_force;
    unsigned vdd_tieh;
    unsigned vdd_xpd;
    uint32_t flash_id;
    char uid[33];   /* OPTIONAL_UNIQUE_ID, 128 bits as 32 hex digits */
} chip_ids;

#if CONFIG_IDF_TARGET_ESP32S2
/* One eFuse field of up to 32 bits; 0 when it cannot be read. Only the S2's fields are
 * read with it (read_chip_ids), so on another chip it would be an unused function. */
static unsigned efuse_bits(const esp_efuse_desc_t *field[])
{
    uint32_t v = 0;
    size_t bits = (size_t)esp_efuse_get_field_size(field);

    if (bits == 0u || bits > 32u || esp_efuse_read_field_blob(field, &v, bits) != ESP_OK)
    {
        return 0u;
    }
    return (unsigned)v;
}
#endif

static void read_chip_ids(chip_ids *ids)
{
    uint8_t uid[16] = { 0 };

    memset(ids, 0, sizeof *ids);
#if CONFIG_IDF_TARGET_ESP32S2
    ids->pkg = efuse_bits(ESP_EFUSE_PKG_VERSION);
    ids->blk_major = efuse_bits(ESP_EFUSE_BLK_VERSION_MAJOR);
    ids->blk_minor = efuse_bits(ESP_EFUSE_BLK_VERSION_MINOR);
    ids->emb_flash = efuse_bits(ESP_EFUSE_FLASH_VERSION);
    ids->emb_psram = efuse_bits(ESP_EFUSE_PSRAM_VERSION);
    ids->dis_usb = efuse_bits(ESP_EFUSE_DIS_USB);
    ids->dis_usb_dl = efuse_bits(ESP_EFUSE_DIS_USB_DOWNLOAD_MODE);
    ids->usb_exchg = efuse_bits(ESP_EFUSE_USB_EXCHG_PINS);
    ids->usb_ext_phy = efuse_bits(ESP_EFUSE_USB_EXT_PHY_ENABLE);
    ids->vdd_force = efuse_bits(ESP_EFUSE_VDD_SPI_FORCE);
    ids->vdd_tieh = efuse_bits(ESP_EFUSE_VDD_SPI_TIEH);
    ids->vdd_xpd = efuse_bits(ESP_EFUSE_VDD_SPI_XPD);
    (void)esp_efuse_read_field_blob(ESP_EFUSE_OPTIONAL_UNIQUE_ID, uid, 128);
#endif
    for (size_t i = 0; i < sizeof uid; i++)
    {
        (void)snprintf(&ids->uid[2u * i], 3, "%02X", uid[i]);
    }
    if (esp_flash_read_id(NULL, &ids->flash_id) != ESP_OK)
    {
        ids->flash_id = 0;
    }
}

unsigned board_dma_least(void)
{
    return (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_DMA);
}

void board_wifi_protocol(void)
{
    /* The result is not checked on purpose: on failure the station joins with
     * the driver's default b/g/n and B1 can come back; esp_wifi_set_protocol
     * only fails when WiFi is not started, which WiFi.mode() just did. */
    (void)esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B);
}

void board_print_hardware(void (*print)(const char *text))
{
    /* FlashMode_t order, Esp.h (core 3.3.12). */
    static const char *const MODE[] = { "QIO", "QOUT", "DIO", "DOUT", "fast read", "slow read" };
    char text[200];
    esp_chip_info_t chip;
    uint32_t phys = 0;
    unsigned mode;

    if (print == NULL)
    {
        return;
    }
    esp_chip_info(&chip);
    (void)snprintf(text, sizeof text, "CPU: %s rev %u.%u, %u core%s, %u MHz;%s%s%s%s\r\n",
                   ESP.getChipModel(), (unsigned)(chip.revision / 100u), (unsigned)(chip.revision % 100u),
                   (unsigned)chip.cores, (chip.cores == 1u) ? "" : "s", (unsigned)ESP.getCpuFreqMHz(),
                   ((chip.features & CHIP_FEATURE_WIFI_BGN) != 0u) ? " WiFi" : "",
                   ((chip.features & CHIP_FEATURE_BT) != 0u) ? " BT" : "",
                   ((chip.features & CHIP_FEATURE_BLE) != 0u) ? " BLE" : "",
                   ((chip.features & CHIP_FEATURE_EMB_PSRAM) != 0u) ? " PSRAM-in-chip" : "");
    print(text);

    /* The physical size is read from the flash chip itself; the other is what
     * the image header says the build was made for. They differ when a board
     * carries more flash than the build uses. */
    if (esp_flash_get_physical_size(NULL, &phys) != ESP_OK)
    {
        phys = 0;
    }
    mode = (unsigned)flash_boot_mode();   /* -1 becomes a large number: "unknown mode" */
    (void)snprintf(text, sizeof text, "Flash: %lu bytes on the chip, image built for %lu, %lu MHz, %s\r\n",
                   (unsigned long)phys, (unsigned long)ESP.getFlashChipSize(),
                   (unsigned long)(ESP.getFlashChipSpeed() / 1000000u),
                   (mode < sizeof MODE / sizeof MODE[0]) ? MODE[mode] : "unknown mode");
    print(text);

    board_print_memory(print);

    chip_ids ids;
    read_chip_ids(&ids);
    (void)snprintf(text, sizeof text,
                   "Chip IDs: package %u, eFuse block %u.%u, built-in flash %u, built-in PSRAM %u, "
                   "unique ID %s\r\n",
                   ids.pkg, ids.blk_major, ids.blk_minor, ids.emb_flash,
                   ids.emb_psram, ids.uid);
    print(text);
    (void)snprintf(text, sizeof text,
                   "Flash chip ID: %06lX (maker %02lX); USB eFuses: off %u, download off %u, pins swapped %u, "
                   "external PHY %u; VDD_SPI force %u, tieh %u, xpd %u\r\n",
                   (unsigned long)ids.flash_id, (unsigned long)(ids.flash_id >> 16), ids.dis_usb,
                   ids.dis_usb_dl, ids.usb_exchg, ids.usb_ext_phy, ids.vdd_force, ids.vdd_tieh, ids.vdd_xpd);
    print(text);
}

void board_print_memory(void (*print)(const char *text))
{
    char text[200];

    if (print == NULL)
    {
        return;
    }
    (void)snprintf(text, sizeof text, "Internal RAM: %u free (least %u), largest block %u, heap size %u\r\n",
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                   (unsigned)ESP.getHeapSize());
    print(text);

    /* defect B2: 1281 bytes of static internal RAM stopped WiFi sending while
     * the internal free total stayed the same. These split internal RAM by
     * kind, to see which one the WiFi driver runs short of. DMA = memory the
     * chip's transfer hardware (the radio among it) can reach. */
    (void)snprintf(text, sizeof text,
                   "Internal RAM by kind: DMA %u free (least %u), largest block %u; "
                   "8-bit %u free (least %u); 32-bit-only %u free\r\n",
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_DMA),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                   (unsigned)(heap_caps_get_free_size(MALLOC_CAP_32BIT | MALLOC_CAP_INTERNAL)
                              - heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
    print(text);
    (void)snprintf(text, sizeof text, "DMA margin %u: %s\r\n", BOARD_DMA_MARGIN,
                   (board_dma_least() < BOARD_DMA_MARGIN)
                       ? "BELOW it since start - WiFi sending can stop (docs/MEMORY-MAP.md)"
                       : "kept since start");
    print(text);

    (void)snprintf(text, sizeof text, "PSRAM: %u bytes, %u free, largest block %u\r\n",
                   (unsigned)ESP.getPsramSize(), (unsigned)ESP.getFreePsram(),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    print(text);
}

int board_hello_hardware(char *out, size_t size)
{
    esp_chip_info_t chip;
    uint32_t phys = 0;
    int n;

    if (out == NULL || size == 0u)
    {
        return 0;
    }
    esp_chip_info(&chip);
    if (esp_flash_get_physical_size(NULL, &phys) != ESP_OK)
    {
        phys = 0;
    }
    /* serial: the factory MAC from eFuse (esp_efuse_mac_get_default, the call
     * EspClass::getEfuseMac makes in core 3.3.12). The ESP32-S2 has no other
     * serial number; the factory MAC is unique per chip. */
    uint8_t mac[6] = { 0 };
    (void)esp_efuse_mac_get_default(mac);
    /* FlashMode_t order, Esp.h (core 3.3.12). */
    static const char *const MODE[] = { "qio", "qout", "dio", "dout", "fastread", "slowread" };
    unsigned mode = (unsigned)flash_boot_mode();   /* -1 becomes a large number: "unknown" */
    n = snprintf(out, size,
                 "rev=%u.%u\nserial=%02X%02X%02X%02X%02X%02X\ncores=%u\nmhz=%u\n"
                 "flash=%lu\nflashimage=%lu\nflashmhz=%lu\nflashmode=%s\n"
                 "ram=%u\nramfree=%u\nramleast=%u\nramblock=%u\n"
                 "psram=%u\npsramfree=%u\npsramblock=%u\n",
                 (unsigned)(chip.revision / 100u), (unsigned)(chip.revision % 100u),
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                 (unsigned)chip.cores, (unsigned)ESP.getCpuFreqMHz(),
                 (unsigned long)phys, (unsigned long)ESP.getFlashChipSize(),
                 (unsigned long)(ESP.getFlashChipSpeed() / 1000000u),
                 (mode < sizeof MODE / sizeof MODE[0]) ? MODE[mode] : "unknown",
                 (unsigned)ESP.getHeapSize(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                 (unsigned)ESP.getPsramSize(), (unsigned)ESP.getFreePsram(),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    if (n < 0)
    {
        out[0] = '\0';
        return 0;
    }
    if (n >= (int)size)
    {
        return (int)size - 1;
    }
    /* The chip IDs (read_chip_ids): usbfuse is four digits, USB off, USB
     * download off, pins swapped, external PHY; vddspi three, force, tieh, xpd. */
    chip_ids ids;
    read_chip_ids(&ids);
    int m = snprintf(&out[n], size - (size_t)n,
                     "pkg=%u\nblkver=%u.%u\nembflash=%u\nembpsram=%u\nuid=%s\nflashid=%06lX\n"
                     "usbfuse=%u%u%u%u\nvddspi=%u%u%u\n",
                     ids.pkg, ids.blk_major, ids.blk_minor, ids.emb_flash, ids.emb_psram, ids.uid,
                     (unsigned long)ids.flash_id, ids.dis_usb, ids.dis_usb_dl, ids.usb_exchg,
                     ids.usb_ext_phy, ids.vdd_force, ids.vdd_tieh, ids.vdd_xpd);
    if (m < 0)
    {
        out[n] = '\0';
        return n;
    }
    n += m;
    return (n >= (int)size) ? (int)size - 1 : n;
}

void board_print_time(void (*print)(const char *text))
{
    char text[160];
    char tz[BOARD_TZ_SIZE];
    char when[40];
    time_t t = time(NULL);

    if (print == NULL)
    {
        return;
    }
    board_timezone(tz, sizeof tz);
    if (t > (time_t)1704067200)   /* 2024-01-01 00:00:00 UTC: the clock was set by NTP */
    {
        struct tm tmv;
        localtime_r(&t, &tmv);
        (void)strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &tmv);
    }
    else
    {
        (void)snprintf(when, sizeof when, "not set (no time from NTP yet)");
    }
    (void)snprintf(text, sizeof text, "Time: %s, TZ %s\r\n", when, tz);
    print(text);
}

void board_print_restart(void (*print)(const char *text))
{
    /* esp_reset_reason_t, esp_system.h (ESP-IDF in core 3.3.12), in order. */
    static const char *const WHY[] = {
        "unknown",
        "power on",
        "reset pin",
        "restart by the firmware (RESET, FIRMWARE SWITCH, a flash)",
        "CRASH (exception or panic)",
        "interrupt watchdog (a task blocked interrupts too long)",
        "task watchdog (a task hung)",
        "other watchdog",
        "deep sleep",
        "brownout (the supply voltage dropped)",
        "SDIO",
        "USB",
        "JTAG",
        "eFuse error",
        "power glitch",
        "CPU lock up",
    };
    char text[160];
    esp_reset_reason_t r = esp_reset_reason();
    uint32_t s = (uint32_t)(esp_timer_get_time() / 1000000LL);
    const char *why = ((unsigned)r < sizeof WHY / sizeof WHY[0]) ? WHY[r] : "not known to this firmware";

    if (print == NULL)
    {
        return;
    }
    (void)snprintf(text, sizeof text, "Last start: %s (code %d); running %luh %02lum %02lus\r\n",
                   why, (int)r, (unsigned long)(s / 3600u), (unsigned long)((s / 60u) % 60u),
                   (unsigned long)(s % 60u));
    print(text);

    /* The chip's own reset cause. esp_reset_reason() folds several hardware
     * watchdogs into one "other watchdog"; this says which one. Numbers and
     * names: RESET_REASON in esp_rom/esp32s2/include/esp32s2/rom/rtc.h
     * (ESP-IDF in core 3.3.12). Added 2026-11-14 to find defect B1. */
    {
        unsigned raw = (unsigned)esp_rom_get_reset_reason(0);
        const char *name;
        switch (raw)
        {
        case 1:  name = "power on"; break;
        case 3:  name = "software reset of the digital core"; break;
        case 5:  name = "deep sleep"; break;
        case 7:  name = "timer group 0 watchdog, digital core"; break;
        case 8:  name = "timer group 1 watchdog, digital core"; break;
        case 9:  name = "RTC watchdog, digital core"; break;
        case 10: name = "intrusion"; break;
        case 11: name = "timer group 0 watchdog, CPU"; break;
        case 12: name = "software reset of the CPU"; break;
        case 13: name = "RTC watchdog, CPU"; break;
        case 15: name = "supply voltage not stable (brownout)"; break;
        case 16: name = "RTC watchdog, whole chip"; break;
        case 17: name = "timer group 1 watchdog, CPU"; break;
        case 18: name = "super watchdog, whole chip"; break;
        case 19: name = "clock glitch, whole chip"; break;
        case 20: name = "eFuse error"; break;
        default: name = "not listed"; break;
        }
        (void)snprintf(text, sizeof text, "Chip reset cause: %u, %s\r\n", raw, name);
        print(text);
    }
}

bool board_ask_active(void)
{
    return S != NULL && S->ask != ASK_NONE;
}

bool board_ask_hidden(void)
{
    return S != NULL && S->ask == ASK_PASS;
}

void board_ask_answer(const char *typed)
{
    char text[96];
    char trimmed[BOARD_PASS_SIZE + 1u];
    const char *line = typed;
    uint16_t node = 0;
    size_t len = strlen(typed);

    /* Spaces at the ends of a network name or a number are typing slips; a
     * password is kept exactly as typed (a space can be part of it). */
    if (S != NULL && S->ask != ASK_PASS)
    {
        int n = board_trim_ssid(typed, trimmed, sizeof trimmed);
        line = (n < 0) ? "" : trimmed;
        len = (n < 0) ? 0u : (size_t)n;
        if (n < 0 && typed[0] != '\0')
        {
            size_t k = 0;
            while (typed[k] == ' ' || typed[k] == '\t')
            {
                k++;
            }
            if (typed[k] != '\0')
            {
                line = typed;   /* too long: let the length check below say so */
                len = strlen(typed);
            }
        }
    }

    if (S == NULL)
    {
        return;
    }
    switch (S->ask)
    {
    case ASK_SSID:
        if (len == 0u)
        {
            S->ops->print(S->setup ? "WiFi setup left; nothing was changed.\r\n\r\n"
                                   : "Skipped; asked again next time. WIFI SETUP asks now.\r\n");
            S->setup = false;
            (void)ask_node_or_end();
            return;
        }
        if (strcasecmp(line, "NONE") == 0)
        {
            set_no_wifi(true);
            S->ops->print("No WiFi; not asked again. WIFI SETUP sets a network later.\r\n");
            S->setup = false;
            (void)ask_node_or_end();
            return;
        }
        if (strcasecmp(line, "SCAN") == 0)
        {
            scan_networks();
            S->ops->print(ASK_SSID_TEXT);
            return;
        }
        if (board_parse_node(line, &node) == 0)
        {
            /* A number always means a line of the list. (A network whose name
             * is all digits is picked by its number, not by typing it.) */
            if (node > (uint16_t)S->found)
            {
                (void)snprintf(text, sizeof text, "There is no number %u in the list.\r\n",
                               (unsigned)node);
                S->ops->print(text);
                S->ops->print(ASK_SSID_TEXT);
                return;
            }
            memcpy(S->new_ssid, S->found_ssid[node - 1u], BOARD_SSID_SIZE);
        }
        else if (len > BOARD_SSID_SIZE - 1u)
        {
            S->ops->print("At most 32 characters.\r\n");
            S->ops->print(ASK_SSID_TEXT);
            return;
        }
        else
        {
            bool seen = false;
            memcpy(S->new_ssid, line, len + 1u);
            for (int i = 0; i < S->found; i++)
            {
                if (strcmp(S->found_ssid[i], line) == 0)
                {
                    seen = true;
                    break;
                }
            }
            if (!seen)
            {
                S->ops->print("Note: that name was not in the list (hidden network, or a typing\r\n"
                              "mistake? Capitals count).\r\n");
            }
        }
        (void)snprintf(text, sizeof text, "\r\nNetwork: \"%s\"\r\n", S->new_ssid);
        S->ops->print(text);
        S->ask = ASK_PASS;
        S->ops->print(ASK_PASS_TEXT);
        return;
    case ASK_PASS:
        if (len > BOARD_PASS_SIZE - 1u)
        {
            S->ops->print("At most 64 characters.\r\n");
            S->ops->print(ASK_PASS_TEXT);
            return;
        }
        if (S->ops->set_ssid(S->new_ssid) != 0 || S->ops->set_pass(line) != 0)
        {
            S->ops->print("Could not store the network.\r\n");
        }
        else
        {
            (void)snprintf(text, sizeof text,
                           "\r\nSaved. Joining \"%s\" now; the LED stays on once joined.\r\n\r\n",
                           S->new_ssid);
            S->ops->print(text);
            if (S->ops->wifi_join != NULL)
            {
                S->ops->wifi_join();
            }
        }
        memset(S->new_ssid, 0, sizeof S->new_ssid);
        S->setup = false;
        (void)ask_node_or_end();
        return;
    case ASK_NODE:
        if (len == 0u)
        {
            S->ops->print("Skipped; NODE <n> sets it later.\r\n");
            S->ask = ASK_NONE;
            return;
        }
        if (board_parse_node(line, &node) != 0)
        {
            S->ops->print("A number from 1 to 65535.\r\n");
            S->ops->print(ASK_NODE_TEXT);
            return;
        }
        if (S->ops->set_node(node) != 0)
        {
            S->ops->print("Could not store the node number.\r\n");
        }
        else
        {
            (void)snprintf(text, sizeof text,
                           "Node number %u stored. RESET starts the link with it.\r\n",
                           (unsigned)node);
            S->ops->print(text);
        }
        S->ask = ASK_NONE;
        return;
    case ASK_NONE:
    default:
        return;
    }
}

bool board_wifi_scan(void (*print)(const char *text), void (*waiting)(void))
{
    char text[96];
    int16_t n;

    if (print == NULL)
    {
        return false;
    }
    print("Looking for networks (a few seconds)...\r\n");
    if (waiting != NULL)
    {
        waiting();
    }
    n = scan_wait(print);
    if (n < 0)
    {
        return false;   /* scan_wait said why */
    }
    if (n == 0)
    {
        print("No networks found: none in range, or the router is on 5 GHz only\r\n"
              "(this board has 2.4 GHz only).\r\n");
        WiFi.scanDelete();
        return true;   /* the scan ran; that it found nothing is its answer */
    }
    for (int16_t i = 0; i < n; i++)
    {
        (void)snprintf(text, sizeof text, "  %-32s ch %2d  %4d dBm  %s\r\n",
                       WiFi.SSID((uint8_t)i).c_str(), (int)WiFi.channel((uint8_t)i),
                       (int)WiFi.RSSI((uint8_t)i),
                       (WiFi.encryptionType((uint8_t)i) == WIFI_AUTH_OPEN) ? "open" : "secured");
        print(text);
    }
    WiFi.scanDelete();
    return true;
}

void board_wifi_show(void (*print)(const char *text))
{
    char ssid[BOARD_SSID_SIZE];
    char pass[BOARD_PASS_SIZE];
    char text[BOARD_SSID_SIZE + BOARD_PASS_SIZE + 48];

    if (print == NULL)
    {
        return;
    }
    if (board_wifi(ssid, pass) < 0)
    {
        print("No WiFi network stored.\r\n");
        return;
    }
    (void)snprintf(text, sizeof text, "Network: %s\r\nPassword: %s\r\n", ssid,
                   (pass[0] != '\0') ? pass : "(none: open network)");
    print(text);
    memset(pass, 0, sizeof pass);
    memset(text, 0, sizeof text);
}

size_t board_hello_text(const char *build, unsigned maxframe, const char *caps, char *text,
                       size_t cap)
{
    size_t n = 0;
    int hw;

    n = control_frame_line(text, cap, n, "name", board_firmware_name(board_me()));
    n = control_frame_line(text, cap, n, "version", board_version());
    n = control_frame_line(text, cap, n, "build", build);
    n = control_frame_line_int(text, cap, n, "maxframe", (long)maxframe);
    n = control_frame_line(text, cap, n, "caps", caps);
    n = control_frame_line(text, cap, n, "chip", ESP.getChipModel());
    /* The board the firmware was BUILT for: both are LOLIN Mini boards, told apart by the
     * chip (board_chip() comes from the build's target). Until 0.3.5 this line said
     * "LOLIN S2 Mini" on an S3 too. */
    n = control_frame_line(text, cap, n, "board",
                           (strcmp(board_chip(), "esp32s3") == 0) ? "LOLIN S3 Mini" : "LOLIN S2 Mini");
    /* cores, mhz, flash, ram, ramfree, psram ...: the same keys as RC422Dev. They come as
     * finished lines, with an end mark that is not part of the text. */
    if (n < cap)
    {
        hw = board_hello_hardware(&text[n], cap - n);
        n += (hw > 0) ? (size_t)hw : 0u;
    }
    return n;
}
