# Installing the firmware

The board holds both firmwares at once, each in a slot of its own, and starts one of them. This
page says where each one goes, how to put them there (from a release, from the browser, or built
from source), how to switch between them, and what keeps the settings safe.

<!-- contents: written by src/tools/gen_toc.py, do not edit by hand -->
**Contents**

- [The two slots](#the-two-slots)
- [Settings: shared and kept](#settings-shared-and-kept)
- [The first start: missing settings are asked for](#the-first-start-missing-settings-are-asked-for)
- [Switching between them](#switching-between-them)
- [Installing from a release](#installing-from-a-release)
- [Installing from the browser](#installing-from-the-browser)
- [Updating over WiFi (UPDATE)](#updating-over-wifi-update)
- [Building from source](#building-from-source)

<!-- /contents -->

## The two slots

The flash is 4 MB and uses the ESP32 core's `min_spiffs` partition table, the same on both
boards (S2 Mini and S3 Mini):

| Flash address | Size | What is there |
|---|---|---|
| `0x1000` (S2), `0x0` (S3) | | Bootloader |
| `0x8000` | | Partition table |
| `0x9000` | 20 KB | **Settings** (the `nvs` partition): one place for both firmwares |
| `0xe000` | 8 KB | Which slot starts (`otadata`) |
| `0x10000` | 1920 KB | **Slot 1: HDLCGW** (`app0`) |
| `0x1F0000` | 1920 KB | **Slot 2: XMSGGW** (`app1`) |
| `0x3D0000` | 128 KB | Unused (`spiffs`) |
| `0x3F0000` | 64 KB | Crash dump (`coredump`) |

**Boards flashed before December 2026 have another layout** (the core's default table: slots
of 1280 KB, slot 2 at `0x150000`). The slots grew because a firmware that can fetch the other
one from GitHub ([`UPDATE`](#updating-over-wifi-update)) does not fit in 1280 KB: XMSGGW came
to 105 % of it. Such a board needs **everything installed once over USB** (the complete set of
files below, or "Both firmwares" on the browser page) before a newer firmware goes into one of
its slots. Written to one slot of an old board, a newer firmware either does not fit or lands
where the board does not look for it. `FIRMWARE` says so on a board that still has the old
layout, and `UPDATE GET` refuses a file that does not fit. The settings are at the same place
in both layouts and stay.

The slots are fixed: HDLCGW always goes in slot 1 and XMSGGW in slot 2. The same image would run
from either slot, but the commands and this page assume that order.

Size on 2026-12-24, of a 1,966,080-byte slot:

| | S2 Mini | S3 Mini |
|---|---|---|
| HDLCGW | 1,249,471 bytes (63 %) | 1,302,979 bytes (66 %) |
| XMSGGW | 1,338,139 bytes (68 %) | 1,390,687 bytes (70 %) |

## Settings: shared and kept

Both firmwares read and write the one settings partition. Each keeps its own settings under its
own name, and three settings are shared:

| Settings | Kept under | Who uses them |
|---|---|---|
| WiFi network name and password, line bit rate (`BAUD`) | `board` | both |
| TCP mode, host and port, WiFi on/off, mirror | `hdlcgw` | HDLCGW |
| Node number, terminal type, parity, aliases, port seed, Flags1 counters | `xmsggw` | XMSGGW |
| Telnet users and their passwords | `xmsgusr` | XMSGGW |
| Which SINTRAN user each gateway user is | `xmsgftp` | XMSGGW |

So the WiFi network and the line speed are set once, in either firmware, and the other one starts
with the same values. `WIFI CLEAR` in HDLCGW forgets the shared network too.

The first time a firmware with shared settings starts, it copies the WiFi network and the line
rate from where the older builds kept them (XMSGGW's own keys first, then HDLCGW's). The old keys
are left in place, so an older build still finds them.

**What keeps the settings:** switching firmware, writing one slot with esptool, and an upload
from the Arduino IDE (it writes the bootloader, the partition table, the slot choice and slot 1,
never the settings).

**What erases them:**

- `esptool erase-flash`;
- writing a full image from address 0 (the `full` image of a release, or the browser page with
  "erase" ticked): the gap between the partition table and slot 1 is written with blank bytes;
- the Arduino IDE's "Erase All Flash Before Sketch Upload: Enabled";
- a firmware built with a different ESP32 core, if that core's settings format is newer: the
  core then wipes the settings partition when it starts (the Arduino core's `initArduino()`
  does that on `ESP_ERR_NVS_NEW_VERSION_FOUND`). Build both firmwares with the same core
  (3.3.12 today).

## The first start: missing settings are asked for

When the USB text console opens (three ESC) and a setting the firmware needs is missing, it asks
for it before showing the prompt. There is no login on USB: whoever holds the cable is the admin.

- **WiFi network** (both firmwares): the board lists the networks it can see, numbered, with
  the signal as strong, good or weak (a few seconds; 2.4 GHz networks only, the ESP32-S2 has no
  5 GHz radio). Type the number and Enter, then the password (shown as `*`; Enter for an open
  network). A number that is not in the list is refused. Other answers: a network name (spaces
  at its ends are dropped), `SCAN` to look again, `NONE` for no WiFi (stored, shared by both
  firmwares, not asked again until `WIFI SETUP` or `WIFI SSID` sets a network), or Enter alone
  to skip this time. No prompt and no event lines appear while a question waits.
- **`WIFI SETUP`** asks the same WiFi questions at any time, on the USB text console, whether a
  network is stored or not. Enter alone leaves it with nothing changed.
- **Node number** (XMSGGW): 1 to 65535; 0 is not a node number. `RESET` starts the link with it.
- **Telnet** (XMSGGW): an admin who logs in while no node number is stored is asked for it; a
  number typed next is stored, any other command skips the question.

## Switching between them

| How | What happens |
|---|---|
| `FIRMWARE` | Shows both slots: what each holds, which one runs, which starts next. USB console of both firmwares, and the XMSGGW telnet console. |
| `FIRMWARE SWITCH` | Restarts into the other firmware. USB console of both; on telnet only for the admin. Refused when the other slot is empty. |
| The button | Hold it while the board starts (plug in, or press RST), let go when both LEDs light: the board restarts into the other firmware. |

The board has two LEDs (kicad/README.md): **green = HDLCGW runs, red = XMSGGW runs**.

**Going back by itself.** A firmware chosen by a switch is on trial for its first 10 seconds,
and its LED blinks. If it restarts in that time (a crash, or the power goes), the
bootloader starts the other firmware again, and `FIRMWARE` then says the slot "did not start the
last time". After 10 seconds the LED stays lit and the firmware is kept.

What `FIRMWARE` calls each slot comes from what the board saw running there. A slot written with
esptool and never started yet shows as "a firmware that has not run on this board yet".

Tested on the bench board, 2026-11-12: switched from XMSGGW to HDLCGW and restarted HDLCGW 3 s
later; the board came back to XMSGGW by itself, and `FIRMWARE` showed slot 1 as "did not start the
last time". A later `FIRMWARE SWITCH` chose slot 1 again, and it was kept after its 10 s. Not yet
tested: the button and the LEDs (not on the board yet).

## Installing from a release

Each release on GitHub (https://github.com/RetroCoreLabs/HDLCGW/releases) has these files:

| File | Write at | What it is |
|---|---|---|
| `HDLCGW-esp32s2.bin`, `HDLCGW-esp32s3.bin` | `0x10000` | HDLCGW, slot 1 |
| `XMSGGW-esp32s2.bin`, `XMSGGW-esp32s3.bin` | `0x1F0000` | XMSGGW, slot 2 |
| `bootloader-esp32s2.bin` | `0x1000` | Bootloader for the S2 Mini |
| `bootloader-esp32s3.bin` | `0x0` | Bootloader for the S3 Mini |
| `partitions.bin` | `0x8000` | Partition table (the same for both chips) |
| `boot_app0.bin` | `0xe000` | Slot choice: start slot 1 (the same for both chips) |
| `full-esp32s2.bin`, `full-esp32s3.bin` | `0x0` | All of the above for one chip in one file, for a new board. **Erases the settings.** |
| `firmware.txt` | not written | The list a board reads for [`UPDATE`](#updating-over-wifi-update): the version, and each firmware file's length and SHA-256 |

Take the files for the chip on the board: `esp32s2` for the S2 Mini, `esp32s3` for the S3
Mini. The commands below are for the S2 Mini; for the S3 Mini write `--chip esp32s3`, the
`esp32s3` files, and the bootloader at `0x0`.

esptool comes with the Arduino ESP32 core, or `pip install esptool`. The commands below are
for esptool 5; esptool 4 spells them with an underscore (`write_flash`).

**Download mode.** The board talks to esptool through its own USB port, and that port only
listens to esptool in download mode: hold the **0** button, press and let go of **RST**, then
let go of **0**. The board shows up as a new COM port. When esptool is done, press **RST** to
start the firmware. (The Arduino IDE does this by itself, and so does the `DOWNLOAD` command of
a firmware that is running.)

New board, both firmwares, nothing to keep:

```
esptool --chip esp32s2 --port COM10 write-flash 0x0 full-esp32s2.bin
```

Or the same with the separate files:

```
esptool --chip esp32s2 --port COM10 write-flash 0x1000 bootloader-esp32s2.bin 0x8000 partitions.bin 0xe000 boot_app0.bin 0x10000 HDLCGW-esp32s2.bin 0x1F0000 XMSGGW-esp32s2.bin
```

This one keeps the settings: it writes nothing between `0x9000` and `0xe000`. It is also the
one-time install for a board that still has the old layout.

Update one firmware, keep everything else (only on a board that has the layout above):

```
esptool --chip esp32s2 --port COM10 write-flash 0x10000 HDLCGW-esp32s2.bin
esptool --chip esp32s2 --port COM10 write-flash 0x1F0000 XMSGGW-esp32s2.bin
```

Writing a slot does not change which slot starts. Use `FIRMWARE SWITCH` or the button afterwards
to run the other one.

## Installing from the browser

The documentation site has a flash page (Chrome or Edge, which can reach a serial port):
https://retrocorelabs.github.io/HDLCGW/flash/. It writes the files of the newest release with
the same addresses as above, and picks the files for the chip it finds. Put the board in
download mode first. The page gets its files when the documentation site is built, so it has
nothing to write until the first release exists and the site has been built after it.

## Updating over WiFi (UPDATE)

A running firmware can fetch the OTHER firmware from GitHub and write it into the other slot.
It cannot write over itself, and there is no third slot, so each firmware renews the other one.
The files are the newest release's, read from the same folder as the browser page uses
(`https://retrocorelabs.github.io/HDLCGW/flash/`). WiFi must be joined.

| Command | What happens |
|---|---|
| `UPDATE CHECK` | Asks GitHub what the newest release is. Nothing on the board is changed. |
| `UPDATE` | Shows the answer, how far a fetch is, or how the last one went. |
| `UPDATE GET` | Fetches the other firmware into its slot. On telnet only for the admin. |
| `FIRMWARE SWITCH` | Starts what was fetched (see [Switching between them](#switching-between-them)). |

`UPDATE CHECK` and `UPDATE GET` only start the work and give the prompt back; `UPDATE` shows
where it is. The board never changes firmware by itself: what was fetched starts only with
`FIRMWARE SWITCH` or the button, with the usual 10 seconds on trial. To renew both firmwares:
`UPDATE GET`, `FIRMWARE SWITCH`, and `UPDATE GET` again in the other one.

How the board knows the file is the real one:

1. The connection is HTTPS, and the server's certificate is checked against the chip library's
   list of trusted authorities, so it is GitHub that answers.
2. The file's length and SHA-256 must be the ones in `firmware.txt`.
3. The chip reads the written slot back and checks that it is a whole firmware for this chip.

The files are not signed with a key of the project's own: whoever can change the GitHub Pages
site can change both a file and its checksum.

**What can go wrong.** The other slot's old firmware is erased as the new one is written, 4 KB
at a time. A fetch that fails after it has begun (the connection breaks, a wrong checksum)
leaves that slot without a firmware that can start,
`UPDATE` says so, and `UPDATE GET` tries again. The running firmware is never touched. A file
that does not fit the slot (a board with the old layout) is refused before anything is erased.
In HDLCGW each erased piece holds up the loop that empties the line receiver for about 26 ms,
which its buffer covers at 307200 bit/s (it holds 53 ms); at 983000 bit/s it does not.

Measured on an S3 Mini running HDLCGW, 2026-12-23: one secure connection to GitHub took 657 ms
and about 70 KB of internal RAM at its worst (159 KB free before, 89 KB at the lowest). Not
measured on an S2 Mini, whose HDLCGW had about 17 KB of internal RAM free in November 2026:
whether `UPDATE` can connect there is not known. On the S3 Mini, 2026-12-24: `UPDATE CHECK`
reached GitHub over HTTPS and reported what it found (no release with a `firmware.txt` existed
yet, so the answer was "GitHub answered 404 for firmware.txt"). With release 0.4.0 out, the same
day: `UPDATE GET` on that board fetched XMSGGW 0.4.0 (1392512 bytes) into slot 2 in 7 s, the
SHA-256 was right and the chip accepted it; HDLCGW kept running and answered commands during
the fetch. Internal RAM at its lowest was 87 KB free, and the task used 4860 of its 12288 bytes
of stack. While the flash was written the loop that empties the line receiver was held up four
times, for up to 38 ms (`STAT`, "Line RX passes"). On 2026-12-26 the same fetch held it up for
up to 98 ms, once for each 64 KB block the 0.4.0 firmware erases before it writes; a firmware
after 0.4.0 erases 4 KB at a time instead, and the longest hold-up measured was 26 ms, the fetch
14 s. The line was idle in all these runs, so that no frame is lost is not measured (defect B8
in `src/HDLCGW/BUGS.md`).

## Building from source

The repository's README has the set-up (the library link, the ESP32 core 3.3.12). From the
sketch folder:

```
arduino-cli compile --fqbn esp32:esp32:lolin_s2_mini --build-property build.partitions=min_spiffs --build-property upload.maximum_size=1966080 --build-path <folder> .
```

For the S3 Mini the board is `esp32:esp32:lolin_s3_mini:CDCOnBoot=cdc,USBMode=default`. The two
`--build-property` settings choose the flash layout above (the partition table, and how big a
firmware may be); they are the same for both boards. They are needed on the command line
because the S2 Mini's board menu does not offer that layout. Without them the build makes the
core's default table, with the 1280 KB slots.

The build folder then holds `HDLCGW.ino.bin` (or `XMSGGW.ino.bin`), `HDLCGW.ino.bootloader.bin`,
`HDLCGW.ino.partitions.bin` and `boot_app0.bin`. Those are the release files with longer names.

Flashing what you built:

- **Do not upload from the Arduino IDE's own button for the S2 Mini.** An upload writes the
  partition table too, and the IDE has no menu entry for this layout on that board, so it
  would put the old table back and the board would no longer find slot 2. (For the S3 Mini,
  Tools > Partition Scheme > "Minimal SPIFFS" is this layout.)
- **HDLCGW**: write it to slot 1 with esptool, or `arduino-cli upload` with the same
  `--build-path`; an upload also sets slot 1 to start next:

  ```
  esptool --chip esp32s2 --port COM10 write-flash 0x10000 <folder>/HDLCGW.ino.bin
  ```

- **XMSGGW**: **never upload it.** An upload always writes slot 1, so it would replace HDLCGW.
  Write it to slot 2 with esptool instead:

  ```
  esptool --chip esp32s2 --port COM10 write-flash 0x1F0000 <folder>/XMSGGW.ino.bin
  ```

  then start it with `FIRMWARE SWITCH` or the button.

Both sketches compile the shared code in `src/common/` (the slots, the button, the LEDs and the
shared settings in `board.h`; the fetch from GitHub in `update.h`): each sketch has a one-line
`board.cpp` that includes `../common/board.cpp`, and the same for `update.cpp` and
`update_http.cpp`, because Arduino only compiles files inside the sketch folder.
