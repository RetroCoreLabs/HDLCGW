/**************************************************************************
** COMMANDS - text commands of the debug console                         **
**                                                                       **
** This file holds HDLCGW's command TABLE and the handlers the rows name. **
** Finding a command, sub-commands, HELP, "?", shortened words and the   **
** "did you mean" answer are all done by the command engine in libxmsg   **
** (libxmsg/cli/cli.h), from the table alone. XMSGGW and the telnet      **
** console use the same engine. To add a command: write its handler and  **
** add one row to the table at the END of this file (it sits there so no **
** handler needs a declaration ahead of it).                             **
**                                                                       **
** Every handler has the engine's shape, (call, args). HDLCGW has one    **
** console, so the handlers write with console_out_* and leave the call  **
** unnamed and unused; only HELP and the BAUD explanation read it.       **
**                                                                       **
** The command set started as the one RC422Dev (the Pico version of this **
** gateway) has, so the same host software and the same habits work on   **
** both: HELP SEND BAUD LOOPBACK DUMP CLEAR . F TASK INFO STAT RESET     **
** INSPECT DECODE EXIT PACKETGEN. HDLC and ECHO became                   **
** DEBUG HDLC|ECHO ON|OFF (Ronny, 2026-11-12).                           **
**                                                                       **
** Two kinds of reader (Ronny, 2026-12-22):                              **
**   - a PERSON at the text console gets output made to be read: the     **
**     short view by default, more in the full view (ADVANCED ON).       **
**   - a PROGRAM that sends the line in a COMMAND control frame always   **
**     gets the long-standing text of STAT and INFO, whatever the view,  **
**     so the PC tool and scripts never break (wants_everything()).      **
** These texts are read by the PC tool and must stay word for word:      **
** "Baud rate set to", "Log level", and the WiFi:/TCP:/MIRROR: lines of  **
** wifi_task_print_status().                                             **
**                                                                       **
** Output goes through console_out (console_out.h), never to Serial      **
** directly: the same handler answers a person in the DEBUG console and  **
** a COMMAND control frame from the host program, and in the second case **
** the text has to travel inside REPLY frames.                           **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/
#include "commands.h"

#include <stdlib.h>
#include <string.h>

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/timers.h>

#include "libhdlc/byte_frame.h"
#include "../common/console_out.h"
#include "console_task.h"
#include "libhdlc/hdlc.h"
#include "libhdlc/esp32s2/spi_rx_task.h"
#include "libhdlc/esp32s2/spi_tx_task.h"
#include "../common/usb_tx_task.h"
#include "wifi_task.h"
#include "../common/board.h"
#include "libxmsg/cli/cli.h"
#include "../common/cli_view.h"
#include "../common/update.h"
#include "../common/host_lines.h"
#include "libhdlc/control_frame.h"

/* Transmit clock range, same limits as RC422Dev's setTXBaudRate(). The
 * SPI master divides 80 MHz, so any value in the range is reachable within
 * a fraction of a percent; the receive side follows the far end's clock. */
#define MIN_BIT_RATE     BOARD_RATE_MIN
#define MAX_BIT_RATE     BOARD_RATE_MAX
#define DEFAULT_BIT_RATE BOARD_RATE_DEFAULT

/* Longest byte string a command accepts, before the FCS is added. */
#define CMD_MAX_BYTES 256

/**
 * @brief Should a command print all it has? Yes in the full view (ADVANCED ON), and always
 *        for a program that asked through a COMMAND control frame: its text must not
 *        change with a view a person chose.
 * @return true for the long form.
 */
static bool wants_everything(void)
{
    return cli_advanced() || console_out_in_reply();
}

/**
 * @brief The engine's print function: everything goes through console_out, which prints on the
 *        text console and collects the text into REPLY frames inside a control command.
 * @param[in] ctx   Unused: HDLCGW has one console.
 * @param[in] text  NUL-terminated text.
 */
static void out_print(void *ctx, const char *text)
{
    (void)ctx;
    console_out_print(text);
}

/** @brief A call with only the print function set, for the engine's layout helpers
 *         (cli_field, cli_heading) in code that has no call of its own. Const: no RAM. */
/* Set by a command that was NOT carried out (cli_fail(&OUT_CALL) next to the text that says
 * why, and the engine for a line no command fits). commands_process() clears it before the
 * line and returns it; a COMMAND control frame's reply carries it as its ERROR flag. */
static bool g_line_failed = false;

static const CliCall OUT_CALL = { NULL, NULL, out_print, 0, &g_line_failed };

/**
 * @brief Parse pairs of hex digits (spaces allowed) into bytes.
 * @param[in]  args  NUL-terminated text.
 * @param[out] buf   Receives the bytes.
 * @param[in]  max   Capacity of buf.
 * @return Number of bytes, or -1 on a bad character, an odd digit count, or
 *         more than max bytes.
 */
static int parse_hex(const char *args, uint8_t *buf, int max)
{
    int n = 0;
    int nibbles = 0;
    uint8_t value = 0;

    for (; *args != '\0'; args++)
    {
        char c = *args;
        int d;

        if (c == ' ')
        {
            continue;
        }
        if (c >= '0' && c <= '9')
        {
            d = c - '0';
        }
        else if (c >= 'a' && c <= 'f')
        {
            d = c - 'a' + 10;
        }
        else if (c >= 'A' && c <= 'F')
        {
            d = c - 'A' + 10;
        }
        else
        {
            return -1;
        }

        value = (uint8_t)((value << 4u) | (uint8_t)d);
        nibbles++;
        if (nibbles == 2)
        {
            if (n == max)
            {
                return -1;
            }
            buf[n++] = value;
            nibbles = 0;
            value = 0;
        }
    }
    return (nibbles == 0) ? n : -1;
}

/**
 * @brief Print a decoded control field, same layout as RC422Dev's
 *        DumpControlField().
 * @param[in] control  The control byte.
 */
static void print_control_field(uint8_t control)
{
    hdlc_control_field f = hdlc_decode_control(control);

    console_out_printf("Frame Type      : %s\r\n", hdlc_frame_type_name(f.type));
    console_out_printf("Description     : %s\r\n", hdlc_frame_type_description(f.type));
    console_out_println();
    console_out_printf("Msg name        : %s\r\n", f.name);
    console_out_printf("Msg description : %s\r\n", f.description);
    console_out_printf("Poll/Final      : %d\r\n", f.poll_final ? 1 : 0);
    if (f.type == HDLC_FRAME_U)
    {
        console_out_printf("U:M1            : %d\r\n", f.m1);
        console_out_printf("U:M2            : %d\r\n", f.m2);
    }
    if (f.type == HDLC_FRAME_I)
    {
        console_out_printf("N(S)            : %d\r\n", f.ns);
    }
    if (f.type == HDLC_FRAME_I || f.type == HDLC_FRAME_S)
    {
        console_out_printf("N(R)            : %d\r\n", f.nr);
    }
    console_out_println("------");
}

/**
 * @brief Print a frame the way RC422Dev's DumpFrame() does: length without
 *        FCS, the FCS and its verdict, then the bytes eight per line.
 * @param[in] frame     Frame bytes, FCS included.
 * @param[in] len       Number of bytes, at least 2.
 * @param[in] crc_good  Whether the FCS matched.
 */
static void print_frame(const uint8_t *frame, int len, bool crc_good)
{
    int data_len = len - 2;
    uint16_t fcs = (uint16_t)(frame[len - 2] | (frame[len - 1] << 8u));

    if (len >= 2)
    {
        print_control_field(frame[1]);
    }
    console_out_printf("HDLC FrameLength = %d\r\n", data_len);
    console_out_printf("Received CRC=0x%04X", fcs);
    if (crc_good)
    {
        console_out_println(" [OK]");
    }
    else
    {
        uint16_t crc = HDLC_CRC_INIT;
        for (int i = 0; i < data_len; i++)
        {
            crc = hdlc_crc_byte(crc, frame[i]);
        }
        console_out_printf(" [NOT OK (Correct=0x%04X)]\r\n", (uint16_t)~crc);
    }
    console_out_println("\r\nData:");
    for (int i = 0; i < data_len; i++)
    {
        console_out_printf("0x%02X ", frame[i]);
        if ((i + 1) % 8 == 0)
        {
            console_out_println();
        }
    }
    console_out_println();
}

/**
 * @brief Build a frame: copy the bytes and append the FCS.
 * @param[in]  data   Address, control and data bytes.
 * @param[in]  n      Number of bytes, at most CMD_MAX_BYTES.
 * @param[out] frame  Receives n + 2 bytes.
 * @return Frame length with FCS, n + 2.
 */
static int build_frame(const uint8_t *data, int n, uint8_t *frame)
{
    uint16_t crc = HDLC_CRC_INIT;
    uint16_t fcs;

    for (int i = 0; i < n; i++)
    {
        frame[i] = data[i];
        crc = hdlc_crc_byte(crc, data[i]);
    }
    fcs = (uint16_t)~crc;
    frame[n] = (uint8_t)(fcs & 0xFFu);
    frame[n + 1] = (uint8_t)(fcs >> 8u);
    return n + 2;
}

/**
 * @brief SEND command: raw bytes onto the line, no flags, no FCS.
 * @param[in] args  Rest of the line, or NULL.
 */
static void handle_send(const CliCall *, const char *args)
{
    uint8_t bytes[CMD_MAX_BYTES];
    int n = (args == NULL) ? -1 : parse_hex(args, bytes, CMD_MAX_BYTES);

    if (n <= 0)
    {
        console_out_println("Usage: SEND <hex bytes>");
        cli_fail(&OUT_CALL);
        return;
    }
    if (spi_tx_task_push(bytes, n) != 0)
    {
        console_out_println("Too many bytes for the transmit buffer.");
        cli_fail(&OUT_CALL);
        return;
    }
    console_out_println("Data sent to buffer.");
}

/**
 * @brief Set the transmit clock if the value is in range.
 * @param[in] rate  Requested bit/s.
 * @return true when set.
 */
static bool set_bit_rate(uint32_t rate)
{
    if (rate < MIN_BIT_RATE || rate > MAX_BIT_RATE)
    {
        console_out_println("Invalid baud rate selection!");
        return false;
    }
    spi_tx_task_set_bit_rate(rate);
    /* Stored in the settings both firmwares share (../common/board.h), so it
     * survives a restart and a switch to XMSGGW. */
    if (board_set_rate(rate) != 0)
    {
        /* The clock runs at the new rate, but the next start will not have it: the command
         * was only half carried out, and a program must know. */
        console_out_println("Rate set, but could not be stored.");
        cli_fail(&OUT_CALL);
    }
    return true;
}

/* BLINK: the board's own LED (LED_BUILTIN, GPIO15 on the LOLIN S2 Mini,
 * pins_arduino.h in core 3.3.12; no HDLCGW signal uses that pin), so a person
 * can see which board is on which USB port (Ronny, 2026-11-23). Blinking runs
 * from a FreeRTOS timer, so the console stays free; it goes on until BLINK OFF. */
static TimerHandle_t s_blink_timer = NULL;
static bool s_blink_lit = false;

static void blink_tick(TimerHandle_t timer)
{
    (void)timer;
    s_blink_lit = !s_blink_lit;
    digitalWrite(LED_BUILTIN, s_blink_lit ? HIGH : LOW);
}

