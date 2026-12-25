# PC tests of the firmware

The firmware's own `.cpp` files are compiled here, unchanged, and run on the PC. Where they call
the chip (Arduino, NVS, FreeRTOS, WiFi, ESP-IDF, mbedtls) a stand-in in `stubs/` answers; each
stand-in says at its top which real rules it follows. The libxmsg code (nodes, console, auth,
name table) is the real one, and two real nodes can talk over an in-memory wire.

Build and run, with w64devkit on the path (gcc, CMake, Ninja):

    cmake -S . -B build -G Ninja
    cmake --build build
    ctest --test-dir build --output-on-failure

| Test | Real file(s) under test | What is checked |
|---|---|---|
| `settings`, `users`, `sintran_accounts` | `XMSGGW/settings.cpp`, `users.cpp`, `sintran_accounts.cpp` | NVS settings, the login list, SINTRAN accounts |
| `names` | `XMSGGW/names.cpp` | the name table walk against a real host node |
| `term` | `XMSGGW/term.cpp` | terminal sessions against a simulated SINTRAN host |
| `commands` | `XMSGGW/commands.cpp` | the text commands (BAUD, TZ, CORES, WIFI, TERM ...), who may run what |
| `gwc` | `XMSGGW/gw_console.cpp`, `file_console.cpp` | telnet console: welcome, login, forced password, node question, rights, WHO, EXIT, restart; LIST-FILES, FILE-STAT and COPY-TERM against a scripted SINTRAN file job |
| `board` | `common/board.cpp` | parsers, settings in NVS, firmware slots, the WiFi and node questions, scan retries |
| `update` | `common/update.cpp` on `common/board.cpp` | the other firmware from GitHub: reading the release's list, a whole fetch into the other slot, and each way it can fail (against a scripted web server and stand-ins for the chip's slot-write calls) |
| `host_lines` | `common/host_lines.cpp` | the key=value lines of a STATE_REPLY both firmwares send, and the words of the WiFi state |
| `console_out` | `common/console_out.cpp` (over the real `common/usb_tx_task.cpp`) | where text and control frames for the host leave both firmwares: a command's answer as numbered REPLY pieces with LAST and ERROR, loose text only for a person at the text console, log lines by level, no event before HELLO, the 50 STAT numbers, a full ring drops and counts, capture of one task's text, the flush before a restart |
| `host_input` | `common/host_input.cpp` (over the real `common/console_out.cpp`, `common/usb_rx.cpp`, `common/usb_tx_task.cpp`) | what the PC sends on the USB port, for both firmwares, against a scripted PC: HELLO with the firmware's own abilities, COMMAND (run, refused, too long), STATE, LOG_LEVEL, STAT_PUSH and its timer, PING, an unknown type; a frame that is no control frame goes to the firmware or is counted; ESC ESC ESC opens the text console only between frames; the line editor (erase, too long, bytes that are not text, a password shown as stars); the board's questions take the lines before commands do; keys for a firmware's own console; the PC closing the port; the counters and the time between reads |
| `wifi_station` | `common/wifi_station.cpp` | joining the WiFi network and staying joined, for both firmwares, against a scripted network: the on/off switch and its start value per firmware, the radio left alone when off, how the radio is set up, the 20 s between tries, the reason of the last disconnect, up and down told once to the host and the firmware, the clock and the network name started on up, new settings joined at once |
| `usb` | `common/usb_tx_task.cpp`, `common/usb_rx.cpp` | the USB port of both firmwares against a scripted host: pieces of 64 bytes, a slow host loses nothing, no host throws the queue away, the timing numbers of `STAT`; every waiting packet is read; line changes reach the core once each |
| `cores` | `common/cores.h` | which core each task gets for each setting |
| `hd_commands` | `HDLCGW/commands.cpp` + `common/shared_commands.cpp` + `common/board.cpp` | HDLCGW's text commands, the ones it shares with XMSGGW included (`commands` runs the same shared file with XMSGGW's table) |

Not covered, because the host PC cannot show it: timing on the board (the 6 s login block is
B5 in `HDLCGW/BUGS.md`), anything with two cores, the line driver, WiFi radio behaviour.
Not yet tested: the other HDLCGW files (`console_task.cpp`: the line side and the packet generator; `wifi_task.cpp`, `stat_fields.cpp`), XMSGGW's `console_task.cpp` (its hand-over to the shared console), `common/update_http.cpp` (the HTTPS connection, chip calls only) and the XMSGGW tasks (`node_task.cpp`, `telnet_task.cpp`, `ftp_server.cpp`,
`file_job.cpp`).

A test is only worth having if it can fail: each suite was checked by changing the firmware
file (or one expectation), seeing the test fail, and putting it back.
