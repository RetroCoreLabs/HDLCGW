/**************************************************************************
** BOARD - what both firmwares on one HDLC-ESP32-S2 board share           **
**                                                                       **
** One board holds two firmwares (Ronny, 2026-11-12):                    **
**                                                                       **
**   slot 1  partition app0, flash 0x10000    HDLCGW (frames over USB,   **
**                                            WiFi and TCP)              **
**   slot 2  partition app1, flash 0x1F0000   XMSGGW (XMSG node, telnet, **
**                                            FTP)                       **
**                                                                       **
** Which one starts is kept in the otadata partition (0xe000). This      **
** module:                                                               **
**                                                                       **
**  - switches to the other firmware (FIRMWARE SWITCH, or the button on  **
**    GPIO5 held while the board starts);                                **
**  - lets the bootloader go back to the old firmware when the new one   **
**    restarts before it has run BOARD_TRIAL_MS (rollback);              **
**  - lights the firmware's own LED: GPIO3 green = HDLCGW, GPIO1 red =   **
**    XMSGGW. It blinks during the trial and is steady after it;         **
**  - keeps the settings both firmwares need in one NVS namespace,       **
**    "board": the WiFi network name and password, and the line rate.    **
**    Each firmware's own settings stay in its own namespace ("hdlcgw",  **
**    "xmsggw", "xmsgusr", "xmsgftp"), and a switch touches none of      **
**    them: both firmwares share the one nvs partition (0x9000).         **
**                                                                       **
** The same source is built into both sketches: each has a one-line      **
** board.cpp that includes ../common/board.cpp, because Arduino only     **
** compiles the files in the sketch folder.                              **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef ESP_PLATFORM
#include <sdkconfig.h> /* CONFIG_IDF_TARGET_*, before the rate limits below */
#endif
#include "cores.h"

/** Firmware select button: to GND, internal pull-up, so pressed reads low (kicad/README.md). */
#define BOARD_PIN_BUTTON 5

/** HDLCGW's LED, green, lit when high. */
#define BOARD_PIN_LED_HDLCGW 3

/** XMSGGW's LED, red, lit when high. */
#define BOARD_PIN_LED_XMSGGW 1

/** A firmware chosen by a switch must run this long before it is kept; a restart sooner
 *  sends the board back to the other one. */
#define BOARD_TRIAL_MS 10000u

/** Longest WiFi network name and password kept, NUL included (WiFi limits: 32 and 64). */
#define BOARD_SSID_SIZE 33
#define BOARD_PASS_SIZE 65

/** The two firmwares. The number is also the slot index: slot 1 is 0, slot 2 is 1. */
typedef enum
{
    BOARD_FW_HDLCGW = 0,
    BOARD_FW_XMSGGW = 1
} board_firmware;

/**
 * @brief First thing in setup(): LEDs, the button, the shared settings.
 *
 * Lights this firmware's LED and turns the other one off. When the button is
 * held, both LEDs light until it is let go and the board then restarts into
 * the other firmware (when that slot holds one). Records which firmware this
 * slot holds, for FIRMWARE. Copies the WiFi network and the line rate into
 * the shared namespace once, from the old per-firmware keys.
 *
 * @param[in] me       Which firmware this is.
 * @param[in] version  Its version text, e.g. "0.2.0".
 */
void board_start(board_firmware me, const char *version);

/**
 * @brief Call about once a second (loop()). Blinks the LED during the trial
 *        and keeps the firmware once it has run BOARD_TRIAL_MS.
 * @param[in] now_ms  millis().
 */
void board_tick(uint32_t now_ms);

/**
 * @brief FIRMWARE: what each slot holds, which one runs, and how to switch.
 * @param[out] out  Text, lines ended with CR LF.
 * @param[in]  cap  Size of out.
 */
void board_firmware_report(char *out, size_t cap);

/**
 * @brief FIRMWARE SWITCH: make the other slot start next. The caller then
 *        restarts the board (ESP.restart()) after its reply has gone out.
 * @param[out] out  One line saying what happens, or why not, CR LF ended.
 * @param[in]  cap  Size of out.
 * @return 0 when the other firmware starts after the restart, -1 when not
 *         (no firmware in that slot, or the boot choice could not be written).
 */
int board_firmware_switch(char *out, size_t cap);