/**
 * @brief BLINK command: VERYSLOW, SLOW (default), FAST, VERYFAST, ON or OFF.
 * @param[in] args  Rest of the line, or NULL.
 */
static void handle_blink(const CliCall *, const char *args)
{
    /* Half-periods in ms: how long the LED stays on, then off. */
    static const struct
    {
        const char *name;
        uint32_t ms;
    } SPEEDS[] = {
        { "VERYSLOW", 1000u }, { "SLOW", 500u }, { "FAST", 150u }, { "VERYFAST", 50u },
    };
    const char *word = (args == NULL || *args == '\0') ? "SLOW" : args;

    pinMode(LED_BUILTIN, OUTPUT);
    if (s_blink_timer != NULL)
    {
        (void)xTimerStop(s_blink_timer, 0);
    }
    if (strcasecmp(word, "ON") == 0 || strcasecmp(word, "OFF") == 0)
    {
        s_blink_lit = (strcasecmp(word, "ON") == 0);
        digitalWrite(LED_BUILTIN, s_blink_lit ? HIGH : LOW);
        console_out_printf("Board LED (GPIO%u) %s\r\n", (unsigned)LED_BUILTIN, s_blink_lit ? "on" : "off");
        return;
    }
    for (size_t i = 0; i < sizeof SPEEDS / sizeof SPEEDS[0]; i++)
    {
        if (strcasecmp(word, SPEEDS[i].name) != 0)
        {
            continue;
        }
        if (s_blink_timer == NULL)
        {
            s_blink_timer = xTimerCreate("blink", pdMS_TO_TICKS(SPEEDS[i].ms), pdTRUE, NULL, blink_tick);
            if (s_blink_timer == NULL)
            {
                console_out_println("BLINK: no memory for the timer");
                cli_fail(&OUT_CALL);
                return;
            }
        }
        (void)xTimerChangePeriod(s_blink_timer, pdMS_TO_TICKS(SPEEDS[i].ms), 0);
        (void)xTimerStart(s_blink_timer, 0);
        console_out_printf("Board LED (GPIO%u) blinking %s, %u ms on and off; BLINK OFF stops it\r\n",
                           (unsigned)LED_BUILTIN, SPEEDS[i].name, (unsigned)SPEEDS[i].ms);
        return;
    }
    console_out_println("BLINK VERYSLOW|SLOW|FAST|VERYFAST|ON|OFF");
    cli_fail(&OUT_CALL);
}

/**
 * @brief DOWNLOAD command: restart into the ROM download mode, so a new firmware can be
 *        written over USB without holding 0 and pressing RST. It needs RST afterwards to run.
 * @param[in] args  Unused.
 */
static void handle_download(const CliCall *, const char *args)
{
    (void)args;
    console_out_println("Restarting into the download mode; the board then shows as USB 303A:0002.");
    console_out_flush();
    board_restart_into_download();
}

/**
 * @brief CORES command: show or store where the tasks are made on a chip with two cores
 *        (../common/cores.h says what each setting does). A task's core is chosen when it is
 *        made, so a new setting is used after RESET. The same command as XMSGGW's.
 * @param[in] args  FLOAT, LINE1, LINE0, DEFAULT, or NULL to show.
 */
static void handle_cores(const CliCall *, const char *args)
{
    if (args != NULL && *args != '\0')
    {
        int mode = (strcasecmp(args, "DEFAULT") == 0) ? -1 : cores_parse(args);
        if (mode == -1 && strcasecmp(args, "DEFAULT") != 0)
        {
            console_out_println("Usage: CORES [FLOAT|LINE1|LINE0|DEFAULT]");
            cli_fail(&OUT_CALL);
            return;
        }
        if (board_set_cores(mode) != 0)
        {
            console_out_println("Could not store the core setting.");
            cli_fail(&OUT_CALL);
            return;
        }
    }
    console_out_printf("Core setting %s, tasks of this run made with %s; this chip has %d core(s)%s.\r\n",
                       cores_name(board_cores()), cores_name(board_cores_active()),
                       (int)SOC_CPU_CORES_NUM,
                       (board_cores() != board_cores_active()) ? "; RESET to use the new setting" : "");
    console_out_println("FLOAT: FreeRTOS chooses. LINE1: line on core 1, the rest and WiFi on core 0.");
    console_out_println("LINE0: line on core 0, the rest on core 1. One-core chips ignore it.");
}

/**
 * @brief TZ command: show, set or reset the time zone both firmwares use for the date and
 *        time. A POSIX TZ string, for example CET-1CEST,M3.5.0,M10.5.0/3 (the default).
 *        Stored, so it survives RESET and is the same in XMSGGW.
 * @param[in] args  The zone, DEFAULT, or NULL / empty to show.
 */
static void handle_tz(const CliCall *, const char *args)
{
    char tz[BOARD_TZ_SIZE];

    if (args != NULL && *args != '\0')
    {
        const char *use = (strcasecmp(args, "DEFAULT") == 0) ? "" : args;
        if (board_set_timezone(use) != 0)
        {
            console_out_printf("The zone could not be stored (at most %u characters).\r\n",
                               (unsigned)(BOARD_TZ_SIZE - 1u));
            cli_fail(&OUT_CALL);
            return;
        }
    }
    board_timezone(tz, sizeof tz);
    console_out_printf("Time zone: %s\r\n", tz);
}

/**
 * @brief The BAUD options, in words: what each form does and the limits of this chip. The
 *        engine calls it for BAUD ? and HELP BAUD (the row's `explain`).
 * @param[in] call  Where the text goes (cli_printf).
 */
static void baud_help(const CliCall *call)
{
    cli_printf(call, "BAUD sets the clock this board SENDS on the line. The receive side follows\r\n"
                     "whatever clock the far end sends, so it needs no setting.\r\n"
                     "  BAUD            show the rate now\r\n");
    cli_printf(call, "  BAUD <bit/s>    any whole number from %u to %u, for example BAUD 307200\r\n",
               (unsigned)MIN_BIT_RATE, (unsigned)MAX_BIT_RATE);
    cli_printf(call, "  BAUD MAX        %u, the most the chip's clock divider gives\r\n",
               (unsigned)MAX_BIT_RATE);
    cli_printf(call, "  BAUD DEFAULT    %u\r\n", (unsigned)DEFAULT_BIT_RATE);
    cli_printf(call, "The design rate is 307200. The rate is stored and used by HDLCGW and XMSGGW alike.\r\n");
}

/**
 * @brief BAUD command. Sets the TRANSMIT clock only; the receiver follows
 *        whatever clock the far end sends.
 * @param[in] args  Rest of the line, or NULL.
 */
static void handle_baud(const CliCall *, const char *args)
{
    if (args == NULL || *args == '\0')
    {
        console_out_printf("Current baud rate: %u\r\n", (unsigned)spi_tx_task_bit_rate());
        console_out_println("BAUD HELP lists the options.");
        return;
    }
    if (strcasecmp(args, "MAX") == 0)
    {
        if (set_bit_rate(MAX_BIT_RATE))
        {
            console_out_printf("Baud rate set to MAX (%u)\r\n", (unsigned)spi_tx_task_bit_rate());
        }
        else
        {
            cli_fail(&OUT_CALL);   /* set_bit_rate said why */
        }
        return;
    }
    if (strcasecmp(args, "DEFAULT") == 0)
    {
        if (set_bit_rate(DEFAULT_BIT_RATE))
        {
            console_out_printf("Baud rate set to DEFAULT (%u)\r\n",
                               (unsigned)spi_tx_task_bit_rate());
        }
        else
        {
            cli_fail(&OUT_CALL);
        }
        return;
    }

    char *end = NULL;
    unsigned long value = strtoul(args, &end, 10);
    if (end == args || *end != '\0')
    {
        console_out_println("Invalid baud rate selection!");
        baud_help(&OUT_CALL);
        cli_fail(&OUT_CALL);
        return;
    }
    if (set_bit_rate((uint32_t)value))
    {
        console_out_printf("Baud rate set to %u\r\n", (unsigned)spi_tx_task_bit_rate());
    }
    else
    {
        cli_fail(&OUT_CALL);
    }
}

/**
 * @brief LOOPBACK command.
 * @param[in] args  Rest of the line, or NULL.
 */
static void handle_loopback(const CliCall *, const char *args)
{
    if (args == NULL || *args == '\0')
    {
        console_out_printf("Loopback is currently %s\r\n", g_loopback_enabled ? "ON" : "OFF");
    }
    else if (strcasecmp(args, "ON") == 0)
    {
        g_loopback_enabled = true;
        console_out_println("Loopback mode enabled.");
    }
    else if (strcasecmp(args, "OFF") == 0)
    {
        g_loopback_enabled = false;
        console_out_println("Loopback mode disabled.");
    }
    else
    {
        console_out_println("Invalid parameter. Use ON or OFF.");
        cli_fail(&OUT_CALL);
    }
}

/**
 * @brief Set one of the two DEBUG switches from ON or OFF and say what it is now.
 * @param[in]  args  ON or OFF.
 * @param[out] flag  The switch.
 * @param[in]  name  Its name in the answer.
 */
static void debug_switch(const char *args, bool *flag, const char *name)
{
    int on = cli_on_off(args);

    if (on < 0)
    {
        console_out_println("Usage: DEBUG [HDLC|ECHO ON|OFF]");
        cli_fail(&OUT_CALL);
        return;
    }
    *flag = (on == 1);
    console_out_printf("%s %s.\r\n", name, *flag ? "ON" : "OFF");
}

/**
 * @brief DEBUG HDLC ON|OFF: cut the line bytes into frames while the console is open:
 *        checked, counted (STAT), kept (INSPECT), one line each. Outside the console
 *        decoding is always on.
 * @param[in] args  ON or OFF.
 */
static void debug_hdlc(const CliCall *, const char *args)
{
    debug_switch(args, &g_hdlc_mode, "HDLC decoding");
}

/**
 * @brief DEBUG ECHO ON|OFF: with HDLC on, print each good frame's bytes too; with HDLC
 *        off, each raw line byte as a TRACE log line (LOG 5).
 * @param[in] args  ON or OFF.
 */
static void debug_echo(const CliCall *, const char *args)
{
    debug_switch(args, &g_echo_enabled, "ECHO");
}

/**
 * @brief DEBUG alone: show both switches (Ronny, 2026-11-12; replaces RC422Dev's HDLC and
 *        ECHO, which flipped the switch and left you guessing its state). Neither switch
 *        lets frames pass to or from the PC: EXIT does that.
 * @param[in] args  Unused (the sub-commands HDLC and ECHO have their own handlers).
 */
static void handle_debug(const CliCall *, const char *args)
{
    (void)args;
    console_out_printf("HDLC decoding %s, ECHO %s\r\n", g_hdlc_mode ? "ON" : "OFF",
                       g_echo_enabled ? "ON" : "OFF");
}

/**
 * @brief DUMP command.
 * @param[in] args  Rest of the line, or NULL.
 */
