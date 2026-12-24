/**************************************************************************
** UPDATE - the other firmware, fetched from GitHub over WiFi            **
**                                                                       **
** Ronny (2026-12-21) wants the board to fetch its firmware from GitHub  **
** itself. His decisions, 2026-12-23:                                    **
**  - a firmware fetches the file for the OTHER slot only. A running     **
**    firmware cannot write over itself and the board has no third slot  **
**    (board.h), and the board never changes firmware by itself: what    **
**    was fetched starts only when somebody says FIRMWARE SWITCH;        **
**  - the flash layout got bigger slots for it (board.cpp,               **
**    SLOT_SIZE_NOW): XMSGGW with this code was 105 percent of the old.  **
**                                                                       **
** Where the files are: the project's GitHub Pages site, the folder the  **
** browser flash page uses. The release build (.github/workflows/        **
** firmware.yml) puts there, for every release:                          **
**                                                                       **
**   firmware.txt             the list, see below                        **
**   HDLCGW-esp32s2.bin  HDLCGW-esp32s3.bin                              **
**   XMSGGW-esp32s2.bin  XMSGGW-esp32s3.bin                              **
**                                                                       **
** firmware.txt is plain text, one thing per line:                       **
**                                                                       **
**   version 0.4.0                                                       **
**   HDLCGW-esp32s2.bin 1057767 <the file's SHA-256, 64 hex digits>      **
**   ...                                                                 **
**                                                                       **
** How the board knows the file is the real one, in the order checked:   **
**  1. the connection is HTTPS and the server's certificate is checked   **
**     against the chip library's list of trusted authorities            **
**     (esp_crt_bundle), so it is GitHub that answers;                   **
**  2. the file's length and SHA-256 must be the ones in firmware.txt    **
**     (libxmsg's auth_sha256), so nothing was lost or cut on the way;   **
**  3. the chip library reads the written slot back and checks that it   **
**     is a whole firmware for THIS chip (esp_ota_end, board.cpp).       **
** The files are not signed with a key of our own: who can change the    **
** GitHub Pages site can change both the file and its checksum.          **
**                                                                       **
** Measured on an ESP32-S3 running HDLCGW, 2026-12-23: one such          **
** connection took 657 ms and about 70 KB of internal RAM at its worst   **
** (159 KB free before, 89 KB at the lowest). Not measured on an S2.     **
**                                                                       **
** Two files: update.cpp is the logic and the UPDATE commands, built on  **
** the PC for the tests; update_http.cpp is the HTTPS connection, chip   **
** calls only.                                                           **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#ifndef UPDATE_H
#define UPDATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "libxmsg/cli/cli.h"

/** The folder on GitHub Pages the list and the files are read from. */
#define UPDATE_BASE "https://retrocorelabs.github.io/HDLCGW/flash/"

/** The list's name there. */
#define UPDATE_LIST "firmware.txt"

/** Most bytes of the list that are read; the rest is not looked at. */
#define UPDATE_LIST_MAX 1024u

/** Stack of the task that does the work, bytes. Measured on an S3: the connection alone used
 *  3280 (2026-12-23), UPDATE CHECK with its list buffer 4760 and a whole UPDATE GET (the
 *  SHA-256 and the flash writes on top) 4860 (2026-12-24, release 0.4.0, 1392512 bytes in
 *  7 s). Not measured on an S2, so the room stays. */
#define UPDATE_STACK 12288u

/** Bytes read from the network and written to the flash at a time. */
#define UPDATE_CHUNK 2048u

/** One file of the list. */
typedef struct
{
    char name[40];        /**< "XMSGGW-esp32s3.bin" */
    uint32_t size;        /**< bytes */
    uint8_t sha256[32];   /**< the file's SHA-256 */
} update_file;

/**
 * @brief Read the release's version out of the list.
 * @param[in]  list     The list's text, NUL-terminated.
 * @param[out] version  The version, "0.4.0".
 * @param[in]  cap      Room in version.
 * @return true when the list has a version line.
 */
bool update_list_version(const char *list, char *version, size_t cap);

/**
 * @brief Find one file in the list.
 * @param[in]  list  The list's text, NUL-terminated.
 * @param[in]  name  The file's name.
 * @param[out] out   Its line.
 * @return true when the list has a whole, well-formed line for it.
 */
bool update_list_find(const char *list, const char *name, update_file *out);

/**
 * @brief The UPDATE commands, the same rows for both firmwares: one table row
 *        `{ "UPDATE", <group>, 0, "", UPDATE_SUMMARY, UPDATE_DETAIL, update_show, UPDATE_SUBS, NULL }`
 *        in each firmware's table.
 */
extern const CliCommand UPDATE_SUBS[];

/** The UPDATE row's one-line text and its HELP text. */
#define UPDATE_SUMMARY "The other firmware from GitHub over WiFi (UPDATE ?)"
#define UPDATE_DETAIL                                                                         \
    "UPDATE CHECK asks GitHub what the newest release is. UPDATE GET fetches the other\n"     \
    "firmware into its slot; this one keeps running. FIRMWARE SWITCH then starts it.\n"       \
    "UPDATE alone shows how far a fetch is, or how the last one went. WiFi must be joined."

/**
 * @brief UPDATE alone: how far the work is, or how the last one went.
 * @param[in] call  Where the text goes.
 * @param[in] args  Unused.
 */
void update_show(const CliCall *call, const char *args);

/**
 * @brief The work itself, start to end; returns when it is done. The task made by UPDATE
 *        CHECK and UPDATE GET runs it; the PC tests call it directly.
 */
void update_run(void);

/* ---- the network, update_http.cpp on the chip, a scripted stand-in in the tests ---- */

/**
 * @brief Open one file over HTTPS and read the answer's first line and headers.
 * @param[in]  url     The whole address.
 * @param[out] status  The web server's answer, 200 when it has the file.
 * @param[out] length  The file's length as the server gives it; -1 when it does not say.
 * @return 0 open (close it with update_http_close); else the chip library's error number,
 *         nothing is open.
 */
int update_http_open(const char *url, int *status, int64_t *length);

/**
 * @brief Read the next bytes of the open file.
 * @return Bytes read; 0 at the end; below 0 when the connection broke.
 */
int update_http_read(uint8_t *buf, int cap);

/** @brief Close the open file. Safe when none is open. */
void update_http_close(void);

#endif /* UPDATE_H */