/** @brief Which firmware this is (board_start()'s; HDLCGW before that). */
board_firmware board_me(void);

/** @brief This firmware's version text (board_start()'s); "" before that. */
const char *board_version(void);

/** @brief A firmware's name, "HDLCGW" or "XMSGGW". */
const char *board_firmware_name(board_firmware fw);

/** @brief The chip this build is for, as the release file names spell it: "esp32s2" or
 *         "esp32s3". */
const char *board_chip(void);

/**
 * @brief Writing a new firmware into the OTHER slot (UPDATE, update.h). A running firmware
 *        cannot write over itself, and the board has no third slot, so the other slot is the
 *        only one there is to write. Nothing here chooses what starts next: FIRMWARE SWITCH
 *        does that, with its trial period.
 * @return Bytes the other slot has room for; 0 when there is no other slot.
 */
uint32_t board_update_room(void);

/**
 * @brief Open the other slot for a firmware of `size` bytes. The slot's old content is gone
 *        from here on.
 * @param[in]  size  Bytes that will be written.
 * @param[out] why   On failure, why, as a part of a sentence (no full stop).
 * @return 0 open; -1 not (no other slot, the file does not fit, this firmware still on
 *         trial, or the chip said no).
 */
int board_update_begin(uint32_t size, char *why, size_t cap);

/**
 * @brief Write the next bytes of the firmware.
 * @return 0 written; -1 not (`why` says).
 */
int board_update_write(const uint8_t *data, size_t len, char *why, size_t cap);

/**
 * @brief Close the write: the chip reads the image back and checks it (for this chip, whole,
 *        its own SHA-256). When it is good, FIRMWARE names the slot `name`.
 * @param[in]  name  What was written, "XMSGGW 0.4.0".
 * @param[out] why   On failure, why.
 * @return 0 the slot holds a firmware that can be started; -1 not, and the slot is empty.
 */
int board_update_end(const char *name, char *why, size_t cap);

/** @brief Give up an open write. The slot is left empty. */
void board_update_abort(void);

/**
 * How long the chip library's flash calls of the last firmware write took. While the flash
 * is erased or written the chip runs nothing that lives in flash, and the task that empties
 * the line receiver was seen held up (BUGS.md B8): these numbers say which call is how long.
 */
typedef struct
{
    uint32_t erase_ms;          /**< board_update_begin(): opening the slot (it is erased piece by piece as it is written) */
    uint32_t writes;            /**< board_update_write() calls */
    uint32_t write_longest_us;  /**< the longest single one */
    uint32_t write_total_ms;    /**< all of them together */
    uint32_t check_ms;          /**< board_update_end(): the image is read back and checked */
} board_update_times;

/**
 * @brief The flash times of the last firmware write (from its board_update_begin() on).
 * @param[out] out  The times; all 0 when nothing was written since the start.
 */
void board_update_get_times(board_update_times *out);

/**
 * @brief The WiFi network both firmwares join.
 * @param[out] ssid  BOARD_SSID_SIZE bytes; "" when none is stored.
 * @param[out] pass  BOARD_PASS_SIZE bytes; "" for an open network. Never print it.
 * @return 0 when a network is stored, -1 when none.
 */
int board_wifi(char *ssid, char *pass);

/**
 * @brief Store the WiFi network name.
 * @param[in] ssid  1 to 32 characters.
 * @return 0, or -1 on a bad length or a failed write.
 */
int board_set_wifi_ssid(const char *ssid);

/**
 * @brief Store the WiFi password.
 * @param[in] pass  At most 64 characters; "" for an open network.
 * @return 0, or -1 on a bad length or a failed write.
 */
int board_set_wifi_pass(const char *pass);

/**
 * @brief Whether the admin answered NONE to the WiFi question: this board is
 *        meant to run without WiFi, so the console does not ask again. Cleared
 *        by board_set_wifi_ssid() and board_clear_wifi().
 */
bool board_no_wifi(void);

/**
 * @brief WIFI SCAN in both firmwares: list the networks the board can see.
 *        Blocks about 3 s (the radio listens on every channel; 2.4 GHz only).
 *        Turns the radio on as a station first when it is off.
 * @param[in] print    Prints text on the console, as typed.
 * @param[in] waiting  Called once, after "Looking for networks ..." is printed and before the
 *                     seconds of listening: the caller sends that line to whoever asked
 *                     (console_out_reply_push), so a program sees the answer has begun.
 *                     NULL when there is nothing to do.
 * @return true when the scan ran (also when it found no network); false when it could not
 *         be done (the radio would not start, or the scan stopped), which the text says.
 */