static void handle_dump(const CliCall *, const char *args)
{
    int len = ring_buffer_length(&g_rx_buffer);

    (void)args;
    if (len == 0)
    {
        console_out_println("Nothing to dump");
        return;
    }

    console_out_printf("Dumping %d bytes\r\n", len);
    for (int i = 0; i < len; i++)
    {
        console_out_printf("0x%02X ", ring_buffer_read(&g_rx_buffer));
        if ((i + 1) % 8 == 0)
        {
            console_out_println();
        }
    }
    console_out_println();
}

/**
 * @brief CLEAR command.
 * @param[in] args  Rest of the line, or NULL.
 */
static void handle_clear(const CliCall *, const char *args)
{
    (void)args;
    ring_buffer_clear(&g_rx_buffer);
    console_out_println("Cleared receive buffer");
}

/**
 * @brief "." command: raw bytes 0, 1, 2, ... count-1 onto the line.
 * @param[in] args  Count, or NULL for 10.
 */
static void handle_send_debug(const CliCall *, const char *args)
{
    uint8_t bytes[CMD_MAX_BYTES];
    int count = 10;

    if (args != NULL && *args != '\0')
    {
        char *end = NULL;
        unsigned long value = strtoul(args, &end, 10);
        if (end == args || *end != '\0' || value == 0 || value > CMD_MAX_BYTES)
        {
            console_out_printf("Usage: . [count], 1..%d\r\n", CMD_MAX_BYTES);
            cli_fail(&OUT_CALL);
            return;
        }
        count = (int)value;
    }

    console_out_printf("Sending %d bytes\r\n", count);
    for (int i = 0; i < count; i++)
    {
        bytes[i] = (uint8_t)i;
    }
    (void)spi_tx_task_push(bytes, count);     /* count <= CMD_MAX_BYTES always fits */
}


/**
 * @brief F command: build a frame with FCS, show it, send it.
 *
 * With bytes it is RC422Dev's F. With no bytes (HDLCGW addition) it sends
 * the built-in test frame: address 55, control 00, data A..T, 24 bytes with
 * FCS. The bench test in spi_rx_task.h relies on that.
 *
 * @param[in] args  Hex bytes, or NULL / empty for the test frame.
 */
static void handle_frame(const CliCall *, const char *args)
{
    uint8_t bytes[CMD_MAX_BYTES];
    uint8_t frame[CMD_MAX_BYTES + 2];
    int n;

    if (args == NULL || *args == '\0')
    {
        bytes[0] = 0x55u;   /* address */
        bytes[1] = 0x00u;   /* control: I frame, N(S) 0, N(R) 0 */
        for (int i = 0; i < 20; i++)
        {
            bytes[2 + i] = (uint8_t)('A' + i);
        }
        n = 22;
    }
    else
    {
        n = parse_hex(args, bytes, CMD_MAX_BYTES);
        if (n <= 0)
        {
            console_out_println("Usage: F <hex bytes>");
            cli_fail(&OUT_CALL);
            return;
        }
    }

    int total = build_frame(bytes, n, frame);
    print_frame(frame, total, true);
    console_out_println("=> Sending frame!");
    console_task_send_line_frame(frame, total);
}

/**
 * @brief TASK command: every FreeRTOS task with state, priority, free stack
 *        and CPU time since boot.
 *
 * "Run us" is FreeRTOS's per-task run time (CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
 * with the esp_timer clock in core 3.3.12's sdkconfig, so microseconds; a uint32
 * that wraps after 71 min). Take TASK before and after a run and subtract: that
 * is CPU time, unlike the STAT "Time" counters, which are wall clock and include
 * time a higher-priority task took (added 2026-11-09).
 *
 * @param[in] args  Rest of the line, or NULL.
 */
static void handle_task(const CliCall *, const char *args)
{
    UBaseType_t count = uxTaskGetNumberOfTasks();
    TaskStatus_t *status = (TaskStatus_t *)malloc(count * sizeof(TaskStatus_t));

    (void)args;
    if (status == NULL)
    {
        console_out_println("Out of memory");
        cli_fail(&OUT_CALL);
        return;
    }
    configRUN_TIME_COUNTER_TYPE total = 0;
    count = uxTaskGetSystemState(status, count, &total);

    console_out_println();
    console_out_println("Task Name    State    Priority   Stack    Task ID  Run us");
    console_out_println("------------------------------------------------------------");
    for (UBaseType_t i = 0; i < count; i++)
    {
        console_out_printf("%-12s %-8d %-10u %-8u %-8u %u\r\n", status[i].pcTaskName,
                      (int)status[i].eCurrentState, (unsigned)status[i].uxCurrentPriority,
                      (unsigned)status[i].usStackHighWaterMark, (unsigned)status[i].xTaskNumber,
                      (unsigned)status[i].ulRunTimeCounter);
    }
    console_out_printf("Total run us %u\r\n", (unsigned)total);
    free(status);
}

/**
 * @brief INFO command: build time, restart reason, clock, chip and memory. A person in
 *        the short view gets those; the full view and a program get every line INFO has
 *        always had (wants_everything()).
 * @param[in] args  Unused.
 */
static void handle_info(const CliCall *, const char *args)
{
    bool all = wants_everything();

    (void)args;
    console_out_printf("Build: %s %s\r\n", __DATE__, __TIME__);
    board_print_restart(console_out_print);
    board_print_time(console_out_print);
    if (all)
    {
        console_out_printf("FreeRTOS version: %s\r\n", tskKERNEL_VERSION_NUMBER);
        console_out_printf("ESP-IDF: %s\r\n", ESP.getSdkVersion());
    }
    board_print_hardware(console_out_print);
    console_out_printf("Free Heap: %u bytes\r\n", (unsigned)ESP.getFreeHeap());
    if (!all)
    {
        console_out_println("STATUS shows the network. ADVANCED ON adds the SDK versions, the lowest "
                            "memory seen and the network lines here.");
        return;
    }
    console_out_printf("Minimum Ever Free Heap: %u bytes\r\n", (unsigned)ESP.getMinFreeHeap());
    /* What sits where, so the PSRAM line above can be read. Checked against the
     * allocations on 2026-11-23 (console_task.cpp, wifi_task.cpp, usb_tx_task.cpp). */
    console_out_print("PSRAM holds the bad-frame history, the last frame, the decoders' buffers and the "
                      "frame copies to USB and TCP; the USB send ring and the line buffers are internal\r\n");
    wifi_task_print_status();
}

/* ---------------------------------------------------------------- STATUS */

/**
 * @brief In the full view, print a second line under a STATUS row, lined up under the
 *        row's text (label 8 + state 8 + the two spaces between, cli_view.cpp).
 * @param[in] text  The line, plain words and counters.
 */
static void status_more(const char *text)
{
    if (cli_advanced())
    {
        console_out_printf("%18s%s\r\n", "", text);
    }
}

/** @brief The Line row of STATUS: the clock, the frames both ways and the errors. */
static void status_line_row(void)
{
    char text[160];
    spi_rx_task_stats rx;
    unsigned line_errors;

    spi_rx_task_get_stats(&rx);
    line_errors = (unsigned)(rx.fifo_full + rx.dma_errors + rx.overflow);
    if (!spi_tx_task_clock_enabled())
    {
        cli_status_line(console_out_print, "Line", CLI_STATE_OFF, "transmit clock stopped (CLOCK ON starts it)");
    }
    else if (g_received_stats.bad_frames > 0 || g_sent_stats.bad_frames > 0 || line_errors > 0)
    {
        snprintf(text, sizeof text, "%d bad frames in, %d bad out, %u receive errors (STAT has the detail)",
                 g_received_stats.bad_frames, g_sent_stats.bad_frames, line_errors);
        cli_status_line(console_out_print, "Line", CLI_STATE_PROBLEM, text);
    }
    else if (g_received_stats.total_frames == 0)
    {
        snprintf(text, sizeof text, "%u bit/s, no frame from the far end yet", (unsigned)spi_tx_task_bit_rate());
        cli_status_line(console_out_print, "Line", CLI_STATE_WAIT, text);
    }
    else
    {
        snprintf(text, sizeof text, "%u bit/s, %d frames in, %d out, 0 bad", (unsigned)spi_tx_task_bit_rate(),
                 g_received_stats.total_frames, g_sent_stats.total_frames);
        cli_status_line(console_out_print, "Line", CLI_STATE_OK, text);
    }
    snprintf(text, sizeof text, "in %u bytes, out %u data and %u idle bytes; %u FIFO overruns, %u DMA errors",
             (unsigned)rx.bytes, (unsigned)spi_tx_task_data_bytes(), (unsigned)spi_tx_task_idle_bytes(),
             (unsigned)rx.fifo_full, (unsigned)rx.dma_errors);
    status_more(text);
}

/**
 * @brief The WiFi row of STATUS.
 * @param[in] w   The WiFi task's summary.
 * @param[in] ws  Its counters.
 */
static void status_wifi_row(const wifi_task_summary *w, const wifi_task_stats *ws)
{
    char text[160];

    if (!w->wifi_on)
    {
        cli_status_line(console_out_print, "WiFi", CLI_STATE_OFF, "off (WIFI JOIN <name> <password> or SETUP)");
        return;
    }
    if (w->ssid[0] == '\0')
    {
        cli_status_line(console_out_print, "WiFi", CLI_STATE_PROBLEM, "on, but no network name stored (SETUP)");
    }
    else if (w->wifi_connected)
    {
        snprintf(text, sizeof text, "%s, IP %s, %d dBm", w->ssid, w->ip, w->rssi);
        cli_status_line(console_out_print, "WiFi", CLI_STATE_OK, text);
    }
    else
    {
        snprintf(text, sizeof text, "joining %s ...", w->ssid);
        cli_status_line(console_out_print, "WiFi", CLI_STATE_WAIT, text);
    }
    snprintf(text, sizeof text, "joined %u %s since the start", (unsigned)ws->wifi_connects,
             cli_times((unsigned)ws->wifi_connects));
    status_more(text);
}

/**
 * @brief The Remote row of STATUS: the TCP link that carries the frames.
 * @param[in] w   The WiFi task's summary.
 * @param[in] ws  Its counters.
 */
static void status_remote_row(const wifi_task_summary *w, const wifi_task_stats *ws)
{
    char text[160];

    if (w->tcp_mode == WIFI_TASK_TCP_OFF)
    {
        cli_status_line(console_out_print, "Remote", CLI_STATE_OFF, "off (REMOTE <host> <port> to carry the frames over TCP)");
        return;
    }
    if (ws->dropped_to_peer > 0)
    {
        snprintf(text, sizeof text, "%u frames dropped on the way to the peer (STAT has the detail)",
                 (unsigned)ws->dropped_to_peer);
        cli_status_line(console_out_print, "Remote", CLI_STATE_PROBLEM, text);
    }
    else if (!w->wifi_connected)
    {
        cli_status_line(console_out_print, "Remote", CLI_STATE_WAIT, "waiting for WiFi");
    }
    else if (w->peer_connected)
    {
        if (w->tcp_mode == WIFI_TASK_TCP_CLIENT)
        {
            snprintf(text, sizeof text, "connected to %s:%u, %u frames to, %u from", w->host, (unsigned)w->port,
                     (unsigned)ws->frames_to_peer, (unsigned)ws->frames_from_peer);
        }
        else
        {
            snprintf(text, sizeof text, "server port %u, peer connected, %u frames to, %u from", (unsigned)w->port,
                     (unsigned)ws->frames_to_peer, (unsigned)ws->frames_from_peer);
        }
        cli_status_line(console_out_print, "Remote", CLI_STATE_OK, text);
    }
    else if (w->tcp_mode == WIFI_TASK_TCP_CLIENT)
    {
        snprintf(text, sizeof text, "dialling %s:%u, no answer yet", w->host, (unsigned)w->port);
        cli_status_line(console_out_print, "Remote", CLI_STATE_WAIT, text);
    }
    else
    {
        snprintf(text, sizeof text, "listening on port %u, no peer yet", (unsigned)w->port);
        cli_status_line(console_out_print, "Remote", CLI_STATE_WAIT, text);
    }
    snprintf(text, sizeof text, "%u bytes to the peer, %u peer connects, socket full %u %s, %u stalled peers dropped",
             (unsigned)ws->bytes_to_peer, (unsigned)ws->peer_connects, (unsigned)ws->send_full,
             cli_times((unsigned)ws->send_full), (unsigned)ws->stalled_peers);
    status_more(text);
}

