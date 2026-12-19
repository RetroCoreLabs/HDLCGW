/**************************************************************************
** CORES - which CPU core each task runs on (ESP32-S3 has two, S2 one)   **
**                                                                       **
** The ESP32-S3 has two cores. The WiFi driver, the network stack and    **
** the timer task are fixed on core 0 by the Arduino core's build (verified in **
** its sdkconfig: CONFIG_ESP_WIFI_TASK_PINNED_TO_CORE_0, CONFIG_LWIP_    **
** TCPIP_TASK_AFFINITY_CPU0, CONFIG_ESP_TIMER_TASK_AFFINITY_CPU0), and   **
** the Arduino loop task runs on core 1. Our own tasks were created with **
** xTaskCreate, which lets FreeRTOS put each on either core.             **
**                                                                       **
** This file says where each of OUR tasks goes, for three settings. The  **
** setting is stored (board.h: board_cores) and read when the tasks are  **
** made, so a change takes effect after RESET: a task's core cannot be   **
** changed while it runs (not verified; the tasks are made once).        **
**                                                                       **
**   FLOAT   no pinning: FreeRTOS chooses. What the firmware did until   **
**           this file existed.                                          **
**   LINE1   the line (SPI rx, SPI tx, the node) on core 1, everything   **
**           else on core 0 with WiFi. Meant for WiFi in use: the line   **
**           is kept away from the WiFi interrupts. NOT MEASURED on an   **
**           S3 yet.                                                     **
**   LINE0   the line on core 0, everything else on core 1. Meant for    **
**           WiFi off. NOT MEASURED on an S3 yet.                        **
**                                                                       **
** On a chip with one core every task goes to core 0 whatever the        **
** setting says.                                                         **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#ifndef CORES_H
#define CORES_H

#include <stddef.h>
#include <string.h>
#include <strings.h>

/** The tasks, by what they do. */
typedef enum
{
    CORE_ROLE_LINE_RX = 0,   /**< SPI receive: the line, hard real time */
    CORE_ROLE_LINE_TX,       /**< SPI transmit */
    CORE_ROLE_NODE,          /**< the XMSG node (XMSGGW) */
    CORE_ROLE_CONSOLE,       /**< the USB console */
    CORE_ROLE_USB_TX,        /**< USB output */
    CORE_ROLE_NETWORK,       /**< WiFi, telnet, the WiFi LED */
    CORE_ROLES
} core_role;

/** The settings. The numbers are stored; do not renumber. */
typedef enum
{
    CORES_FLOAT = 0,
    CORES_LINE1 = 1,
    CORES_LINE0 = 2,
    CORES_MODES
} core_mode;

/** "Let FreeRTOS choose" (the caller turns this into tskNO_AFFINITY). */
#define CORE_ANY (-1)

/** Compile-time default of the setting; override with -DBOARD_CORES_DEFAULT=CORES_LINE1. */
#ifndef BOARD_CORES_DEFAULT
#define BOARD_CORES_DEFAULT CORES_FLOAT
#endif

/**
 * @brief The core a task is made on.
 * @param[in] mode   The setting; a value outside the list means FLOAT.
 * @param[in] role   What the task does.
 * @param[in] cores  How many cores the chip has (SOC_CPU_CORES_NUM).
 * @return 0, 1 or CORE_ANY.
 */
static inline int cores_pick(int mode, int role, int cores)
{
    int line;
    if (cores < 2)
    {
        return 0;   /* one core: nothing to choose */
    }
    if (mode != CORES_LINE1 && mode != CORES_LINE0)
    {
        return CORE_ANY;
    }
    line = (mode == CORES_LINE1) ? 1 : 0;
    if (role == CORE_ROLE_LINE_RX || role == CORE_ROLE_LINE_TX || role == CORE_ROLE_NODE)
    {
        return line;
    }
    return 1 - line;
}

/** @brief The setting's name as typed and shown: FLOAT, LINE1 or LINE0 ("?" for a bad value). */
static inline const char *cores_name(int mode)
{
    switch (mode)
    {
    case CORES_FLOAT: return "FLOAT";
    case CORES_LINE1: return "LINE1";
    case CORES_LINE0: return "LINE0";
    default:          return "?";
    }
}

/** @brief The setting for a typed name (any case), or -1. */
static inline int cores_parse(const char *text)
{
    for (int m = 0; m < CORES_MODES; m++)
    {
        if (text != NULL && strcasecmp(text, cores_name(m)) == 0)
        {
            return m;
        }
    }
    return -1;
}

#endif /* CORES_H */