bool board_wifi_scan(void (*print)(const char *text), void (*waiting)(void));

/**
 * @brief WIFI SHOW in both firmwares: the stored network name AND password.
 *        Ronny, 2026-11-12: shown on the USB console only. Both firmwares run
 *        WIFI commands only from the USB console; never call this from telnet.
 * @param[in] print  Prints text on the console, as typed.
 */
void board_wifi_show(void (*print)(const char *text));

/** @brief Forget the WiFi network name and password (and a NONE answer). @return 0 or -1. */
int board_clear_wifi(void);

/* Line rate limits and start rate. The S3's SPI master cannot make a clock below 78125 Hz (its
 * divider is capped at 16 x 64 from 80 MHz: spi_ll_master_cal_clock in the SDK, MEASURED 2026-12-20
 * as about 74 kbit/s whatever BAUD said, BUGS.md B7), so the S3 refuses lower rates and starts at
 * the design rate. The S2 has no such limit. */
#if defined(CONFIG_IDF_TARGET_ESP32S3)
#define BOARD_RATE_MIN     78125u
#define BOARD_RATE_DEFAULT 307200u
#else
#define BOARD_RATE_MIN     9600u
#define BOARD_RATE_DEFAULT 38400u
#endif
#define BOARD_RATE_MAX 983000u

/**
 * @brief The rate the line starts at: the stored rate when it is within the limits of this
 *        chip, else BOARD_RATE_DEFAULT (a rate stored by an older build, or on another chip, that
 *        this chip cannot make is not used).
 * @return Bit/s.
 */
uint32_t board_rate_start(void);

/**
 * @brief The line bit rate both firmwares start with.
 * @return Bit/s, or 0 when none is stored (the firmware keeps its default).
 */
uint32_t board_rate(void);

/**
 * @brief Store the line bit rate.
 * @param[in] rate  Bit/s.
 * @return 0 or -1.
 */
int board_set_rate(uint32_t rate);

/**
 * @brief The stored core setting (cores.h): where the tasks are made on a chip with two cores.
 *        Read once; the tasks are made with the value that was read, so a change (below) takes
 *        effect after RESET.
 * @return CORES_FLOAT, CORES_LINE1 or CORES_LINE0; BOARD_CORES_DEFAULT when none is stored.
 */
int board_cores(void);

/** @brief The setting the tasks were made with in this run (board_cores() at the first task). */
int board_cores_active(void);

/**
 * @brief Store the core setting.
 * @param[in] mode  CORES_FLOAT, CORES_LINE1, CORES_LINE0, or -1 to go back to the default.
 * @return 0, or -1 for a bad value or when it could not be stored.
 */
int board_set_cores(int mode);

/**
 * @brief Make a task on the core the setting gives its role (cores.h). Use this in place of
 *        xTaskCreate in both firmwares.
 * @return pdPASS or pdFAIL, as xTaskCreate.
 */
int board_task_create(void (*fn)(void *), const char *name, uint32_t stack, void *arg,
                      unsigned prio, int role);

/**
 * @brief Restart the chip into the ROM download mode, as if RST were pressed
 *        with 0 held, so a new firmware can be written over USB with no button
 *        (Ronny, 2026-12-17). Does not return. The board then shows as
 *        303A:0002; after the write it needs RST (or a power cycle) to run.
 *        Callers say goodbye to their users first.
 */
void board_restart_into_download(void);

/** @brief Default time zone: Norway, CET with summer time (POSIX TZ string). */
#define BOARD_TZ_DEFAULT "CET-1CEST,M3.5.0,M10.5.0/3"
/** @brief Room for a stored time zone, with the end character. */
#define BOARD_TZ_SIZE 64u

/**
 * @brief The time zone both firmwares use for the date and time they show,
 *        a POSIX TZ string. Stored once, shared like the WiFi network and the
 *        line speed (Ronny, 2026-12-17); CET when none is stored.
 * @param[out] out  Receives the string, never empty.
 * @param[in]  cap  Size of out; BOARD_TZ_SIZE is enough.
 */