/** @brief The Board row of STATUS: up time and the DMA memory check STAT makes (BUGS.md B2). */
static void status_board_row(void)
{
    char text[160];
    uint32_t up = (uint32_t)(millis() / 1000u);

    if (board_dma_least() < BOARD_DMA_MARGIN)
    {
        cli_status_line(console_out_print, "Board", CLI_STATE_PROBLEM, "DMA memory low (BUGS.md B2; INFO has the detail)");
    }
    else
    {
        snprintf(text, sizeof text, "up %uh %02um, %u KB heap free", (unsigned)(up / 3600u), (unsigned)((up / 60u) % 60u),
                 (unsigned)(ESP.getFreeHeap() / 1024u));
        cli_status_line(console_out_print, "Board", CLI_STATE_OK, text);
    }
    snprintf(text, sizeof text, "DMA memory %u free, least %u, margin %u; internal heap lowest %u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA), board_dma_least(), BOARD_DMA_MARGIN,
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    status_more(text);
}

/**
 * @brief STATUS command: one screen, four rows and a verdict (cli_view.h for the words).
 *        In the full view each row gets a second line of counters.
 * @param[in] args  Unused.
 */
static void handle_status(const CliCall *, const char *args)
{
    wifi_task_summary w;
    wifi_task_stats ws;

    (void)args;
    wifi_task_get_summary(&w);
    wifi_task_get_stats(&ws);
    cli_status_begin();
    status_line_row();
    status_wifi_row(&w, &ws);
    status_remote_row(&w, &ws);
    status_board_row();
    cli_status_end(console_out_print);
}

/**
 * @brief ADVANCED command: the full view or the short one. Not stored; the board starts
 *        in the short view.
 * @param[in] args  ON, OFF, or empty to show the state.
 */
static void handle_advanced(const CliCall *, const char *args)
{
    int on = cli_on_off(args);

    if (on == -2)
    {
        console_out_println("ADVANCED ON or ADVANCED OFF");
        cli_fail(&OUT_CALL);
        return;
    }
    if (on >= 0)
    {
        cli_set_advanced(on == 1);
    }
    console_out_printf("View: %s. %s\r\n", cli_advanced() ? "full" : "short",
                       cli_advanced() ? "HELP lists every command; STATUS, STAT and INFO show more. ADVANCED OFF goes back."
                                      : "Every command works; HELP ALL lists them, ADVANCED ON shows them by default.");
}

/**
 * @brief Copy the first word of args (up to a space) into word, return the rest.
 * @param[in]  args  Text after the command name.
 * @param[out] word  Receives the word, NUL terminated.
 * @param[in]  max   Size of word.
 * @return Pointer to the text after the word and its following spaces.
 */
static const char *take_word(const char *args, char *word, int max)
{
    int n = 0;

    while (*args == ' ')
    {
        args++;
    }
    while (*args != '\0' && *args != ' ' && n < max - 1)
    {
        word[n++] = *args++;
    }
    word[n] = '\0';
    while (*args == ' ')
    {
        args++;
    }
    return args;
}

/* ------------------------------------------------------------------ WIFI */

/** @brief How long WIFI JOIN waits for the station to get an address, ms. */
#define JOIN_WAIT_MS 15000u

/**
 * @brief WIFI JOIN <name> <password>: store both, turn WiFi on, connect, and say how it went.
 *
 * One command in place of SSID, PASS, ON and a look at STATUS. WIFI CONNECT alone did not turn
 * WiFi on, so on 2026-12-21 a board stayed OFF after "Reconnecting" and looked like a wrong
 * password. The name is the first word, so a name with spaces needs SETUP.
 *
 * @param[in] args  "<name> <password>", the password may be left out for an open network.
 */
static void wifi_join(const CliCall *, const char *args)
{
    char name[WIFI_TASK_SSID_MAX + 1];
    const char *pass;
    wifi_task_summary s;

    if (args == NULL || *args == '\0')
    {
        console_out_println("WIFI JOIN <name> <password> (a name with spaces: use SETUP)");
        cli_fail(&OUT_CALL);
        return;
    }
    pass = take_word(args, name, (int)sizeof name);
    /* take_word stops when name is full. A longer first word must be refused here: its
     * tail would otherwise be stored as the start of the password. */
    if (strncmp(args, name, strlen(name)) != 0 || (args[strlen(name)] != ' ' && args[strlen(name)] != '\0')
        || wifi_task_set_ssid(name) != 0)
    {
        console_out_printf("The name must be 1..%d characters.\r\n", WIFI_TASK_SSID_MAX);
        cli_fail(&OUT_CALL);
        return;
    }
    if (wifi_task_set_pass(pass) != 0)
    {
        console_out_printf("The password is at most %d characters.\r\n", WIFI_TASK_PASS_MAX);
        cli_fail(&OUT_CALL);
        return;
    }
    wifi_task_set_enabled(true);
    wifi_task_connect_now();
    console_out_printf("Joining \"%s\" ...\r\n", name);
    for (uint32_t waited = 0; waited < JOIN_WAIT_MS; waited += 250u)
    {
        wifi_task_get_summary(&s);
        if (s.wifi_connected)
        {
            console_out_printf("Joined. IP %s, signal %d dBm. Stored: it joins again after every reset.\r\n",
                               s.ip, s.rssi);
            return;
        }
        delay(250);
    }
    console_out_println("Not joined after 15 s. Wrong name or password, or the network is 5 GHz only "
                        "(the board needs 2.4 GHz). WIFI SCAN lists what it can see; STATUS shows the state.");
    cli_fail(&OUT_CALL);
}

/**
 * @brief WIFI SSID <name>: store the network name.
 * @param[in] args  The name, or NULL.
 */
static void wifi_ssid(const CliCall *, const char *args)
{
    if (wifi_task_set_ssid((args != NULL) ? args : "") != 0)
    {
        console_out_printf("SSID must be 1..%d characters.\r\n", WIFI_TASK_SSID_MAX);
        cli_fail(&OUT_CALL);
        return;
    }
    console_out_println("SSID stored. WIFI ON or WIFI CONNECT to use it.");
}

/**
 * @brief WIFI PASS <password>: store the passphrase; none given stores an empty one (an
 *        open network).
 * @param[in] args  The passphrase as typed, or NULL.
 */
static void wifi_pass(const CliCall *, const char *args)
{
    if (wifi_task_set_pass((args != NULL) ? args : "") != 0)
    {
        console_out_printf("Passphrase is at most %d characters.\r\n", WIFI_TASK_PASS_MAX);
        cli_fail(&OUT_CALL);
        return;
    }
    console_out_println("Passphrase stored.");
}

/** @brief WIFI ON. @param[in] args  Unused. */
static void wifi_on(const CliCall *, const char *args)
{
    (void)args;
    wifi_task_set_enabled(true);
    console_out_println("WiFi ON: connecting, and again after every reset.");
}

/** @brief WIFI OFF. @param[in] args  Unused. */
static void wifi_off(const CliCall *, const char *args)
{
    (void)args;
    wifi_task_set_enabled(false);
    console_out_println("WiFi OFF: radio down, frames stay on USB.");
}

/** @brief WIFI CONNECT: drop the connection and connect again. @param[in] args  Unused. */
static void wifi_connect(const CliCall *, const char *args)
{
    (void)args;
    wifi_task_connect_now();
    console_out_println("Reconnecting.");
}

/**
 * @brief WIFI, WIFI STATUS, TCP and REMOTE with nothing after them: the state lines the
 *        PC tool reads (WiFi:, TCP:, MIRROR:).
 * @param[in] args  Unused.
 */
static void wifi_status(const CliCall *, const char *args)
{
    (void)args;
    wifi_task_print_status();
}

/** @brief WIFI CLEAR: erase every WiFi and TCP setting. @param[in] args  Unused. */
static void wifi_clear(const CliCall *, const char *args)
{
    (void)args;
    wifi_task_clear_settings();
    console_out_println("All WiFi and TCP settings erased; WiFi off, TCP off.");
}

/** @brief WIFI SCAN: list the networks the board can see. @param[in] args  Unused. */
static void wifi_scan(const CliCall *, const char *args)
{
    (void)args;
    if (!wifi_task_scan())
    {
        cli_fail(&OUT_CALL);   /* the scan said why it could not be done */
    }
}

/**
 * @brief WIFI SETUP and SETUP: the guided setup. It asks questions, so it runs only on the
 *        text console; a program that sends it in a command frame is told so.
 * @param[in] args  Unused.
 */
static void wifi_setup(const CliCall *, const char *args)
{
    (void)args;
    if (!console_task_wifi_setup())
    {
        console_out_println("WIFI SETUP asks questions: open the text console (ESC ESC ESC) "
                            "and type it there.");
        cli_fail(&OUT_CALL);
    }
}

/** @brief WIFI SHOW: the stored name and password. @param[in] args  Unused. */
static void wifi_show(const CliCall *, const char *args)
{
    (void)args;
    wifi_task_show();
}

/* ----------------------------------------------------------- TCP, REMOTE */

/**
 * @brief TCP SERVER [port] and REMOTE SERVER [port]: wait for one peer to dial in.
 * @param[in] args  The port, or NULL for the default.
 */
static void tcp_server(const CliCall *, const char *args)
{
    uint16_t port = WIFI_TASK_DEFAULT_PORT;

    if (args != NULL && *args != '\0')
    {
        char *end = NULL;
        unsigned long value = strtoul(args, &end, 10);
        if (end == args || *end != '\0' || value == 0 || value > 65535u)
        {
            console_out_println("Port must be 1..65535.");
            cli_fail(&OUT_CALL);
            return;
        }
        port = (uint16_t)value;
    }
    (void)wifi_task_set_tcp(WIFI_TASK_TCP_SERVER, NULL, port);
    console_out_printf("TCP SERVER on port %u: nd100x dials hdlcgw.local:%u.\r\n",
                       (unsigned)port, (unsigned)port);
}

/**
 * @brief TCP CLIENT <host> <port> and REMOTE <host> <port>: dial out, again every 5 s.
 * @param[in] args  "<host> <port>", or NULL.
 */
static void tcp_client(const CliCall *, const char *args)
{
    char host[WIFI_TASK_HOST_MAX + 1];
    char number[8];
    const char *rest = take_word((args != NULL) ? args : "", host, (int)sizeof(host));
    char *end = NULL;
    unsigned long value;

    (void)take_word(rest, number, (int)sizeof(number));
    value = strtoul(number, &end, 10);
    if (host[0] == '\0' || number[0] == '\0' || end == number || *end != '\0' || value == 0
        || value > 65535u)
    {
        console_out_println("Use TCP CLIENT <host> <port>.");
        cli_fail(&OUT_CALL);
        return;
    }
    if (wifi_task_set_tcp(WIFI_TASK_TCP_CLIENT, host, (uint16_t)value) != 0)
    {
        console_out_printf("Host name is at most %d characters.\r\n", WIFI_TASK_HOST_MAX);
        cli_fail(&OUT_CALL);
        return;
    }
    console_out_printf("TCP CLIENT: dialing %s:%lu whenever WiFi is up.\r\n", host, value);
}

/** @brief TCP OFF and REMOTE OFF: no TCP. @param[in] args  Unused. */
static void tcp_off(const CliCall *, const char *args)
{
    (void)args;
    (void)wifi_task_set_tcp(WIFI_TASK_TCP_OFF, NULL, WIFI_TASK_DEFAULT_PORT);
    console_out_println("TCP OFF: frames stay on USB.");
}

/** @brief TCP DEBUG: the peer socket, buffers and lwIP state. @param[in] args  Unused. */
static void tcp_debug(const CliCall *, const char *args)
{
    (void)args;
    wifi_task_peer_debug();
}

/**
 * @brief After a REMOTE command that set a mode: say so when WiFi is off, because the link
 *        then never starts and nothing else tells why.
 */
static void remote_warn_wifi_off(void)
{
    wifi_task_summary w;

    wifi_task_get_summary(&w);
    if (w.tcp_mode != WIFI_TASK_TCP_OFF && !w.wifi_on)
    {
        console_out_println("WiFi is off, so the remote link cannot start: WIFI JOIN <name> <password> or SETUP.");
    }
}

/**
 * @brief REMOTE: plain words for the TCP link. REMOTE <host> <port> dials out; REMOTE alone
 *        shows the state. (REMOTE SERVER and REMOTE OFF are sub-command rows.)
 * @param[in] args  "<host> <port>", or NULL.
 */
static void handle_remote(const CliCall *, const char *args)
{
    if (args == NULL || *args == '\0')
    {
        wifi_task_print_status();
        return;
    }
    tcp_client(NULL, args);
    remote_warn_wifi_off();
}

/** @brief REMOTE SERVER [port]. @param[in] args  The port, or NULL. */
static void remote_server(const CliCall *, const char *args)
{
    tcp_server(NULL, args);
    remote_warn_wifi_off();
}

/**
 * @brief WIRELESS command: the TCP peer replaces the cable (wifi_task.h).
 * @param[in] args  ON or OFF; NULL or empty shows the state.
 */
static void handle_wireless(const CliCall *, const char *args)
{
    if (args == NULL || *args == '\0')
    {
        console_out_printf("WIRELESS is %s\r\n", wifi_task_wireless() ? "ON" : "OFF");
    }
    else if (strcasecmp(args, "ON") == 0 || strcasecmp(args, "ON FORCE") == 0)
    {
        /* "ON FORCE" is still taken: it was needed on v1.0 chips until the
         * 802.11b fix of BUGS.md B1 (2026-11-23), and scripts may still send it. */
        wifi_task_set_wireless(true);
        console_out_println("WIRELESS ON: frames from USB go to the TCP peer, and the peer's "
                            "frames come out on USB. The line is not used.");
    }
    else if (strcasecmp(args, "OFF") == 0)
    {
        wifi_task_set_wireless(false);
        console_out_println("WIRELESS OFF: frames from USB go to the line again.");
    }
    else
    {
        console_out_println("Use WIRELESS ON or WIRELESS OFF.");
        cli_fail(&OUT_CALL);
    }
}

/**
 * @brief MIRROR command (HDLCGW addition).
 * @param[in] args  ON or OFF; NULL or empty shows the state.
 */
static void handle_mirror(const CliCall *, const char *args)
{
    if (args == NULL || *args == '\0')
    {
        console_out_printf("MIRROR is %s\r\n", wifi_task_mirror() ? "ON" : "OFF");
    }
    else if (strcasecmp(args, "ON") == 0)
    {
        wifi_task_set_mirror(true);
        console_out_println("MIRROR ON: line frames go to USB as well as to the TCP peer.");
    }
    else if (strcasecmp(args, "OFF") == 0)
    {
        wifi_task_set_mirror(false);
        console_out_println("MIRROR OFF: line frames go to the TCP peer only while one is on.");
    }
    else
    {
        console_out_println("Invalid parameter. Use ON or OFF.");
        cli_fail(&OUT_CALL);
    }
}

/**
 * @brief STAT RAW, and STAT for a program: every counter in the long-standing layout.
 *        Programs and the bench notes read this text, so lines are only ever ADDED at
 *        the end, never changed. A person gets the groups below instead.
 * @param[in] args  Unused.
 */
static void stat_raw(const CliCall *, const char *args)
{
    (void)args;
    console_out_println("HDLC frames   Total#   OK    BAD     BYTES");
    console_out_println("------------  ------ ------ ------ ----------");
    console_out_printf("SENT          %6d %6d %6d %10d\r\n", g_sent_stats.total_frames,
                  g_sent_stats.ok_frames, g_sent_stats.bad_frames, g_sent_stats.bytes);
    console_out_printf("RECEIVED      %6d %6d %6d %10d\r\n", g_received_stats.total_frames,
                  g_received_stats.ok_frames, g_received_stats.bad_frames,
                  g_received_stats.bytes);

    spi_rx_task_stats rx;
    spi_rx_task_get_stats(&rx);
    console_out_printf("Line RX: %u bytes, %u idle dropped, %u FIFO overruns, %u DMA errors, "
                  "%u ring overflow, %u words peeked\r\n",
                  (unsigned)rx.bytes, (unsigned)rx.idle_dropped, (unsigned)rx.fifo_full,
                  (unsigned)rx.dma_errors, (unsigned)rx.overflow, (unsigned)rx.peeked);
    console_out_printf("Line RX passes: longest gap %u us, %u gaps over %u us, most descriptors "
                       "in one pass %u of %d (ring of 4-byte words)\r\n",
                       (unsigned)rx.pass_gap_max_us, (unsigned)rx.pass_gaps_over,
                       (unsigned)SPI_RX_GAP_WARN_US, (unsigned)rx.desc_max, 512);
    console_out_printf("Line TX: %u data bytes, %u idle bytes\r\n",
                  (unsigned)spi_tx_task_data_bytes(), (unsigned)spi_tx_task_idle_bytes());
    console_out_printf("USB RX: %u bytes from the host, %u dropped by the core (queue full)\r\n",
                  (unsigned)console_task_usb_rx_bytes(), (unsigned)console_task_usb_rx_dropped());
    console_out_printf("USB TX: %u frames dropped (host slower than line), "
                  "%u short writes resumed, %u flushes with the port closed\r\n",
                  (unsigned)usb_tx_task_dropped(), (unsigned)usb_tx_task_short_writes(),
                  (unsigned)usb_tx_task_host_closed_flushes());
    console_out_printf("DMA memory (WiFi sends from it): %u free, least %u, margin %u%s\r\n",
                       (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA), board_dma_least(),
                       BOARD_DMA_MARGIN,
                       (board_dma_least() < BOARD_DMA_MARGIN) ? " - BELOW (BUGS.md B2)" : "");
    console_out_printf("Rings high water: line RX %d of %d, line TX %d of %d, USB TX %d of %d\r\n",
                  ring_buffer_high_water(&g_rx_buffer), ring_buffer_size(&g_rx_buffer),
                  ring_buffer_high_water(&g_tx_buffer), ring_buffer_size(&g_tx_buffer),
                  ring_buffer_high_water(&g_usb_tx_buffer), ring_buffer_size(&g_usb_tx_buffer));
    console_out_printf("Internal heap: %u free, %u lowest since boot\r\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    console_out_printf("Line decoder: %u short flag-to-flag runs ignored\r\n",
                  (unsigned)console_task_short_frames());

    wifi_task_stats wf;
    wifi_task_get_stats(&wf);
    console_out_printf("TCP: %u frames to peer, %u bytes, %u frames from peer, %u dropped, "
                       "%u peer connects, %u wifi connects\r\n",
                       (unsigned)wf.frames_to_peer, (unsigned)wf.bytes_to_peer,
                       (unsigned)wf.frames_from_peer, (unsigned)wf.dropped_to_peer,
                       (unsigned)wf.peer_connects, (unsigned)wf.wifi_connects);
    console_out_printf("TCP flow: socket full %u times, peer frame waited for line room %u "
                       "times, %u stalled peers dropped, ring high water %u of %u\r\n",
                       (unsigned)wf.send_full, (unsigned)wf.line_full_waits,
                       (unsigned)wf.stalled_peers, (unsigned)wf.ring_high_water,
                       (unsigned)wf.ring_size);
    console_out_printf("Too long (over %d bytes), dropped: %u from USB, %u from TCP, %u from the line\r\n",
                       GW_FRAME_MAX, (unsigned)console_task_host_overlong(),
                       (unsigned)wf.overlong_from_peer, (unsigned)console_task_line_overlong());
    console_out_printf("No decoder buffer (out of memory at start-up), bytes dropped: "
                       "%u from USB, %u from TCP\r\n",
                       (unsigned)console_task_host_no_buffer(), (unsigned)wf.no_buffer_from_peer);
    console_out_printf("Time (us, wraps): USB write %u for %u bytes, host input %u, "
                       "line drain %u\r\n",
                       (unsigned)usb_tx_task_write_us(), (unsigned)usb_tx_task_written_bytes(),
                       (unsigned)console_task_host_input_us(),
                       (unsigned)console_task_line_drain_us());
    console_out_printf("Host read gap: longest %u us, %u over 10 ms (core drops after 10 ms)\r\n",
                       (unsigned)console_task_read_gap_max_us(),
                       (unsigned)console_task_read_gaps_over_limit());
    console_out_printf("USB write: longest %u us, %u over 20 ms, sleeps %u after 0 taken, "
                       "%u ring empty\r\n",
                       (unsigned)usb_tx_task_write_max_us(),
                       (unsigned)usb_tx_task_writes_slow(),
                       (unsigned)usb_tx_task_zero_write_sleeps(),
                       (unsigned)usb_tx_task_empty_sleeps());
    console_out_printf("USB write: longest run of writes over 1 ms each: %u us\r\n",
                       (unsigned)usb_tx_task_slow_run_max_us());

    console_out_stats co;
    console_out_get_stats(&co);
    console_out_printf("Control frames: %u replies, %u logs, %u dropped; log level %u, "
                       "stat push %u ms\r\n",
                       (unsigned)co.replies, (unsigned)co.logs, (unsigned)co.dropped,
                       (unsigned)g_console_out_log_level,
                       (unsigned)g_console_out_stat_period_ms);
}

/* The same counters as stat_raw(), laid out for a person: one group per part of the
 * board, one counter per line with its name in words. STAT LINE, USB, TCP and MEM print
 * one group; STAT ALL every one. Adding a counter: add it to stat_raw() (append only,
 * programs read it) AND to its group here. */

/** @brief STAT: the frame counts both ways. @param[in] args  Unused. */
static void stat_frames(const CliCall *, const char *args)
{
    (void)args;
    console_out_println("Frames          total       ok      bad        bytes");
    console_out_printf("  sent        %7d  %7d  %7d  %11d\r\n", g_sent_stats.total_frames,
                       g_sent_stats.ok_frames, g_sent_stats.bad_frames, g_sent_stats.bytes);
    console_out_printf("  received    %7d  %7d  %7d  %11d\r\n", g_received_stats.total_frames,
                       g_received_stats.ok_frames, g_received_stats.bad_frames, g_received_stats.bytes);
}

/** @brief STAT LINE: the synchronous line, both directions. @param[in] args  Unused. */
static void stat_line(const CliCall *, const char *args)
{
    spi_rx_task_stats rx;

    (void)args;
    spi_rx_task_get_stats(&rx);
    cli_heading(&OUT_CALL, "Line");
    cli_field(&OUT_CALL, "Transmit clock", "%u bit/s, %s", (unsigned)spi_tx_task_bit_rate(),
              spi_tx_task_clock_enabled() ? "running" : "stopped");
    cli_field(&OUT_CALL, "Bytes received", "%u", (unsigned)rx.bytes);
    cli_field(&OUT_CALL, "Idle bytes dropped", "%u", (unsigned)rx.idle_dropped);
    cli_field(&OUT_CALL, "FIFO overruns", "%u", (unsigned)rx.fifo_full);
    cli_field(&OUT_CALL, "DMA errors", "%u", (unsigned)rx.dma_errors);
    cli_field(&OUT_CALL, "Ring overflow", "%u", (unsigned)rx.overflow);
    cli_field(&OUT_CALL, "Words peeked", "%u", (unsigned)rx.peeked);
    cli_field(&OUT_CALL, "Longest gap between reads", "%u us (%u gaps over %u us)",
              (unsigned)rx.pass_gap_max_us, (unsigned)rx.pass_gaps_over, (unsigned)SPI_RX_GAP_WARN_US);
    cli_field(&OUT_CALL, "Most words in one read", "%u of %d", (unsigned)rx.desc_max, 512);
    cli_field(&OUT_CALL, "Bytes sent", "%u data, %u idle", (unsigned)spi_tx_task_data_bytes(),
              (unsigned)spi_tx_task_idle_bytes());
    cli_field(&OUT_CALL, "Short runs ignored", "%u", (unsigned)console_task_short_frames());
    cli_field(&OUT_CALL, "Too long, dropped", "%u (over %d bytes)", (unsigned)console_task_line_overlong(),
              GW_FRAME_MAX);
    cli_field(&OUT_CALL, "Time spent reading", "%u us (wraps)", (unsigned)console_task_line_drain_us());
}

/** @brief STAT USB: the port to the PC, and the control frames on it. @param[in] args  Unused. */
static void stat_usb(const CliCall *, const char *args)
{
    console_out_stats co;

    (void)args;
    console_out_get_stats(&co);
    cli_heading(&OUT_CALL, "USB");
    cli_field(&OUT_CALL, "Bytes from the PC", "%u (%u dropped by the core, queue full)",
              (unsigned)console_task_usb_rx_bytes(), (unsigned)console_task_usb_rx_dropped());
    cli_field(&OUT_CALL, "Frames dropped to the PC", "%u (PC slower than the line)",
              (unsigned)usb_tx_task_dropped());
    cli_field(&OUT_CALL, "Short writes resumed", "%u", (unsigned)usb_tx_task_short_writes());
    cli_field(&OUT_CALL, "Flushes, port closed", "%u", (unsigned)usb_tx_task_host_closed_flushes());
    cli_field(&OUT_CALL, "Too long, dropped", "%u (over %d bytes)", (unsigned)console_task_host_overlong(),
              GW_FRAME_MAX);
    cli_field(&OUT_CALL, "No buffer, bytes dropped", "%u", (unsigned)console_task_host_no_buffer());
    cli_field(&OUT_CALL, "Write time", "%u us for %u bytes (wraps)", (unsigned)usb_tx_task_write_us(),
              (unsigned)usb_tx_task_written_bytes());
    cli_field(&OUT_CALL, "Longest write", "%u us (%u over 20 ms)", (unsigned)usb_tx_task_write_max_us(),
              (unsigned)usb_tx_task_writes_slow());
    cli_field(&OUT_CALL, "Longest run of slow writes", "%u us (writes over 1 ms each)",
              (unsigned)usb_tx_task_slow_run_max_us());
    cli_field(&OUT_CALL, "Write sleeps", "%u after 0 taken, %u ring empty",
              (unsigned)usb_tx_task_zero_write_sleeps(), (unsigned)usb_tx_task_empty_sleeps());
    cli_field(&OUT_CALL, "Input handling time", "%u us (wraps)", (unsigned)console_task_host_input_us());
    cli_field(&OUT_CALL, "Longest gap between reads", "%u us (%u over 10 ms)",
              (unsigned)console_task_read_gap_max_us(), (unsigned)console_task_read_gaps_over_limit());
    cli_field(&OUT_CALL, "Control frames", "%u replies, %u logs, %u dropped", (unsigned)co.replies,
              (unsigned)co.logs, (unsigned)co.dropped);
    cli_field(&OUT_CALL, "Log level, stat push", "%u, every %u ms", (unsigned)g_console_out_log_level,
              (unsigned)g_console_out_stat_period_ms);
}

/** @brief STAT TCP: the remote link over WiFi. @param[in] args  Unused. */
static void stat_tcp(const CliCall *, const char *args)
{
    wifi_task_stats wf;

    (void)args;
    wifi_task_get_stats(&wf);
    cli_heading(&OUT_CALL, "TCP (remote link)");
    cli_field(&OUT_CALL, "Frames to the peer", "%u (%u bytes)", (unsigned)wf.frames_to_peer,
              (unsigned)wf.bytes_to_peer);
    cli_field(&OUT_CALL, "Frames from the peer", "%u", (unsigned)wf.frames_from_peer);
    cli_field(&OUT_CALL, "Frames dropped", "%u", (unsigned)wf.dropped_to_peer);
    cli_field(&OUT_CALL, "Connects", "%u peer, %u WiFi", (unsigned)wf.peer_connects,
              (unsigned)wf.wifi_connects);
    cli_field(&OUT_CALL, "Socket full", "%u %s", (unsigned)wf.send_full, cli_times((unsigned)wf.send_full));
    cli_field(&OUT_CALL, "Waited for line room", "%u %s", (unsigned)wf.line_full_waits,
              cli_times((unsigned)wf.line_full_waits));
    cli_field(&OUT_CALL, "Stalled peers dropped", "%u", (unsigned)wf.stalled_peers);
    cli_field(&OUT_CALL, "Send ring, most used", "%u of %u", (unsigned)wf.ring_high_water,
              (unsigned)wf.ring_size);
    cli_field(&OUT_CALL, "Too long, dropped", "%u (over %d bytes)", (unsigned)wf.overlong_from_peer,
              GW_FRAME_MAX);
    cli_field(&OUT_CALL, "No buffer, bytes dropped", "%u", (unsigned)wf.no_buffer_from_peer);
}

/** @brief STAT MEM: memory and how full the byte rings have been. @param[in] args  Unused. */
static void stat_mem(const CliCall *, const char *args)
{
    (void)args;
    cli_heading(&OUT_CALL, "Memory");
    cli_field(&OUT_CALL, "DMA memory (WiFi sends)", "%u free, least %u, margin %u%s",
              (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA), board_dma_least(), BOARD_DMA_MARGIN,
              (board_dma_least() < BOARD_DMA_MARGIN) ? " - BELOW (BUGS.md B2)" : "");
    cli_field(&OUT_CALL, "Internal heap", "%u free, %u lowest since the start",
              (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
              (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    cli_field(&OUT_CALL, "Line receive ring, most used", "%d of %d", ring_buffer_high_water(&g_rx_buffer),
              ring_buffer_size(&g_rx_buffer));
    cli_field(&OUT_CALL, "Line send ring, most used", "%d of %d", ring_buffer_high_water(&g_tx_buffer),
              ring_buffer_size(&g_tx_buffer));
    cli_field(&OUT_CALL, "USB send ring, most used", "%d of %d", ring_buffer_high_water(&g_usb_tx_buffer),
              ring_buffer_size(&g_usb_tx_buffer));
}

/** @brief STAT ALL: the frame counts and every group. @param[in] args  Unused. */
static void stat_all(const CliCall *, const char *args)
{
    stat_frames(NULL, args);
    stat_line(NULL, args);
    stat_usb(NULL, args);
    stat_tcp(NULL, args);
    stat_mem(NULL, args);
}

/**
 * @brief STAT alone. A program (COMMAND control frame) gets stat_raw(), always. A person
 *        gets the frame counts, with every group in the full view and a pointer to the
 *        groups in the short one.
 * @param[in] args  Unused (LINE, USB, TCP, MEM, ALL and RAW are sub-command rows).
 */
static void handle_stat(const CliCall *, const char *args)
{
    if (console_out_in_reply())
    {
        stat_raw(NULL, args);
        return;
    }
    if (cli_advanced())
    {
        stat_all(NULL, args);
        return;
    }
    stat_frames(NULL, args);
    console_out_println("More: STAT LINE, STAT USB, STAT TCP, STAT MEM, or STAT ALL. STATUS gives the verdict.");
}

/**
 * @brief FIRMWARE command: show what both slots hold, or (SWITCH) restart
 *        into the other one (../common/board.h).
 * @param[in] args  NULL / empty, or SWITCH.
 */
static void handle_firmware(const CliCall *, const char *args)
{
    char text[512];

    if (args == NULL || *args == '\0')
    {
        board_firmware_report(text, sizeof text);
        console_out_printf("%s", text);
        return;
    }
    if (strcasecmp(args, "SWITCH") != 0)
    {
        console_out_println("Usage: FIRMWARE [SWITCH]");
        cli_fail(&OUT_CALL);
        return;
    }
    if (board_firmware_switch(text, sizeof text) != 0)
    {
        console_out_printf("%s", text);
        cli_fail(&OUT_CALL);   /* board_firmware_switch said why */
        return;
    }
    console_out_printf("%s", text);
    console_out_flush();
    ESP.restart();
}

/**
 * @brief RESET command: restart the chip. The reply is closed and the USB
 *        ring drained first, so a host that asked through a control frame
 *        sees the answer.
 * @param[in] args  Rest of the line, or NULL.
 */
static void handle_reset(const CliCall *, const char *args)
{
    (void)args;
    console_out_println("Resetting...");
    console_out_flush();
    ESP.restart();
}

/**
 * @brief LOG command: show or set the log level (HDLCGW addition). The same
 *        level the LOG_LEVEL control frame sets; in DEBUG mode it only
 *        matters for TRACE, which is off unless asked for.
 * @param[in] args  0..5, or NULL / empty to show.
 */
static void handle_log(const CliCall *, const char *args)
{
    static const char *const NAMES[] = { "OFF", "ERROR", "WARN", "INFO", "DEBUG", "TRACE" };

    if (args != NULL && *args != '\0')
    {
        char *end = NULL;
        unsigned long value = strtoul(args, &end, 10);
        if (end == args || *end != '\0' || value > CONTROL_FRAME_LOG_TRACE)
        {
            console_out_println("Usage: LOG [0..5]");
            cli_fail(&OUT_CALL);
            return;
        }
        g_console_out_log_level = (uint8_t)value;
    }
    console_out_printf("Log level %u (%s)\r\n", (unsigned)g_console_out_log_level,
                       NAMES[g_console_out_log_level]);
}

/**
 * @brief INSPECT command: show the last frame received from the line.
 * @param[in] args  Rest of the line, or NULL.
 */
static void handle_inspect(const CliCall *, const char *args)
{
    int len;
    bool crc_good;
    const uint8_t *frame;

    if (args != NULL && strncasecmp(args, "BAD", 3) == 0)
    {
        /* HDLCGW addition: INSPECT BAD [n], the n-th newest frame that failed
         * its FCS (0..3, default 0); such frames are never forwarded to the
         * host and so cannot be seen any other way. */
        int index = 0;
        const char *rest = args + 3;

        while (*rest == ' ')
        {
            rest++;
        }
        if (*rest != '\0')
        {
            char *end = NULL;
            unsigned long value = strtoul(rest, &end, 10);
            if (end == rest || *end != '\0' || value > 3u)
            {
                console_out_println("Use INSPECT BAD [0..3], 0 = newest.");
                cli_fail(&OUT_CALL);
                return;
            }
            index = (int)value;
        }
        frame = console_task_last_bad_frame(index, &len);
        crc_good = false;
        if (len < 2)
        {
            console_out_printf("No bad frame %d received yet\r\n", index);
            return;
        }
        console_out_printf("Bad frame %d (0 = newest):\r\n", index);
        print_frame(frame, len, crc_good);
        return;
    }

    frame = console_task_last_frame(&len, &crc_good);
    if (len < 2)
    {
        console_out_println("No frame received yet");
        return;
    }
    print_frame(frame, len, crc_good);
}

/**
 * @brief DECODE command: build a frame from hex and show it; nothing is sent.
 * @param[in] args  Hex bytes, or NULL.
 */
static void handle_decode(const CliCall *, const char *args)
{
    uint8_t bytes[CMD_MAX_BYTES];
    uint8_t frame[CMD_MAX_BYTES + 2];
    int n = (args == NULL) ? -1 : parse_hex(args, bytes, CMD_MAX_BYTES);

    if (n <= 0)
    {
        console_out_println("Usage: DECODE <hex bytes>");
        cli_fail(&OUT_CALL);
        return;
    }
    int total = build_frame(bytes, n, frame);
    print_frame(frame, total, true);
}

/**
 * @brief EXIT command.
 * @param[in] args  Rest of the line, or NULL.
 */
static void handle_exit(const CliCall *, const char *args)
{
    (void)args;
    console_out_println("Exiting debug mode...");
    g_console_mode = CONSOLE_FORWARDING;
}

/**
 * @brief PACKETGEN command.
 * @param[in] args  Rest of the line, or NULL.
 */
static void handle_packet_gen(const CliCall *, const char *args)
{
    (void)args;
    if (console_out_in_reply())
    {
        /* A program has no keys to type and no ESC ESC ESC to get back. Refused HERE, by what
         * the command is: a check on the typed word (console_task.cpp has one) misses a
         * shortened PACKETGEN, which the engine accepts. */
        console_out_println("PACKETGEN is not available through a control frame; "
                            "use the text console.");
        cli_fail(&OUT_CALL);
        return;
    }
    console_out_println("Switching to Packet Generation mode...");
    console_out_println("Every character you type will generate an HDLC frame.");
    console_out_println("Press ESC three times to return to FORWARDING mode.");
    g_console_mode = CONSOLE_PACKET_GEN;
}

/**
 * @brief CLOCK command: run or stop the transmit clock. HDLCGW addition, not
 *        in RC422Dev; a quiet line is needed when a far end's receiver has to
 *        be tested without a continuous clock.
 * @param[in] args  ON, OFF, or NULL / empty to show the state.
 */
static void handle_clock(const CliCall *, const char *args)
{
    if (args == NULL || *args == '\0')
    {
        console_out_printf("Transmit clock is %s\r\n", spi_tx_task_clock_enabled() ? "ON" : "OFF");
    }
    else if (strcasecmp(args, "ON") == 0)
    {
        spi_tx_task_set_clock_enabled(true);
        console_out_println("Transmit clock ON: idle ones are clocked out between frames.");
    }
    else if (strcasecmp(args, "OFF") == 0)
    {
        spi_tx_task_set_clock_enabled(false);
        console_out_println("Transmit clock OFF: line quiet, frames wait until CLOCK ON.");
    }
    else
    {
        console_out_println("Invalid parameter. Use ON or OFF.");
        cli_fail(&OUT_CALL);
    }
}

/** @brief Print one text line from libhdlc on the console. */
static void print_text(const char *text)
{
    console_out_print(text);
}

/**
 * @brief RXDMA command: show the receive DMA descriptors. HDLCGW addition.
 * @param[in] args  Rest of the line, or NULL.
 */
static void handle_rxdma(const CliCall *, const char *args)
{
    (void)args;
    spi_rx_task_print_dma(print_text);
}

/* ------------------------------------------------------------ the table */

static void handle_help(const CliCall *, const char *args);

/** @brief The group headings of HELP ALL, in the order they are printed. */
enum
{
    G_START = 0,   /**< what a newcomer needs first */
    G_NET,         /**< WiFi and the TCP link */
    G_LINE,        /**< the synchronous line and what is seen on it */
    G_BENCH,       /**< sending test data, looking inside */
    G_BOARD        /**< the board itself */
};

static const char *const GROUPS[] = { "Start here", "WiFi and remote link", "Line", "Frames and bench tools",
                                      "Board", NULL };

// clang-format off
/* Row: name, group, flags, arguments, summary, long help, handler, sub-commands, run-time help.
 * Keep a summary under about 62 characters so a HELP line fits 80 columns. */

static const CliCommand WIFI_SUBS[] =
{
    { "JOIN",    0, 0,           "<name> <password>", "Store both, turn WiFi on, connect, say if it worked",
      "A name with spaces cannot be typed here: use SETUP.\nLeave the password out for an open network.",
      wifi_join, NULL, NULL },
    { "SETUP",   0, 0,           "",           "Scan, pick a network by number, type its password", NULL, wifi_setup, NULL, NULL },
    { "SCAN",    0, 0,           "",           "List the networks the board can see (a few seconds)", NULL, wifi_scan, NULL, NULL },
    { "STATUS",  0, 0,           "",           "State, name, IP, signal, then the TCP mode and MIRROR", NULL, wifi_status, NULL, NULL },
    { "ON",      0, 0,           "",           "Turn WiFi on: connect now and after every reset", NULL, wifi_on, NULL, NULL },
    { "OFF",     0, 0,           "",           "Turn WiFi off: radio down, frames stay on USB", NULL, wifi_off, NULL, NULL },
    { "CONNECT", 0, 0,           "",           "Drop the connection and connect again now", NULL, wifi_connect, NULL, NULL },
    { "SHOW",    0, 0,           "",           "Show the stored name and password (USB console only)", NULL, wifi_show, NULL, NULL },
    { "SSID",    0, 0,           "<name>",     "Store the network name only (up to 32 characters)", NULL, wifi_ssid, NULL, NULL },
    { "PASS",    0, CLI_LITERAL, "<password>", "Store the password only (up to 64; none: open network)", NULL, wifi_pass, NULL, NULL },
    { "CLEAR",   0, CLI_EXACT,   "",           "Erase all settings: WiFi off, no name, TCP off, MIRROR off", NULL, wifi_clear, NULL, NULL },
    CLI_END
};

static const CliCommand REMOTE_SUBS[] =
{
    { "SERVER", 0, 0, "[port]", "Wait for the host to dial in instead (default port 1362)", NULL, remote_server, NULL, NULL },
    { "OFF",    0, 0, "",       "No TCP; line frames go to USB", NULL, tcp_off, NULL, NULL },
    CLI_END
};

static const CliCommand TCP_SUBS[] =
{
    { "SERVER", 0, 0, "[port]",        "Accept one TCP peer (default port 1362, mDNS hdlcgw.local)", NULL, tcp_server, NULL, NULL },
    { "CLIENT", 0, 0, "<host> <port>", "Dial out to host:port, again every 5 s", NULL, tcp_client, NULL, NULL },
    { "OFF",    0, 0, "",              "No TCP; line frames go to USB", NULL, tcp_off, NULL, NULL },
    { "DEBUG",  0, 0, "",              "The peer socket, the buffers and the network stack's state", NULL, tcp_debug, NULL, NULL },
    CLI_END
};

static const CliCommand STAT_SUBS[] =
{
    { "LINE", 0, 0, "", "The line: bytes, overruns, gaps, what was sent", NULL, stat_line, NULL, NULL },
    { "USB",  0, 0, "", "The port to the PC and the control frames on it", NULL, stat_usb, NULL, NULL },
    { "TCP",  0, 0, "", "The remote link: frames, drops, connects", NULL, stat_tcp, NULL, NULL },
    { "MEM",  0, 0, "", "Memory, and how full the byte rings have been", NULL, stat_mem, NULL, NULL },
    { "ALL",  0, 0, "", "The frame counts and every group", NULL, stat_all, NULL, NULL },
    { "RAW",  0, 0, "", "The long-standing layout that programs read", NULL, stat_raw, NULL, NULL },
    CLI_END
};

static const CliCommand DEBUG_SUBS[] =
{
    { "HDLC", 0, 0, "ON|OFF", "Cut line bytes into frames while this console is open", NULL, debug_hdlc, NULL, NULL },
    { "ECHO", 0, 0, "ON|OFF", "Also print each good frame's bytes (or raw bytes, LOG 5)", NULL, debug_echo, NULL, NULL },
    CLI_END
};

static const CliCommand COMMANDS[] =
{
    /* Start here */
    { "SETUP",     G_START, CLI_SHORT, "", "Join a WiFi network step by step (pick it, type its password)",
      "Scans, lists the networks with numbers, asks which one and for its password, then joins.\n"
      "It asks questions, so it needs the text console.\n"
      "In one line instead: WIFI JOIN <name> <password>",
      wifi_setup, NULL, NULL },
    { "STATUS",    G_START, CLI_SHORT, "", "Health on one screen: line, WiFi, remote link, board",
      "Each row ends in OK, WAIT, PROBLEM or off (off: switched off by you, not a fault).\n"
      "The last line says Healthy, or names the first problem.\n"
      "In the full view (ADVANCED ON) each row gets a second line of counters.\n"
      "STAT has every counter.",
      handle_status, NULL, NULL },
    { "HELP",      G_START, CLI_SHORT, "[ALL|<command>]", "This list; HELP <command> or <command> ? explains one",
      "HELP ALL lists every command by group.\n"
      "HELP WIFI JOIN (or WIFI JOIN ?) explains a sub-command.\n"
      "A command can be shortened to a start that fits only one: STATU, ADV.\n"
      "RESET, DOWNLOAD and WIFI CLEAR cannot be undone and must be typed in full.",
      handle_help, NULL, NULL },
    { "ADVANCED",  G_START, CLI_SHORT, "[ON|OFF]", "Full view: HELP lists all; STATUS, STAT, INFO show more",
      "Every command works in both views; the view only changes what is shown.\n"
      "Not stored: after a restart the board is in the short view again.",
      handle_advanced, NULL, NULL },
    { "EXIT",      G_START, CLI_SHORT, "", "Leave the text console; frames pass PC to line again", NULL,
      handle_exit, NULL, NULL },

    /* WiFi and remote link */
    { "WIFI",      G_NET, CLI_SHORT, "", "The WiFi network: JOIN, SCAN, ON, OFF and more (WIFI ?)",
      "WIFI alone shows the state.\n"
      "Settings are kept in flash: they survive a reset and a new firmware.\n"
      "The radio is 2.4 GHz only: a 5 GHz network is never seen.\n"
      "Example: WIFI JOIN HomeNet my-password",
      wifi_status, WIFI_SUBS, NULL },
    { "REMOTE",    G_NET, CLI_SHORT | CLI_FREE, "<host> <port>", "Carry the HDLC frames over TCP to a host (an emulator)",
      "REMOTE alone shows the state.\n"
      "Stored: the board dials again after a reset, and again every 5 s until it gets through.\n"
      "Needs WiFi (SETUP or WIFI JOIN).\n"
      "Example: REMOTE 192.168.1.180 10362",
      handle_remote, REMOTE_SUBS, NULL },
    { "TCP",       G_NET, 0, "", "The remote link by its first names: SERVER, CLIENT, OFF",
      "TCP alone shows the state.\n"
      "The TCP stream carries RFC 1662 frames with FCS, like USB; commands stay on USB.",
      wifi_status, TCP_SUBS, NULL },
    { "MIRROR",    G_NET, 0, "[ON|OFF]", "With a TCP peer on, send line frames to USB as well", NULL,
      handle_mirror, NULL, NULL },
    { "WIRELESS",  G_NET, 0, "[ON|OFF]", "The TCP peer replaces the cable: USB frames go to the peer",
      "Frames from USB go to the peer and the peer's frames come out on USB; the line is unused.",
      handle_wireless, NULL, NULL },

    /* Line */
    { "BAUD",      G_LINE, CLI_SHORT, "[<bit/s>|MAX|DEFAULT]", "Show or set the speed this board sends at (stored)", NULL,
      handle_baud, NULL, baud_help },
    { "CLOCK",     G_LINE, 0, "[ON|OFF]", "Run or stop the transmit clock (OFF makes the line quiet)",
      "With the clock off, frames wait until CLOCK ON.",
      handle_clock, NULL, NULL },
    { "LOOPBACK",  G_LINE, 0, "[ON|OFF]", "Send what comes from the line straight back out", NULL,
      handle_loopback, NULL, NULL },
    { "STAT",      G_LINE, 0, "", "Counters: frames, line, USB, TCP, memory (STAT ?)",
      "STAT alone: the frame counts; in the full view (ADVANCED ON) every group as well.\n"
      "A program that asks through a command frame always gets the STAT RAW text.",
      handle_stat, STAT_SUBS, NULL },
    { "INSPECT",   G_LINE, 0, "[BAD [0..3]]", "Show the last frame from the line, or a recent bad one",
      "INSPECT BAD shows the newest frame that failed its check, BAD 1..3 older ones.\n"
      "Bad frames are never passed on, so this is the only way to see one.",
      handle_inspect, NULL, NULL },
    { "DEBUG",     G_LINE, 0, "", "Show frames and line data on this console (DEBUG ?)",
      "DEBUG alone shows both switches.\n"
      "Neither lets frames pass to or from the PC: EXIT does that.",
      handle_debug, DEBUG_SUBS, NULL },
    { "LOG",       G_LINE, 0, "[0..5]", "Log level: 0 off, 1 error, 2 warn, 3 info, 4 debug, 5 trace", NULL,
      handle_log, NULL, NULL },

    /* Frames and bench tools */
    { "F",         G_BENCH, 0, "[<hex bytes>]", "Send an HDLC frame, check bytes added; F alone: a test frame",
      "Example: F 01 3F 00 64\nF alone sends address 55, control 00 and the letters A to T.",
      handle_frame, NULL, NULL },
    { "SEND",      G_BENCH, 0, "<hex bytes>", "Send raw bytes on the line, no framing", NULL, handle_send, NULL, NULL },
    { ".",         G_BENCH, 0, "[count]", "Send the bytes 0, 1, 2 ... (10 of them when no count is given)", NULL,
      handle_send_debug, NULL, NULL },
    { "DECODE",    G_BENCH, 0, "<hex bytes>", "Decode a frame and show it; nothing is sent", NULL, handle_decode, NULL, NULL },
    { "DUMP",      G_BENCH, 0, "", "Print the bytes waiting in the receive buffer", NULL, handle_dump, NULL, NULL },
    { "CLEAR",     G_BENCH, 0, "", "Empty the receive buffer", NULL, handle_clear, NULL, NULL },
    { "PACKETGEN", G_BENCH, 0, "", "Every key typed becomes a frame; ESC ESC ESC ends it", NULL, handle_packet_gen, NULL, NULL },
    { "RXDMA",     G_BENCH, 0, "", "Dump the receive DMA ring", NULL, handle_rxdma, NULL, NULL },
    { "TASK",      G_BENCH, 0, "", "The running tasks: state, priority, free stack, CPU time", NULL, handle_task, NULL, NULL },

    /* Board */
    { "INFO",      G_BOARD, CLI_SHORT, "", "Firmware build, restart reason, clock, chip and memory",
      "The full view (ADVANCED ON) adds the SDK versions, the lowest memory seen and the network lines.",
      handle_info, NULL, NULL },
    { "TZ",        G_BOARD, CLI_SHORT, "[<posix zone>|DEFAULT]", "Time zone for the date and time (stored; default CET)",
      "A POSIX zone text. Example: TZ CET-1CEST,M3.5.0,M10.5.0/3\n"
      "The time itself comes from the network (NTP) once WiFi is up. Shared with XMSGGW.",
      handle_tz, NULL, NULL },
    { "RESET",     G_BOARD, CLI_SHORT | CLI_EXACT, "", "Restart the board", NULL, handle_reset, NULL, NULL },
    { "DOWNLOAD",  G_BOARD, CLI_SHORT | CLI_EXACT, "", "Restart ready for new firmware over USB, no button needed",
      "The board then shows as USB 303A:0002 until new firmware is written and it is reset.",
      handle_download, NULL, NULL },
    { "FIRMWARE",  G_BOARD, 0, "[SWITCH]", "Show both firmware slots, or restart into XMSGGW", NULL,
      handle_firmware, NULL, NULL },
    { "UPDATE",    G_BOARD, 0, "", UPDATE_SUMMARY, UPDATE_DETAIL, update_show, UPDATE_SUBS, NULL },
    { "CORES",     G_BOARD, 0, "[FLOAT|LINE1|LINE0|DEFAULT]", "Which CPU core the tasks run on (two-core chips)",
      "A new setting is used after RESET. CORES alone explains each choice.",
      handle_cores, NULL, NULL },
    { "BLINK",     G_BOARD, 0, "[VERYSLOW|SLOW|FAST|VERYFAST|ON|OFF]", "Blink the board's own LED, to tell boards apart", NULL,
      handle_blink, NULL, NULL },
    CLI_END
};
// clang-format on

/** @brief HDLCGW's one table of commands (libxmsg cli/cli.h). */
static const CliTable TABLE = { COMMANDS, GROUPS, false };

/** @brief The table's place in the list. The only RAM the command engine costs here: the
 *         list itself is const, and so are the table and every row. */
static CliNode g_table_node = { &TABLE, NULL };

/** @brief HDLCGW's commands as the engine reads them: a list of one table. XMSGGW's list has
 *         several (the telnet console's own commands come first there). */
static const CliSet COMMAND_SET = {
    "HDLCGW",
    "HELP <command>, or <command> ?   explains one command, with an example\n"
    "ADVANCED ON                      adds the bench and fault-finding commands\n"
    "First time: SETUP, then STATUS.",
    "the USB console",
    &g_table_node,
};

/**
 * @brief HELP command: the list, or one command (the engine writes all of it from the rows).
 * @param[in] call  Who asks: the engine's own call, so the view and the rights are the same.
 * @param[in] args  Nothing, ALL, or a command and its sub-command.
 */
static void handle_help(const CliCall *call, const char *args)
{
    cli_help(call, args);
}

size_t commands_state_text(char *text, size_t cap)
{
    wifi_task_summary w;
    host_state s;
    size_t n;

    wifi_task_get_summary(&w);
    s.wifi_on = w.wifi_on;
    s.ssid = w.ssid;
    s.wifi_state = w.wifi_state;
    s.ip = w.wifi_connected ? w.ip : "";   /* the summary says "none" for STATUS; here none is empty */
    s.rssi = w.wifi_connected ? w.rssi : 0;
    s.hostname = w.hostname;
    s.baud = spi_tx_task_bit_rate();
    s.log_level = g_console_out_log_level;
    n = host_state_text(&s, text, cap);

    /* HDLCGW's own: the TCP link that carries line frames to another program or gateway. */
    n = control_frame_line_int(text, cap, n, "wifi_reason", (long)w.reason);
    n = control_frame_line(text, cap, n, "tcp",
                           (w.tcp_mode == WIFI_TASK_TCP_SERVER)   ? "server"
                           : (w.tcp_mode == WIFI_TASK_TCP_CLIENT) ? "client"
                                                                  : "off");
    n = control_frame_line_int(text, cap, n, "tcp_port", (w.tcp_mode != WIFI_TASK_TCP_OFF) ? (long)w.port : 0L);
    n = control_frame_line(text, cap, n, "tcp_host", (w.tcp_mode == WIFI_TASK_TCP_CLIENT) ? w.host : "");
    n = control_frame_line(text, cap, n, "tcp_listening",
                           (w.tcp_mode == WIFI_TASK_TCP_SERVER && w.listening) ? "yes" : "no");
    n = control_frame_line(text, cap, n, "tcp_connected", w.peer_connected ? "yes" : "no");
    n = control_frame_line(text, cap, n, "tcp_peer", w.peer_connected ? w.peer : "");
    n = control_frame_line(text, cap, n, "mirror", w.mirror ? "on" : "off");
    n = control_frame_line(text, cap, n, "wireless", w.wireless ? "on" : "off");
    return n;
}

bool commands_process(char *line)
{
    /* Whoever reaches this console holds the USB cable or the PC program on it: the
     * administrator, on the local console. The view is the one ADVANCED set. */
    CliCall call = { &COMMAND_SET, NULL, out_print,
                     (uint8_t)(CLI_CALL_ADMIN | CLI_CALL_LOCAL | (cli_advanced() ? CLI_CALL_FULL : 0u)),
                     &g_line_failed };

    g_line_failed = false;
    (void)cli_run(&call, line);
    return !g_line_failed;
}
