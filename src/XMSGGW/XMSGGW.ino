/**************************************************************************
** XMSGGW - an XMSG node for a Norsk Data machine, on an ESP32-S2        **
**                                                                       **
** The same board and line as HDLCGW (synchronous HDLC through the SPI   **
** line tasks in libhdlc), but instead of passing frames to a PC it runs **
** the XMSG node itself with libxmsg: LAPB to the machine, then (later)  **
** terminal sessions for telnet users and COSMOS file access.            **
**                                                                       **
** The task layout and the USB port are HDLCGW's (Ronny, 2026-11-09:     **
** "copy the console code structure from hdlcgw"): the port carries     **
** RFC 1662 control frames to a host program (HELLO, COMMAND, LOG, STAT, **
** EVENT), and three ESC presses open a text console. A file-transfer    **
** worker task is planned next to the node task once FTP is ready.      **
**                                                                       **
** Tasks (priority, stack in bytes):                                     **
**   SPI rx   24  2048  line receive, above the WiFi driver (HDLCGW T3)  **
**   SPI tx    8  2048  line transmit                                    **
**   Node      4  8192  libhdlc decoder + libxmsg node, owns the line    **
**   Console   2  4096  USB input: control frames, text console          **
**   USB tx    1  2048  USB output ring to the host                      **
**   Telnet    1  6144  WiFi station, telnet user <-> terminal session   **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#include <Arduino.h>

/* Arduino's loop task: 8192 by default, but loop() only calls board_tick once a
 * second and left 6488 bytes untouched (TASK, 2026-11-23). The rest is internal
 * RAM the WiFi radio needs (docs/MEMORY-MAP.md, defect B2). */
SET_LOOP_TASK_STACK_SIZE(3 * 1024);
/* arduino-cli finds a library only by a header included from the sketch. */
#include <libhdlc.h>
#include <libxmsg.h>

#include "libhdlc/esp32s2/line_log.h"
#include "libhdlc/esp32s2/spi_rx_task.h"
#include "libhdlc/esp32s2/spi_tx_task.h"

#include "../common/console_out.h"
#include "console_task.h"
#include "node_task.h"
#include "settings.h"
#include "../common/board.h"
#include "telnet_task.h"
#include "ftp_server.h"
#include "sintran_accounts.h"
#include "../common/usb_rx.h"
#include "../common/usb_tx_task.h"

/** @brief Error text from the line tasks before the console is up:
 *         straight to USB serial. */
static void line_error_early(const char *text)
{
    Serial.println(text);
}

/** @brief Error text from the line tasks once the console is up: a log line. */
static void line_error(const char *text)
{
    console_out_log(CONTROL_FRAME_LOG_ERROR, "%s", text);
}

/**
 * @brief Start-up: USB port, line, node, then the tasks.
 *
 * As in HDLCGW the line and the link start at power-up whether or not a PC
 * has the USB port open (a gateway in a cabinet runs with no PC). The text
 * banner is seen only by a host already connected at boot; a host program
 * gets the same news as a BOOT event.
 */
void setup(void)
{
    uint32_t rate;

#if !USB_RX_DIRECT
    Serial.setRxBufferSize(8192);
#endif
    /* First: the firmware LEDs, the firmware select button (it may restart
     * the board into HDLCGW) and the settings both firmwares share. */
    board_start(BOARD_FW_XMSGGW, XMSGGW_VERSION);
    Serial.begin(115200);
    usb_rx_begin();
    Serial.println("XMSGGW version " XMSGGW_VERSION);

    line_log_set_error(line_error_early);
    spi_tx_task_init();
    spi_rx_task_init();
    rate = board_rate_start();   /* shared with HDLCGW (../common/board.h); within this chip's limits */
    spi_tx_task_set_bit_rate(rate);
    usb_tx_task_init(4096, true);   /* command answers only: see usb_tx_task.h */
    console_out_init();
    line_log_set_error(line_error);
    node_task_init();
    telnet_task_init();
    if (sintran_accounts_init() != 0 || ftp_server_init() != 0)
    {
        console_out_log(CONTROL_FRAME_LOG_ERROR, "FTP: no memory; the FTP server will not run");
    }
    console_out_event(CONTROL_FRAME_EVENT_BOOT, "XMSGGW version " XMSGGW_VERSION);

    /* Line stacks and priorities are HDLCGW's measured ones (HDLCGW.ino).
     * The node task sits below the line and above the console: frames off
     * the line must be decoded before the 4 KB receive ring fills, and a
     * slow USB host must never delay LAPB. Its 8 KB stack is a first guess;
     * STAT and TASK show what it has used. */
    board_task_create(spi_rx_task_run, "SPI rx", 2048, NULL, 24, CORE_ROLE_LINE_RX);
    board_task_create(spi_tx_task_run, "SPI tx", 2048, NULL, 8, CORE_ROLE_LINE_TX);
    /* 6144: TASK showed about 1.9 KB used of 12288 after start, the default-admin
     * PBKDF2 and a refused FTP login (2026-11-23, docs/MEMORY-MAP.md); not yet
     * measured under a CONNECT-TO session or a file transfer, hence the wide margin. */
    board_task_create(node_task_run, "Node", 6144, NULL, 4, CORE_ROLE_NODE);   /* + the console (gw_console.h): PBKDF2, the command line */
    board_task_create(console_task_run, "Console", 4096, NULL, 2, CORE_ROLE_CONSOLE);
    board_task_create(usb_tx_task_run, "USB tx", 2048, NULL, 1, CORE_ROLE_USB_TX);
    /* WiFi and telnet at the lowest level, as HDLCGW's WiFi task: a slow
     * network must never cost line bytes. 6 KB is a first guess; TASK shows
     * what it uses. */
    board_task_create(telnet_task_run, "Telnet", 6144, NULL, 1, CORE_ROLE_NETWORK);
}

/** @brief Arduino main loop. Everything runs in the tasks; this only sleeps. */
void loop(void)
{
    static bool dma_warned = false;

    vTaskDelay(pdMS_TO_TICKS(1000));
    board_tick(millis());
    /* Once per start: the radio's memory fell under the margin (defect B2). */
    if (!dma_warned && board_dma_least() < BOARD_DMA_MARGIN)
    {
        dma_warned = true;
        console_out_log(CONTROL_FRAME_LOG_WARN, "DMA memory fell to %u bytes, under the %u margin: "
                        "WiFi sending can stop (docs/MEMORY-MAP.md)", board_dma_least(), BOARD_DMA_MARGIN);
    }
}