void board_timezone(char *out, size_t cap);

/**
 * @brief Store the time zone and use it now. NULL or "" goes back to the default.
 * @param[in] tz  POSIX TZ string, shorter than BOARD_TZ_SIZE.
 * @return 0, or -1 when it is too long or could not be stored.
 */
int board_set_timezone(const char *tz);

/** @brief Make the stored time zone the one the C library's local time uses. */
void board_apply_timezone(void);

/**
 * @brief Ask an NTP server for the time, once, with the stored time zone. Call
 *        it when WiFi has joined; the board has no clock of its own.
 */
void board_time_start(void);

/* ------------------------------------------------- missing settings
 *
 * Ronny, 2026-11-12: a setting the firmware needs and does not have is asked
 * for when an admin arrives, instead of waiting for someone to know the
 * command. On the USB text console (no login there: whoever holds the cable
 * is the admin) that is the WiFi network, in both firmwares, and the node
 * number, in XMSGGW (0 is not a node number). Each question can be skipped
 * with an empty line, and comes back the next time the console opens. The
 * XMSGGW telnet admin login asks for the node number itself (gw_console.cpp).
 */

/** What the firmware gives the questions: how to print, and where answers go. */
typedef struct
{
    /** Print text on the console, as typed (CR LF where wanted). */
    void (*print)(const char *text);
    /** Store the WiFi network name. @return 0 or -1. */
    int (*set_ssid)(const char *ssid);
    /** Store the WiFi password. @return 0 or -1. */
    int (*set_pass)(const char *pass);
    /** Join the stored network now. */
    void (*wifi_join)(void);
    /** The node number, 0 when none is stored. NULL: this firmware has none. */
    uint16_t (*node)(void);
    /** Store the node number (1..65535). @return 0 or -1. */
    int (*set_node)(uint16_t node);
} board_ask_ops;

/**
 * @brief The text console has just opened: ask for the first missing setting.
 * @param[in] ops  The firmware's hooks; kept, so it must stay valid (a static).
 * @return true when a question is now waiting for a line (do not print the prompt),
 *         false when nothing is missing.
 */
bool board_ask_start(const board_ask_ops *ops);

/** @brief Whether a question is waiting: the next line typed is its answer. */
bool board_ask_active(void);

/**
 * @brief WIFI SETUP: ask for the WiFi network now, stored one or not.
 *
 * Scans, lists the networks by number, asks for a number (or a name, SCAN,
 * NONE, or Enter to keep what is stored), then for the password. Answers come
 * through board_ask_answer() like the questions at console start
 * (Ronny, 2026-11-14: "a wifi command that can be executed at any time").
 *
 * @param[in] ops  The same callbacks as board_ask_start(); must stay valid.
 * @return true when the question is now open; false when ops is unusable.
 */
bool board_ask_wifi(const board_ask_ops *ops);

/**
 * @brief Print why the board last started (power on, crash, watchdog, ...) and
 *        how long it has run since. For INFO in both firmwares: a board that
 *        restarts by itself must say why (bench 2026-11-14).
 * @param[in] print  Where the line goes.
 */
void board_print_restart(void (*print)(const char *text));

/**
 * @brief Print the clock: the local date and time and the time zone, or "not set"
 *        when NTP has not answered yet (the board has no clock of its own). For
 *        INFO in both firmwares, so the NTP result can be read from the console.
 * @param[in] print  Where the line goes.
 */
void board_print_time(void (*print)(const char *text));

/**
 * @brief Limit the WiFi station to 802.11b. Call after WiFi.mode(WIFI_STA)
 *        and before WiFi.begin(), in both firmwares.
 *
 * BUGS.md B1: on ESP32-S2 v1.0 boards USB from the PC failed whenever the
 * radio sent at the g/n rates (2 of 2 runs), and never with 802.11b only
 * (4 of 4), full send power both times, 2026-11-23. Espressif PCN20230702
 * says v1.0 sends with more power at the fast g/n rates. Ronny chose 802.11b
 * on every board: up to 11 Mbit/s on the air, the gateway needs at most
 * half a megabit.
 */
void board_wifi_protocol(void);

/** DMA-capable internal RAM that must stay free under full traffic (Ronny,
 *  2026-11-23): the WiFi radio sends only from that kind of memory, and when
 *  it runs out sending stops (BUGS.md B2, docs/MEMORY-MAP.md). */
