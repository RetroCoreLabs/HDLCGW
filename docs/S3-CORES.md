# Which task runs on which core (ESP32-S3 plan)

Written 2026-12-20. The S3 has two cores, the S2 has one. This page says what is known, what is
only a guess, and what the firmware can do about it today. Every line is marked **checked**
(read in the code or the SDK files, or measured on the S2 board) or **GUESS, NOT VALIDATED**.

<!-- contents: written by src/tools/gen_toc.py, do not edit by hand -->
**Contents**

- [What is checked](#what-is-checked)
- [What the S2 board measured (2026-12-19, no ND connected)](#what-the-s2-board-measured-2026-12-19-no-nd-connected)
- [The setting](#the-setting)
- [Why LINE1 is the proposal (GUESS, NOT VALIDATED)](#why-line1-is-the-proposal-guess-not-validated)
- [Risks found by reading the code (GUESS, NOT VALIDATED until measured on two cores)](#risks-found-by-reading-the-code-guess-not-validated-until-measured-on-two-cores)
- [How to settle it when S3 boards and the S3 line driver exist](#how-to-settle-it-when-s3-boards-and-the-s3-line-driver-exist)
- [First run on a real S3, 2026-12-20 (LOLIN S3 Mini, 4 MB flash, 2 MB PSRAM)](#first-run-on-a-real-s3-2026-12-20-lolin-s3-mini-4-mb-flash-2-mb-psram)
- [S3 line driver and loopback, 2026-12-20](#s3-line-driver-and-loopback-2026-12-20)
- [Carrier board pins on the S3, and the PCB loopback, 2026-12-21](#carrier-board-pins-on-the-s3-and-the-pcb-loopback-2026-12-21)

<!-- /contents -->

## What is checked

- **S3 build setup (checked in the Arduino core 3.3.12 sdkconfig):** the WiFi task, the lwIP
  task, the timer task and the IDF main task are fixed on core 0. The Arduino `loop()` task and
  the event task run on core 1. The S2 build is single-core (`CONFIG_FREERTOS_UNICORE=y`).
- **Our tasks** were made with `xTaskCreate`, which lets FreeRTOS pick a core. On the S3 they
  would move between both cores.
- **The line data path is already safe between cores (checked in the code):** the receive ring
  uses a mutex (`ring_buffer.c`), the SPI rings use C11 atomics (`spsc_ring.h`).
- **There is no S3 line driver yet (checked 2026-12-19):** building XMSGGW for the S3 (USB-OTG
  mode, CDC on boot) compiles every file but the link fails: `spi_rx_task`, `spi_tx_task` and
  `line_log` exist only under `CONFIG_IDF_TARGET_ESP32S2` in libhdlc. The S3 cannot run the
  firmware before that port is done. See `S2-S3-Dual-Target-Brief.md`.

## What the S2 board measured (2026-12-19, no ND connected)

- Node task idle: busy **37%** of its time. The cause was one call per pass (the stack-size
  check, 274 us of every 1 ms pass). Now read once in 256 passes: busy **12%**. `STAT` shows the
  time each part of a pass takes.
- **One telnet login attempt blocked the node task for 6.0 s in a single pass** (the longest
  console pass went from 1.8 ms to 6 028 502 us after one wrong-name login). The password
  hash runs in the node task (`USERS_ITERATIONS` = 2000 rounds). With an ND linked, a login
  would hold LAPB for that time. **Cause (read in the code, not yet shown by removing it):** an
  unknown user name is hashed against a dummy record of 100 000 rounds, real users have 2000
  (50 times less; 6 s / 50 = 0.12 s fits). Written up as B5 in `src/HDLCGW/BUGS.md`; the fix is
  in libxmsg and waits for a push.

## The setting

`CORES FLOAT|LINE1|LINE0|DEFAULT` (stored; used when the tasks are made, so after `RESET`).
`BOARD_CORES_DEFAULT` sets the compile-time default (today FLOAT, the old behaviour).

- **FLOAT**: FreeRTOS chooses.
- **LINE1**: line (SPI rx, SPI tx) and the node on core 1; console, USB output, WiFi/telnet on
  core 0 with the WiFi driver. For WiFi in use.
- **LINE0**: line and node on core 0, the rest on core 1. For WiFi off.

One-core chips put everything on core 0 whatever is stored. The rule is in `src/common/cores.h`
and has a PC test (`src/tests/test_cores.cpp`). Changing a running task's core was not tried.

## Why LINE1 is the proposal (GUESS, NOT VALIDATED)

The S2 showed line receive gaps up to 3.3 ms (`STAT`, "longest gap") while WiFi was joined and
idle. The WiFi interrupts are on core 0. Keeping the line off core 0 should remove that. Nobody
has measured it on an S3. The same page of the brief (section 8) proposes the same split.

## Risks found by reading the code (GUESS, NOT VALIDATED until measured on two cores)

- Several places set plain fields and then a `volatile` flag that another task watches
  (`term_open` and `want_connect`). A `volatile` flag does not order the plain stores before it;
  on two cores that needs a release/acquire pair. On the S2 the same pattern is also a
  compiler-ordering risk, but a preemption between the two stores is needed to see it.
- `node_task_get_status` copies a struct the node task writes without a lock: a reader can see a
  half-updated copy (counters from two passes). Harmless for display.
- The password hash and any long console command run in the node task; the 6 s above is the
  larger problem and is not about cores.

## How to settle it when S3 boards and the S3 line driver exist

1. Build with `BOARD_CORES_DEFAULT` FLOAT, LINE1 and LINE0 in turn (or `CORES` + `RESET`).
2. For each: WiFi joined with a telnet user typing, and WiFi off. Read `STAT` (line gaps, bad
   frames, ring overflow) while an ND link runs at 307200 bit/s.
3. Keep the setting with the fewest bad frames and the lowest longest gap; write the numbers
   here.

## First run on a real S3, 2026-12-20 (LOLIN S3 Mini, 4 MB flash, 2 MB PSRAM)

MEASURED. XMSGGW built for the S3 Mini (CDC on boot, USB mode default), 1175899 bytes, flashed at
0x0 with the merged image, and ran: 2 cores at 240 MHz, internal RAM 225632 free, PSRAM 517496
free. `CORES LINE1` plus `RESET` came back as "tasks of this run made with LINE1". Board idle, no
WiFi joined, no line traffic, so this is NOT a load result:
- FLOAT: node task busy 4.8%; idle share core 0 88%, core 1 94%.
- LINE1: node task busy 5.2%; idle share core 0 94%, core 1 89%.
- Password hash 2000 rounds: 120 ms (same as the S2).
NOT done: WiFi, telnet, any traffic, the line receive (BUGS.md B6). Nothing here says which core
setting is best.

## S3 line driver and loopback, 2026-12-20

MEASURED on an S3 (LOLIN S3 Mini) with jumper wires GPIO 7 to 12 (clock) and 11 to 9 (data). THOSE WERE THE S2 NUMBERS, WRONG for the S3 carrier board (see the next section); the test only proved the driver, HDLCGW
built for the S3 with the new receive driver (libxmsg `spi_rx_task_s3.c`, GDMA): `hdlc-loopback`
126-byte frames, every frame back in order with a good FCS at 9600, 38400, 115200, 307200 and 983000
bit/s (983000: 5001 of 5001, 335 kbit/s). No FIFO overruns, no DMA errors, no ring overflow. The first
board on the PCB with the MAX3490E chips and a loopback plug received nothing (cause not found, the
plug wiring was not checked). Caveat: below 115200 the real S3 clock is about 74 kbit/s whatever BAUD
says (BUGS.md B7), so the 9600 and 38400 passes ran at the wrong clock. Not measured: the ND link, WiFi
and telnet on the S3, the CORES settings under load.

## Carrier board pins on the S3, and the PCB loopback, 2026-12-21

The S3 Mini uses other GPIOs than the S2 Mini for the same physical pads
(`S2-S3-Dual-Target-Brief.md` section 2): TX clock 12, TX data 11, RX clock 10, RX data 13 (S2: 7, 11,
12, 9). The S3 driver used the S2 numbers by mistake, so the first PCB loopback received nothing
(its receive pins were not wired to the chips). Fixed in libxmsg `e9b9193`. MEASURED afterwards on the
PCB board with the MAX3490E chips, the loopback plug, the HDLC switches (5-way) all off and the
MEGALINK switches (4-way) all on: `hdlc-loopback`, 126-byte frames, every frame back with a good FCS at
115200 (1083 of 1083), 307200 (2851 of 2851) and 983000 bit/s (3334 of 3334). Not done: ND link, the
carrier board's busy lines, its LEDs and button pins on the S3 (`board.cpp` still has S2 numbers for
them: not checked).
