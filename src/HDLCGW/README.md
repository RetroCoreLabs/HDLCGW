# HDLCGW

HDLCGW is firmware for the LOLIN ESP32-S2 Mini that connects a PC, over USB or WiFi, to a
synchronous HDLC/SDLC serial line.

<!-- Badges: there is no GitHub repository for HDLCGW yet. Add the four house badges
     (build, release, licence, downloads) once RetroCoreLabs/HDLCGW exists. -->

[What it does](#what-you-can-use-it-for) · [Quick start](#quick-start) ·
[Commands](#commands) · [WiFi and TCP](#wifi-and-tcp) · [Building](#building-from-source)

An Arduino sketch, one board, two clock wires and two data wires to the line. It is the ESP32
sibling of [RC422Dev](https://github.com/RetroCoreLabs/RC422Dev) (the Raspberry Pi Pico version)
and speaks the same host protocol, so the same PC tools drive both.

<!-- contents: written by src/tools/gen_toc.py, do not edit by hand -->
**Contents**

- [Why it exists](#why-it-exists)
- [What you can use it for](#what-you-can-use-it-for)
- [Status](#status)
- [Prerequisites](#prerequisites)
- [Wiring](#wiring)
- [Quick start](#quick-start)
- [Building from source](#building-from-source)
- [Talking to the board](#talking-to-the-board)
- [The text console](#the-text-console)
- [Commands](#commands)
- [WiFi and TCP](#wifi-and-tcp)
- [Current limitations](#current-limitations)
- [Boards with a v1.0 chip](#boards-with-a-v10-chip)
- [About HDLC](#about-hdlc)
- [Documentation](#documentation)
- [Origins](#origins)
- [Contributing](#contributing)
- [Licence](#licence)

<!-- /contents -->

## Why it exists

Old minicomputers and terminals (Norsk Data, IBM SNA and others) talk HDLC or SDLC over a
synchronous line: every bit is clocked, frames are bit-stuffed and closed with a checksum. A PC
has no such port. HDLCGW is that port: it clocks frames onto the line and takes frames off it,
and hands them to the PC as byte-stuffed frames on a USB serial port, or on a TCP socket over
WiFi so an emulator such as nd100x can reach a real line across the network.

## What you can use it for

- **USB gateway**: byte-stuffed frames (RFC 1662) from the PC go onto the line, frames off the
  line with a good checksum come back to the PC. The PC supplies and receives the checksum.
- **WiFi gateway**: the same frames on TCP port 1362 (server) or to a host you name (client).
  nd100x dials `hdlcgw.local:1362`.
- **Any bit rate from 9600 to 983000 bit/s** on the transmit clock; the receiver follows the far
  end's clock.
- **Control from a program without leaving the frame channel**: frames addressed to 0xFE carry
  commands, replies, log lines, counters and events, and never reach the line.
- **A text console** for a person with a terminal: ESC ESC ESC, then the commands below.
- **Diagnostics**: frame and byte counters, ring buffer high water, task CPU time, the last
  frames that arrived bad, a raw dump of the receive DMA ring.

## Status

Version 0.4.0 (`HDLCGW_VERSION` in `console_task.h`); releases are on GitHub, see `docs/INSTALL.md`.

Measured on the bench, 2026-11-09, HDLCGW wired to an RC422Dev Pico at 983000 bit/s, 60 s per run:

- A sweep of every rate from 19200 to 983000 bit/s and frame sizes from 10 to 626 bytes over
  USB: 376 of 376 runs passed, nothing lost or damaged on either board.
- 626-byte frames both ways at once over USB: about 350 kbit/s of payload each way.
- 10-byte frames: up to 480 kbit/s Pico to ESP; about 78 kbit/s ESP to Pico (the cause of that
  difference has not been measured; nothing is lost).
- Over TCP at 983000, 626-byte frames both ways at once: 873.9 + 301.0 kbit/s, nothing lost.
  Over TCP at 307200 every 626-byte case was clean; 10-byte frames both ways (about 7000 frames
  a second) lose 0.4 % as whole frames when the CPU runs out (the host resends them).

The design rate of this phase is 307200 bit/s. 983000 works on the bench but a real link at
that rate needs the BUSY signal of the PCB 3023 MegaLink, which this phase does not have.

Open defects are listed in [BUGS.md](BUGS.md).

## Prerequisites

| # | Requirement | Needed for | How to check |
|---|---|---|---|
| 1 | LOLIN ESP32-S2 Mini | everything | shows as USB 303A:80C2 |
| 2 | Arduino IDE 2 with the ESP32 core 3.3.12 | building | Boards Manager, "esp32 by Espressif" |
| 3 | Four wires to the line (and ground) | the line | see [Wiring](#wiring) |
| 4 | A 2.4 GHz WiFi network | WiFi/TCP only | `WIFI SCAN` lists it |
| 5 | `hdlc-loopback` from [HdlcGatewayTest](https://github.com/RetroCoreLabs/HdlcGatewayTest) | testing and scripted control | `hdlc-loopback --list` |
| 6 | The [libhdlc](https://github.com/RetroCoreLabs/libhdlc) Arduino library | building | `libhdlc` is in the sketchbook's `libraries` folder |

## Wiring

| Signal | GPIO | Direction |
|---|---|---|
| Transmit clock (we generate it) | 7 | out |
| Transmit data | 11 | out |
| Receive clock (from the far end) | 12 | in |
| Receive data | 9 | in |

Loopback test on one board: wire GPIO 7 to 12 and GPIO 11 to 9.

## Quick start

Build and upload (see [Building from source](#building-from-source)), wire it as a loopback, then:

```powershell
hdlc-loopback --list                                          # which COM port is the board
hdlc-loopback --port COM10 --no-console --command "INFO"      # is it alive
hdlc-loopback --port COM10 --rates 38400 --seconds 10         # ten seconds of traffic
```

`PASS` in the result table and exit code 0 means every frame came back intact.

## Building from source

The HDLC framing, the host byte framing, the control frames and the ring buffer are in the
**libhdlc** library, shared with RC422Dev (the Raspberry Pi Pico gateway). Put libhdlc in the
sketchbook's `libraries` folder first. A clone kept elsewhere can be linked in with a directory
junction:

```powershell
New-Item -ItemType Junction -Path "$env:USERPROFILE\Documents\Arduino\libraries\libhdlc" -Target <your libhdlc clone>
```

(The sketchbook folder is whatever Arduino IDE shows under File > Preferences; on some machines
it is inside OneDrive.)

Board `esp32:esp32:lolin_s2_mini` (S2 Mini) or
`esp32:esp32:lolin_s3_mini:CDCOnBoot=cdc,USBMode=default` (S3 Mini). With the `arduino-cli`
that ships inside Arduino IDE 2:

```powershell
$cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
$cfg = "$env:USERPROFILE\.arduinoIDE\arduino-cli.yaml"
$layout = "--build-property", "build.partitions=min_spiffs", "--build-property", "upload.maximum_size=1966080"
& $cli --config-file $cfg compile --clean --warnings all --fqbn esp32:esp32:lolin_s2_mini $layout --build-path <folder> .
& $cli --config-file $cfg upload --fqbn esp32:esp32:lolin_s2_mini --input-dir <folder> -p COM10 .
```

`$layout` chooses the flash layout with the two 1920 KB firmware slots, the same for both
boards; without it the build and the upload use the core's default table with 1280 KB slots
([Installing the firmware](../../docs/INSTALL.md) says why that matters).

The upload writes slot 1, HDLCGW's place, and makes slot 1 start next; XMSGGW in slot 2 and the
settings stay. [Installing the firmware](../../docs/INSTALL.md) has the slots and the other ways
to install.

Build option: `USB_RX_DIRECT` (in `common/usb_rx.h`, default 1) reads USB input straight from TinyUSB,
so the PC is held back instead of bytes being dropped. 0 builds the Arduino core's
`Serial.read()` path, kept for comparison.

## Talking to the board

The USB serial port starts in **forwarding** mode and is binary: every byte is part of an
RFC 1662 frame (0x7E flags, 0x7D escapes). There are two ways to give it commands.

**From a program: control frames.** A frame with address 0xFE whose two check bytes are the
CRC register *not* inverted is for the firmware and never reaches the line. Types:

| PC to board | | Board to PC | |
|---|---|---|---|
| 01 HELLO | identify | 81 HELLO_REPLY | version, then key=value lines |
| 02 COMMAND | one console command line | 82 REPLY | the command's text, in chunks |
| 03 LOG_LEVEL | 0 off .. 5 trace | 83 LOG | a log line |
| 04 STAT_PUSH | send counters every N ms | 84 STAT | the counters as 32-bit numbers |
| 05 PING | empty | 85 EVENT | boot, mode change, line, clock, WiFi, TCP events |
| 06 STATE | what are you doing now | 86 NAK | refused, with a reason |
| | | 87 STATE_REPLY | key=value lines: WiFi, line rate, TCP link |

EVENT frames go only to a program that has sent HELLO, until it closes the port: a program that
never says HELLO (RetroCore, nd100x) gets line frames and nothing else. Text that is not the
answer to a command is written to the port only while a person has the text console open; while
the port carries frames it is thrown away. Both rules are the same in XMSGGW (one shared file,
`common/console_out.cpp`).

The frames in the left column are read and answered by one file for both firmwares too
(`common/host_input.cpp`), together with the ESC ESC ESC way into the text console; a firmware
only says what it can do (the `caps` key below) and what a frame that is not for the firmware
itself is for: HDLCGW puts it on the line, XMSGGW counts it and drops it.

HELLO_REPLY keys (HDLCGW and XMSGGW send the same hardware keys; RC422Dev uses the same names
for what a Pico can tell):

- **Firmware:** `name`, `version`, `build`, `maxframe`, `caps` (comma separated; `state` in it
  means the firmware answers STATE), `chip` (read from the chip), `board` (`LOLIN S2 Mini` or
  `LOLIN S3 Mini`, the board the firmware was built for; up to 0.3.5 an S3 said S2 here).
- **Chip:** `rev` (major.minor), `serial` (the factory MAC from eFuse, 12 hex digits; the S2 has
  no other serial number), `cores`, `mhz`.
- **Flash:** `flash` (bytes, read from the flash chip), `flashimage` (bytes the image is built
  for), `flashmhz`, `flashmode` (the mode the chip starts in, from the bootloader header).
- **RAM:** `ram` (internal heap size), `ramfree`, `ramleast` (least free since start), `ramblock`
  (largest free block), `psram` (0 when none), `psramfree`, `psramblock`.

`INFO` prints the same facts as text.

**State.** STATE is answered with one STATE_REPLY: lines `key=value`, an empty value for
"none", words in lower case. A program asks whenever it wants a fresh picture and does not have
to read the text of `WIFI STATUS`. The first nine keys (through `wifi_reason`) mean the same in
XMSGGW (the first eight are described in libhdlc, `extras/docs/libhdlc/control-frames.md`,
section "State"); the rest are HDLCGW's own.

| Key | Value |
|---|---|
| `wifi` | `on` or `off` (WIFI ON / WIFI OFF) |
| `ssid` | the network name; may hold spaces and `=` |
| `wifi_state` | `off`, `idle`, `connecting`, `connected`, `no_ssid`, `failed`, `lost`, `disconnected` |
| `ip` | the board's address; empty when not joined |
| `rssi` | signal in dBm; 0 when not joined |
| `hostname` | `hdlcgw` |
| `baud` | the transmit clock now |
| `log` | the log level the program set, 0 to 5 |
| `wifi_reason` | the chip's reason number for the last WiFi disconnect, 0 when none (the names are in the ESP-IDF header `esp_wifi_types_generic.h`; 8: the board left the network itself, 15: 4-way handshake timeout, 201: network not found) |
| `tcp` | `off`, `server` or `client` |
| `tcp_port` | the port listened on or dialled; 0 when `tcp=off` |
| `tcp_host` | client mode: the host dialled; else empty |
| `tcp_listening` | `yes` when the server socket is open |
| `tcp_connected` | `yes` when a TCP peer is connected now |
| `tcp_peer` | the connected peer's address; empty when none |
| `mirror` | `on` or `off` |
| `wireless` | `on` or `off` |

The lines `WiFi:`, `TCP:` and `MIRROR:` that `WIFI STATUS` prints stay as they are.

**Whether a command was carried out** is in the reply itself: the last REPLY frame has the ERROR
flag (bit 1 of the flags byte) when the line was not carried out. That covers a command that
does not exist, a wrong or missing argument (`BAUD 12x`), something refused now (`UPDATE GET`
with WiFi not joined, `PACKETGEN` in a frame) and a thing that was tried and did not work (a
setting that could not be stored, a WiFi scan the radio did not do). A report with bad news in
it (`STATUS`, `STAT`) and a request for help are carried out. A program reads the flag and never
looks for words in the text; the text says why, for a person. The same holds in XMSGGW.

`hdlc-loopback --port COM10 --no-console --command "<command>"` sends a COMMAND frame and prints
the reply; repeat `--command` for several. The full wire format is described in libhdlc,
`extras/docs/control-frames.md`, and the code is its `control_frame.h`.

**From a terminal: the text console.** Open the port (115200 is what the build guide uses) and press ESC three times
between frames. The prompt is `HDLC#` (`HDLC@` while `DEBUG HDLC` is on, with `>` after it while `DEBUG ECHO` is on). `EXIT` goes back to forwarding mode. Programs should not
use this; use control frames.

## The text console

Open it with ESC ESC ESC from a terminal program; `EXIT` leaves it. It is made to be learned
from the board itself:

| Type | You get |
|---|---|
| `HELP` or `?` | The short list: the commands a newcomer needs |
| `HELP ALL` | Every command, under group headings |
| `HELP WIFI`, `WIFI ?` | One command: what it takes, its sub-commands, an example |
| `HELP WIFI JOIN`, `WIFI JOIN ?` | One sub-command |
| `STATU`, `ADV` | A command may be shortened to a start that fits only one command |
| `ST` | A start that fits several lists them (`STATUS, STAT`); nothing runs |
| `STATSU` | A typo gets `Did you mean STATUS?`; nothing runs |

`RESET`, `DOWNLOAD` and `WIFI CLEAR` cannot be undone and must be typed in full.

**Short and full view.** The console starts in the short view after every restart (the view is
not stored on purpose). Every command works in both views; the view only changes what is shown:

| | Short view | Full view (`ADVANCED ON`) |
|---|---|---|
| `HELP` | the short list | every command by group |
| `STATUS` | four rows and a verdict | a second line of counters under each row |
| `STAT` | the frame counts | the frame counts and every group |
| `INFO` | build, restart reason, clock, chip, memory | plus SDK versions, lowest memory seen, the network lines |

**The commands to start with**

- `SETUP`: guided WiFi setup (scan, pick a network, type the password).
- `WIFI JOIN <name> <password>`: try a network. The answer comes at once; the board then leaves
  the network it is on and joins the new one. Joined within 15 s: the name and password are
  stored and WiFi is turned on. Not joined: nothing is stored and the network that was stored
  is joined again, so a mistyped password never replaces one that works. The result is a line
  in the text console (`WIFI JOIN: joined ...` or `WIFI JOIN: ... not joined after 15 s`); a
  program gets it as the WiFi-up notice or a WiFi-down notice whose text starts `join failed`,
  and `WIFI STATUS` shows it.
  A network name with spaces needs `SETUP`.
- `REMOTE <host> <port>`, `REMOTE SERVER [port]`, `REMOTE OFF`: carry the HDLC frames over TCP
  (the same as `TCP CLIENT`, `TCP SERVER`, `TCP OFF`).
- `STATUS`: one screen with the line, WiFi, the remote link and the board, each `OK`, `WAIT`,
  `PROBLEM` or `off`, and a last line `Healthy.` or `Look at: <first problem>`.
- `STAT LINE`, `STAT USB`, `STAT TCP`, `STAT MEM`: one group of counters, one counter per line
  with its name in words. `STAT ALL` prints every group.

**A person and a program get different text.** `STAT` and `INFO` typed at the console are laid
out to be read. The same commands sent in a COMMAND control frame (the PC tool, scripts) always
give the long-standing text, whatever the view, so nothing that reads it breaks. `STAT RAW`
shows that text at the console.

**How it is built.** Each firmware has one table of commands (`commands.cpp`): name, group,
arguments, a one-line summary, the long help, the handler and its sub-commands. The command
engine is part of libxmsg (`src/libxmsg/cli/cli.h` in that repository) and is shared by HDLCGW,
XMSGGW and the telnet console; it finds the command and writes every kind of help from the
table. Tables are joined in a linked list, so each part of a program adds its own. A new command
is one handler and one table row.

Not done yet: firmware update from GitHub.

## Commands

The same commands work in the text console and in a COMMAND control frame. Names are not case
sensitive. `HELP ALL` prints the list on the board, `HELP <command>` explains one.

| Command | What it does |
|---|---|
| `HELP [ALL\|<command>]` | The short list, every command, or one command explained. `?` is the same |
| `STATUS` | Health on one screen: line, WiFi, remote link, board |
| `ADVANCED [ON\|OFF]` | The full view or the short one (not stored) |
| `INFO` | Build date, why the board last started (power on, crash, watchdog, a restart by the firmware...) and how long it has run, the chip's own reset cause (which watchdog, brownout), FreeRTOS and ESP-IDF versions, chip, heap and PSRAM free |
| `STAT [LINE\|USB\|TCP\|MEM\|ALL\|RAW]` | Frame counts sent and received; one group of counters, or all. `RAW`, and `STAT` in a control frame: the long-standing layout with line and USB byte counters, drops, ring high water, timing |
| `TASK` | Each FreeRTOS task: state, priority, stack high water, CPU time |
| `BAUD <rate>\|MAX\|DEFAULT` | Set the transmit clock, 9600..983000 bit/s (default 38400); on the S3 78125..983000 (default 307200, BUGS.md B7). No argument shows it |
| `CLOCK ON\|OFF` | Run or stop the transmit clock; frames wait in the buffer meanwhile |
| `BAUD ?` (or `BAUD HELP`) | What each form of `BAUD` does and the limits |
| `TZ [<posix zone>\|DEFAULT]` | Time zone (stored, shared with XMSGGW; default CET with summer time) |
| `CORES [FLOAT\|LINE1\|LINE0\|DEFAULT]` | Which CPU core each task is made on, two-core chips only (stored, used after `RESET`). Not measured on an S3: [docs/S3-CORES.md](../../docs/S3-CORES.md) |
| `DOWNLOAD` | Restart into the ROM download mode (USB 303A:0002), to write a new firmware with no button |
| `F <hex bytes>` | Send an HDLC frame, checksum added. `F` alone sends a built-in 24-byte test frame |
| `SEND <hex bytes>` | Send raw bytes, no framing |
| `. [count]` | Send the bytes 0..count-1 |
| `DECODE <hex bytes>` | Decode an HDLC frame (address, control field, checksum); nothing is sent |
| `INSPECT [BAD [0..3]]` | Decode the last frame off the line, or one of the four newest bad ones |
| `DEBUG [HDLC\|ECHO ON\|OFF]` | While this console is open: `HDLC ON` cuts the line bytes into frames (checked, counted in `STAT`, kept for `INSPECT`, one line each); `ECHO ON` also prints each good frame's bytes, or with `HDLC OFF` each raw line byte (it is a `LOG 5` line; from the code, not yet seen on the board). `DEBUG` alone shows both. Neither passes frames to the PC: `EXIT` does. |
| `LOOPBACK ON\|OFF` | Loopback mode |
| `DUMP` / `CLEAR` | Dump or clear the receive buffer |
| `RXDMA` | Dump the receive DMA ring |
| `LOG [0..5]` | Log level: 0 off, 1 error, 2 warn, 3 info, 4 debug, 5 trace |
| `PACKETGEN` | Packet generation mode: each byte from the PC comes back as a 6-byte frame. ESC ESC ESC returns |
| `EXIT` | Leave the console, back to forwarding frames |
| `RESET` | Restart the board |
| `FIRMWARE [SWITCH]` | Show both firmware slots; `SWITCH` restarts into XMSGGW ([Installing the firmware](../../docs/INSTALL.md)) |
| `UPDATE` | The other firmware from GitHub over WiFi. `UPDATE CHECK` asks what the newest release is; `UPDATE GET` fetches XMSGGW into slot 2 while HDLCGW keeps running (the flash is erased 4 KB at a time while the file arrives, which holds the line receiver about 26 ms each time: within its buffer at 307200 bit/s, not yet run with frames on the line, BUGS.md B8); `UPDATE` alone shows how far it is or how it went. `FIRMWARE SWITCH` then starts it. [Installing the firmware](../../docs/INSTALL.md#updating-over-wifi-update) has the checks and what can go wrong |
| `WIFI ...`, `TCP ...`, `MIRROR ...` | See below |

## WiFi and TCP

Settings are kept in flash and survive a reset, a re-flash and a switch to XMSGGW. The network
name and passphrase are shared with XMSGGW: set them in either firmware. `BAUD` is stored too
(since 2026-11-12) and shared the same way.

| Command | What it does |
|---|---|
| `WIFI` or `WIFI STATUS` | Connection state, SSID, IP address, signal, host name, last disconnect reason; then the TCP mode and MIRROR |
| `WIFI SCAN` | List the networks the board can see, a few seconds, 2.4 GHz only. If the board is busy joining a network, that attempt is stopped so the scan can run; it joins again by itself. Not while `WIFI JOIN` is trying a network: then it says so, ask again within 15 s. To a program the first line of the answer comes at once and the list when the scan is done |
| `WIFI SETUP` | Scan, pick a network by its number, type its password; stored and joined. Text console only (it asks questions) |
| `WIFI SHOW` | Show the stored network name and password (USB console only: commands do not run over TCP) |
| `WIFI SSID <name>` | Store the network name (up to 32 characters; spaces inside are kept, spaces at the ends are dropped) |
| `WIFI PASS <pass>` | Store the passphrase (up to 64; empty for an open network) |
| `WIFI ON` | Turn WiFi on: connect now and after every reset |
| `WIFI OFF` | Turn WiFi off: radio down, frames stay on USB |
| `WIFI CONNECT` | Drop the connection and connect again now |
| `WIFI CLEAR` | Erase all settings: WiFi off, no SSID, TCP off, MIRROR off. The network is shared, so XMSGGW loses it too |
| `TCP SERVER [port]` | Accept one TCP peer on the port (default 1362, mDNS name `hdlcgw.local`) |
| `TCP CLIENT <host> <port>` | Dial out to host:port, retry every 5 s |
| `TCP OFF` | No TCP; line frames go to USB |
| `TCP DEBUG` | The client socket, the gateway's buffers, the WiFi receive counters and lwIP's own state per connection, for fault finding |
| `MIRROR ON\|OFF` | With a TCP peer connected, send line frames to USB as well |
| `WIRELESS ON\|OFF` | The TCP peer replaces the cable: frames from USB go to the peer and the peer's frames come out on USB; the line is not used. For a test of two boards over WiFi with no cable (one `TCP SERVER`, the other `TCP CLIENT` to it). Stored; off by default. |

**First-time setup**, no network configured yet. Opening the text console (ESC ESC ESC) asks by
itself: it lists the networks it can see, takes a number from that list or a name, then the
password (shown as `*`), stores both and turns WiFi on. `NONE` means this board runs without WiFi
and stops the question (until `WIFI SETUP`, `WIFI SSID` or `WIFI CLEAR`); Enter skips it this
time. `WIFI SETUP` asks the same questions at any time. Then `TCP SERVER`. The same by hand:

```
WIFI SCAN
WIFI SSID <name from the scan>
WIFI PASS <passphrase>
WIFI ON
WIFI STATUS
TCP SERVER
```

`WIFI STATUS` answers with five lines a program can parse:

```
WiFi: ON ssid="<name>" state=CONNECTED ip=192.168.1.50 rssi=-52 hostname=hdlcgw reason=0
TCP: SERVER port=1362 listening=yes peer=none
MIRROR: OFF
WIRELESS: OFF
TCP last drop: none, error 0, after 0 ms connected (0 drops)
```

The last line says why the gateway last dropped a TCP client (client closed, stalled for
10 s, replaced by a new client, WiFi down...). `state` is one of `OFF`, `NO_SSID`, `DISCONNECTED`, `CONNECTED`, `FAILED`, `LOST`; `rssi` is the
signal in dBm (0 when not connected); `reason` is the ESP-IDF reason code of the last
disconnect (201 means the network was not found, for example a 5 GHz-only network). The subnet
mask, gateway and DNS server are not reported.

**What the TCP stream carries**: the same RFC 1662 frames with checksum as USB, nothing else -
no idle flags and no control frames. While a peer is connected, frames off the line go to the
peer (and to USB too with `MIRROR ON`), and the peer's frames go onto the line. With
`WIRELESS ON` the peer takes the line's place instead: USB frames go to it and its frames come
out on USB. A new peer
replaces the old one. A peer that takes nothing for 10 s is dropped, and TCP keepalive finds
one that vanished. Commands, replies and the log always stay on USB.

**Security**: the passphrase is stored in the board's flash in plain text, and the TCP port has
no authentication. Use it on a network you trust.

## Current limitations

- A frame with a bad checksum or an abort is counted, not reported to the PC (RC422Dev does the
  same).
- The far end must send at least 4 bytes of idle ones after its last frame if it stops its
  clock, or the DMA holds the last word back.
- The board's USB driver copies data with the CPU: DMA mode is switched off in the precompiled
  Arduino core and cannot be changed from the sketch.
- One TCP peer at a time.
- WiFi is 2.4 GHz only (the ESP32-S2 has no 5 GHz radio).

## Boards with a v1.0 chip

INFO shows the chip revision (`rev 0.0` or `rev 1.0`). On the S2 Mini boards with a v1.0 chip
tested (both bought from AliExpress), USB data FROM the PC failed within seconds ("A device
attached to the system is not functioning" on Windows) while the board's WiFi was sending at the
802.11g/n rates. Espressif's change notice PCN20230702 says v1.0 sends with more power at those
rates. With 802.11b only, the same test passed 5 of 5 runs (2 of 2 failed before).

So both firmwares join WiFi with 802.11b only, on every board (since 2026-11-23). That gives up
to 11 Mbit/s on the air, about 5 Mbit/s usable; the gateway needs at most half a megabit. The
WiFi router must accept 802.11b clients (most do unless "legacy" rates are switched off).
History and measurements: [BUGS.md](BUGS.md) B1.

## About HDLC

HDLC (ISO 13239) and IBM's SDLC send frames between 0x7E flags on a clocked line. Inside a frame,
a 0 is inserted after five 1 bits so data can never look like a flag, and a 16-bit checksum (FCS)
closes the frame. Bits go least significant first. The PC side of this gateway uses RFC 1662
byte stuffing instead, which is how PPP frames travel over an ordinary serial port.
Where HDLC came from, and how it differs from LAPB and PPP:
[History of HDLC](../../docs/HDLC-History.md).

## Documentation

- [LOOPBACK-TEST.md](LOOPBACK-TEST.md) - bench testing: wiring, the console test, the traffic
  tool, two-board tests, how to read `STAT`, and every measured result.
- [BUGS.md](BUGS.md) - open and closed defects, with causes and evidence.
- `Doxyfile` - `doxygen Doxyfile` writes the source documentation to `docs/html/`.
- `docs/` at the repository root - the ESP32-S2 datasheet.

## Origins

The bit-stuffing logic comes from Mattis Lind's SDLCBridge
([alfaskop_emu, Utils/SDLCBridge](https://github.com/MattisLind/alfaskop_emu/blob/master/Utils/SDLCBridge/SDLCBridge.ino)),
proven on real IBM SDLC hardware. The host framing, operating modes and command set follow
RC422Dev.

## Contributing

Run the bench tests in [LOOPBACK-TEST.md](LOOPBACK-TEST.md) after any change to the tasks, the
buffers or the decoder, and include the numbers.

## Licence

No licence file yet.