#define BOARD_DMA_MARGIN 4096u

/** Longest frame the gateways take, FCS included (Ronny, 2026-11-23: "Accept
 *  and say 4105", as the Pico). Buffers stay BYTE_FRAME_MAX (4112, libhdlc);
 *  the decoders and the line receive side refuse anything longer, count it as
 *  too long, and HELLO sends maxframe=4105. */
#define GW_FRAME_MAX 4105

/**
 * @brief Lowest free DMA-capable internal RAM since start, in bytes.
 * @return heap_caps_get_minimum_free_size(MALLOC_CAP_DMA).
 */
unsigned board_dma_least(void);

/**
 * @brief Print the hardware: chip model, revision, cores and radios, CPU clock,
 *        flash (physical size, size the image was built for, speed, mode),
 *        internal RAM and PSRAM. For INFO in both firmwares, so a board's
 *        fitness as a gateway is read from the board (Ronny, 2026-11-23, after
 *        testing plain ESP32 boards with no PSRAM).
 * @param[in] print  Where the lines go.
 */
void board_print_hardware(void (*print)(const char *text));

/**
 * @brief Print only the memory lines of board_print_hardware(): internal RAM
 *        (free, least ever free, largest block), RAM by kind, the DMA margin
 *        and PSRAM. Short enough to sit in a telnet INFO next to the restart
 *        reason, so a board reached over WiFi can be watched without the USB
 *        cable (Ronny, 2026-12-17).
 * @param[in] print  Where the lines go.
 */
void board_print_memory(void (*print)(const char *text));

/**
 * @brief The same hardware facts as HELLO key=value lines, each ending '\n':
 *        cores, mhz, flash (bytes on the chip), ram (internal heap size),
 *        ramfree, psram (bytes, 0 when none). Key names agreed with RC422Dev
 *        so the PC tool shows one table for every board.
 * @param[out] out   Buffer for the text, NUL terminated.
 * @param[in]  size  Size of out.
 * @return Length written (0 when out is NULL or size is 0), truncated to size - 1.
 */
int board_hello_hardware(char *out, size_t size);

/**
 * @brief The whole text of a HELLO_REPLY control frame, for both firmwares: name and version
 *        (from board_start()), build, maxframe, caps, chip, board, then the hardware facts
 *        (board_hello_hardware()). Lines "key=value\n", written with control_frame_line().
 * @param[in]  build     When the firmware was built, "Dec 24 2026 10:00:00".
 * @param[in]  maxframe  The longest frame the firmware takes, in bytes.
 * @param[in]  caps      What it can do, comma separated: "cmd,log,stat,event,clock,wifi,state".
 * @param[out] text      Receives the lines. Not zero-terminated.
 * @param[in]  cap       Room in text.
 * @return Bytes written.
 */
size_t board_hello_text(const char *build, unsigned maxframe, const char *caps, char *text,
                        size_t cap);

/** @brief Whether the waiting answer is a password: echo '*' instead of the letters. */
bool board_ask_hidden(void);

/**
 * @brief The line typed as the answer (may be empty: skip). Prints the next
 *        question, or the end of the questions.
 * @param[in] line  The line, without CR LF.
 */
void board_ask_answer(const char *line);

/**
 * @brief Copy a network name without the spaces and tabs at its two ends.
 *
 * A name typed with a space after it ("HackerCorp ") is a different network,
 * one that does not exist, and the board then tries to join it for ever
 * (bench 2026-11-14). Every place that stores a name goes through this.
 *
 * @param[in]  in   The name as typed.
 * @param[out] out  Receives the trimmed name, NUL terminated.
 * @param[in]  cap  Size of out; BOARD_SSID_SIZE.
 * @return Length of the trimmed name, or -1 when it is empty or longer than cap - 1.
 */
int board_trim_ssid(const char *in, char *out, size_t cap);

/**
 * @brief A whole line of digits as a node number.
 * @param[in]  text  The line.
 * @param[out] node  1..65535 when the answer is 0.
 * @return 0 for a good number, -1 for digits out of range (0 too), -2 when the
 *         line is not a number at all.
 */
int board_parse_node(const char *text, uint16_t *node);

#endif /* BOARD_H */
