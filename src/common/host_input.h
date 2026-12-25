/**************************************************************************
** HOST_INPUT - what the PC sends on the USB port, for both firmwares     **
**                                                                        **
** One copy of everything HDLCGW and XMSGGW did the same way with the     **
** bytes a PC sends: reading them in blocks (usb_rx), the three uses of   **
** the port (frames, text console, HDLCGW's packet generator), control    **
** frames (HELLO, COMMAND, STATE, LOG_LEVEL, STAT_PUSH, PING), the        **
** ESC ESC ESC hatch that opens the text console for a person, the line   **
** editor that takes the answers to the board's questions (WiFi network,  **
** node number) and, in HDLCGW, the command lines; what happens when the  **
** PC closes the port; the STAT push timer; and the timing of the reads.  **
**                                                                        **
** What differs is in a table each firmware fills in (host_input_config): **
** what it can do (the HELLO "caps"), how a command line is run, what a   **
** frame that is not a control frame is for (HDLCGW: onto the line;       **
** XMSGGW: nothing, counted), and where the keys of the text console go   **
** (HDLCGW: this file's line editor; XMSGGW: its shared console, which    **
** telnet users get too).                                                 **
**                                                                        **
** Until 2026-12-25 this was written twice, in each firmware's            **
** console_task.cpp. PC tests: tests/test_host_input.cpp.                 **
**                                                                        **
** Ronny Hansen                                                           **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen          **
***************************************************************************/

#ifndef HOST_INPUT_H
#define HOST_INPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board.h"

/** What the USB serial port is used for right now. */
typedef enum
{
    CONSOLE_FORWARDING,   /**< default: frames. Control frames for the firmware; in HDLCGW every
                               other frame goes onto the line */
    CONSOLE_DEBUG,        /**< text console for a person; opened with ESC ESC ESC */
    CONSOLE_PACKET_GEN    /**< HDLCGW only: every host keystroke becomes a byte-stuffed frame
                               back to the host; ESC ESC ESC returns to CONSOLE_FORWARDING */
} console_mode;

extern console_mode g_console_mode;   /**< current port use */

/** What a firmware gives host_input_init(). Kept, so it must stay valid (a static). */
typedef struct
{
    /** The "caps=" value of HELLO_REPLY: what this firmware answers ("cmd,log,stat,..."). */
    const char *caps;
    /** The "build=" value of HELLO_REPLY: the firmware's own __DATE__ " " __TIME__. */
    const char *build;
    /** Longest command line, typed or in a COMMAND frame; a longer COMMAND frame gets a NAK. */
    int line_max;
    /** Printed when ESC ESC ESC opens the text console (may hold several lines). */
    const char *banner;
    /** The questions asked when the text console opens and something is missing (board.h). */
    const board_ask_ops *ask;
    /** Run one command line; the line may be changed while it is taken apart.
     *  @return true when it was carried out (the reply's ERROR flag). */
    bool (*run_line)(char *line);
    /** The firmware's STATE lines. @return Bytes written to text. */
    size_t (*state_text)(char *text, size_t cap);
    /** A COMMAND frame's line that may not run from a frame: print why and return true.
     *  NULL: every line may run. */
    bool (*command_refused)(const char *line);
    /** A complete frame from the PC that is not a control frame. NULL: this firmware has no
     *  use for one; it is counted (host_input_dropped()). */
    void (*data_frame)(const uint8_t *frame, int len);
    /** The text console is open and no question is waiting: show the prompt, or hand the
     *  port to the firmware's own console. */
    void (*console_ready)(void);
    /** Print the prompt (after a command line, or after a line that was too long). */
    void (*prompt)(void);
    /** A key typed in the text console while no question is waiting. NULL: this file's line
     *  editor takes it and runs the line with run_line. */
    void (*typed)(char c);
    /** A byte from the PC while the port is CONSOLE_PACKET_GEN. NULL: dropped. */
    void (*other_mode)(uint8_t c);
    /** The PC closed the port or the cable went, before this file's own clean-up. NULL: none. */
    void (*host_lost)(void);
} host_input_config;

/**
 * @brief Take the firmware's table and get the buffers (PSRAM first, the heap otherwise).
 *        Before the first host_input_pass().
 * @param[in] config  The firmware's table; must stay valid.
 */
void host_input_init(const host_input_config *config);

/**
 * @brief From the task that owns the port, once before its loop: start with a clean frame
 *        decoder and listen for "the PC closed the port" and "the core dropped bytes".
 */
void host_input_begin(void);

/**
 * @brief One pass: read what the PC sent (at most 256 bytes, so the caller's other work is
 *        never held off) and act on it. Also measures the time between two reads.
 */
void host_input_pass(void);

/**
 * @brief Once per loop pass: a PC that closed the port turns log and stat push off and
 *        empties the USB send ring; the STAT push timer.
 */
void host_input_housekeeping(void);

/**
 * @brief Tell the host that g_console_mode has changed (a MODE_CHANGE event); back in
 *        frames the frame decoder starts clean. host_input_pass() calls it for a change made
 *        by something it ran; a firmware calls it for a change it makes at another time.
 */
void host_input_mode_changed(void);

/**
 * @brief WIFI SETUP: ask for the WiFi network now (board_ask_wifi).
 * @return true when the question is open; false outside the text console.
 */
bool host_input_wifi_setup(void);

/** @brief Whether a person has the text console (for common/console_out.h). */
bool host_input_text_console(void);

/** @brief Bytes read from the USB port since boot, in every mode. */
uint32_t host_input_usb_rx_bytes(void);

/** @brief Bytes the Arduino core dropped from USB input because its queue was full. */
uint32_t host_input_usb_rx_dropped(void);

/** @brief Frames from the PC longer than GW_FRAME_MAX, dropped. */
uint32_t host_input_overlong(void);

/** @brief Bytes from the PC dropped because the frame decoder has no buffer. */
uint32_t host_input_no_buffer(void);

/** @brief Frames from the PC that were no control frame, in a firmware with no use for one. */
uint32_t host_input_dropped(void);

/** @brief Longest time between two reads of the port since boot, microseconds. */
uint32_t host_input_read_gap_max_us(void);

/** @brief Times since boot that two reads of the port were more than 10 ms apart. */
uint32_t host_input_read_gaps_over_limit(void);

/** @brief Microseconds spent in host_input_pass() since boot; wraps, read as a delta. */
uint32_t host_input_us(void);

#endif /* HOST_INPUT_H */
