# PC unit tests for the firmware's own code (XMSGGW and HDLCGW), no board needed.
#
# The firmware .cpp files are compiled here UNCHANGED. Where they call the chip (Arduino,
# NVS, FreeRTOS, mbedtls), the headers in stubs/ stand in, and stubs/stubs.cpp supplies the
# behaviour; each stand-in follows the real one's rules (see the comment at its top).
#
# Build and run (from this folder):
#   cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build --output-on-failure
cmake_minimum_required(VERSION 3.16)
project(firmware_tests LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_C_STANDARD 11)
enable_testing()

# libxmsg (libhdlc, auth, console, xrout ...) from the submodule the firmware itself uses.
set(XMSG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(XMSG_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(XMSG_WITH_TCP OFF CACHE BOOL "" FORCE)
# libcosmos: the file commands (XMSGGW/file_console.cpp) write file names and dates with it.
set(XMSG_WITH_COSMOS ON CACHE BOOL "" FORCE)
add_subdirectory(../external/libxmsg/src libxmsg)

set(FW ${CMAKE_CURRENT_SOURCE_DIR}/../XMSGGW)

# What the firmware files need from the chip.
add_library(chip_stubs STATIC stubs/stubs.cpp)
target_include_directories(chip_stubs PUBLIC stubs)
target_link_libraries(chip_stubs PUBLIC xmsg::xmsg)

# Output of console_out_* goes to a buffer the tests can read.
add_library(console_out_stub STATIC stubs/console_out_stub.cpp)

# The other tasks and the board file as scripted stand-ins (commands, gw_console tests).
add_library(fw_stubs STATIC stubs/fw_stubs.cpp)
target_include_directories(fw_stubs PUBLIC ${FW} ${CMAKE_CURRENT_SOURCE_DIR}/../common stubs)
target_link_libraries(fw_stubs PUBLIC chip_stubs console_out_stub cosmos::common)
target_include_directories(console_out_stub PUBLIC ${FW} ${CMAKE_CURRENT_SOURCE_DIR}/../common stubs)
target_link_libraries(console_out_stub PUBLIC chip_stubs)

# libxmsg's own two-node test wire (in-memory byte queues between two real nodes). A test can
# put the firmware's code on one node and a simulated host on the other.
set(XTESTS ${CMAKE_CURRENT_SOURCE_DIR}/../external/libxmsg/extras/tests)
add_library(xmsg_testpair STATIC ${XTESTS}/pair/test_pair.c)
target_include_directories(xmsg_testpair PUBLIC ${XTESTS})
target_link_libraries(xmsg_testpair PUBLIC xmsg::xmsg)
if(WIN32)
    target_link_libraries(xmsg_testpair PUBLIC ws2_32)
endif()

function(fw_test name)
    add_executable(test_${name} test_${name}.cpp ${ARGN})
    target_include_directories(test_${name} PRIVATE ${FW} ${CMAKE_CURRENT_SOURCE_DIR}/../common stubs
        ${CMAKE_CURRENT_SOURCE_DIR}/../external/libxmsg/extras/tests)
    target_link_libraries(test_${name} PRIVATE chip_stubs console_out_stub xmsg_testpair)
    add_test(NAME ${name} COMMAND test_${name})
    set_tests_properties(${name} PROPERTIES PASS_REGULAR_EXPRESSION "TB_RESULT: PASS")
endfunction()

fw_test(settings ${FW}/settings.cpp)
fw_test(users ${FW}/settings.cpp ${FW}/users.cpp)
fw_test(sintran_accounts ${FW}/sintran_accounts.cpp)
fw_test(names ${FW}/names.cpp)
fw_test(cores)
fw_test(cli_view ${CMAKE_CURRENT_SOURCE_DIR}/../common/cli_view.cpp)
fw_test(term ${FW}/term.cpp ${FW}/settings.cpp ${FW}/names.cpp)
# cli_view.cpp: the console view both firmwares share. The command engine itself is in libxmsg
# (cli/cli.h) and is tested there (extras/tests/test_cli.c, test_console.c).
set(CLI ${CMAKE_CURRENT_SOURCE_DIR}/../common/cli_view.cpp)
fw_test(commands ${FW}/commands.cpp ${FW}/settings.cpp ${FW}/term.cpp ${FW}/names.cpp ${CLI} ${CMAKE_CURRENT_SOURCE_DIR}/../common/host_lines.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/shared_commands.cpp)
fw_test(gwc ${FW}/gw_console.cpp ${FW}/file_console.cpp ${FW}/settings.cpp ${FW}/users.cpp ${FW}/term.cpp ${FW}/names.cpp ${FW}/commands.cpp ${FW}/sintran_accounts.cpp ${CLI} ${CMAKE_CURRENT_SOURCE_DIR}/../common/host_lines.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/shared_commands.cpp)
target_link_libraries(test_commands PRIVATE fw_stubs)
target_link_libraries(test_gwc PRIVATE fw_stubs)

# common/board.cpp, the real file, on the PC (ESP32 and IDF calls are stand-ins: stubs/board_idf.*)
add_library(board_idf_stubs STATIC stubs/board_idf.cpp)
target_include_directories(board_idf_stubs PUBLIC stubs)
target_link_libraries(board_idf_stubs PUBLIC chip_stubs)
fw_test(board ${CMAKE_CURRENT_SOURCE_DIR}/../common/board.cpp)
target_link_libraries(test_board PRIVATE board_idf_stubs)
# common/update.cpp (the other firmware from GitHub) with the real board.cpp under it; the HTTPS
# connection (common/update_http.cpp, chip calls only) is a scripted stand-in in the test.
fw_test(update ${CMAKE_CURRENT_SOURCE_DIR}/../common/update.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/board.cpp)
target_link_libraries(test_update PRIVATE board_idf_stubs)
# common/usb_tx_task.cpp and common/usb_rx.cpp: the USB port of both firmwares, against a
# scripted host (stubs/USBCDC.h).
fw_test(usb ${CMAKE_CURRENT_SOURCE_DIR}/../common/usb_tx_task.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/usb_rx.cpp stubs/usb_stubs.cpp)
target_link_libraries(test_usb PRIVATE board_idf_stubs)

# common/console_out.cpp: where text and control frames for the host leave both firmwares. The
# real USB send code runs under it; the test plays each firmware's two functions (text console
# on or off, the STAT numbers).
fw_test(console_out ${CMAKE_CURRENT_SOURCE_DIR}/../common/console_out.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/usb_tx_task.cpp stubs/usb_stubs.cpp)
target_link_libraries(test_console_out PRIVATE board_idf_stubs)

# common/host_input.cpp: what the PC sends on the USB port, for both firmwares: control frames,
# the ESC ESC ESC hatch, the line editor, the lost host. The real USB and text-output code run
# with it against the scripted host; the test plays a firmware's table and the board's questions.
fw_test(host_input ${CMAKE_CURRENT_SOURCE_DIR}/../common/host_input.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/console_out.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/usb_tx_task.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/usb_rx.cpp stubs/usb_stubs.cpp)
target_link_libraries(test_host_input PRIVATE board_idf_stubs)

# common/wifi_station.cpp: joining the WiFi network and staying joined, for both firmwares,
# against a scripted network (the WiFi stand-in in stubs/board_idf.h).
fw_test(wifi_station ${CMAKE_CURRENT_SOURCE_DIR}/../common/wifi_station.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/host_lines.cpp)
target_link_libraries(test_wifi_station PRIVATE board_idf_stubs)

# common/host_lines.cpp: the key=value lines of STATE_REPLY that both firmwares send.
fw_test(host_lines ${CMAKE_CURRENT_SOURCE_DIR}/../common/host_lines.cpp)
target_link_libraries(test_host_lines PRIVATE board_idf_stubs)
# The same board.cpp built as for the S3 (its rate limits differ)
fw_test(board_s3 ${CMAKE_CURRENT_SOURCE_DIR}/../common/board.cpp)
target_link_libraries(test_board_s3 PRIVATE board_idf_stubs)
target_compile_definitions(test_board_s3 PRIVATE CONFIG_IDF_TARGET_ESP32S3=1)

# HDLCGW's own files. Same stand-ins, but HDLCGW's headers (its console_out.h, console_task.h ...
# are not XMSGGW's, though the names are the same), so these tests get their own include order.
set(HD ${CMAKE_CURRENT_SOURCE_DIR}/../HDLCGW)
add_library(hd_console_out_stub STATIC stubs/console_out_stub.cpp)
target_include_directories(hd_console_out_stub PUBLIC ${HD} ${CMAKE_CURRENT_SOURCE_DIR}/../common stubs)
target_link_libraries(hd_console_out_stub PUBLIC chip_stubs)
function(hd_test name)
    add_executable(test_${name} test_${name}.cpp ${ARGN})
    target_include_directories(test_${name} PRIVATE ${HD} ${CMAKE_CURRENT_SOURCE_DIR}/../common stubs
        ${CMAKE_CURRENT_SOURCE_DIR}/../external/libxmsg/extras/tests)
    target_link_libraries(test_${name} PRIVATE hd_console_out_stub board_idf_stubs chip_stubs)
    add_test(NAME ${name} COMMAND test_${name})
    set_tests_properties(${name} PROPERTIES PASS_REGULAR_EXPRESSION "TB_RESULT: PASS")
endfunction()
add_library(hd_stubs STATIC stubs/hd_stubs.cpp)
target_include_directories(hd_stubs PUBLIC ${HD} ${CMAKE_CURRENT_SOURCE_DIR}/../common stubs)
target_link_libraries(hd_stubs PUBLIC board_idf_stubs hd_console_out_stub xmsg::xmsg)
hd_test(hd_commands ${HD}/commands.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/board.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/cli_view.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/update.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/host_lines.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../common/shared_commands.cpp)
target_link_libraries(test_hd_commands PRIVATE hd_stubs)
