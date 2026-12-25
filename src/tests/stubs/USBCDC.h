/* Stand-in for the Arduino core's USBCDC.h and the TinyUSB CDC calls, for the PC tests only.
 * The firmware's USB files (common/usb_rx.cpp, common/usb_tx_task.cpp) run against it.
 * It follows the real ones' rules as read in core 3.3.12:
 *  - USBCDC::write() takes what the host fetches and may take less than asked, or nothing;
 *  - tud_cdc_n_read() hands over at most one waiting packet per call and 0 when none waits;
 *  - tud_cdc_n_connected() is true while the host has the port open (DTR set).
 * A test scripts what the host does through the usb_host object. */
#ifndef STUB_USBCDC_H
#define STUB_USBCDC_H
#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

/** TinyUSB's line coding, the same fields in the same order. */
typedef struct
{
    uint32_t bit_rate;
    uint8_t stop_bits;
    uint8_t parity;
    uint8_t data_bits;
} cdc_line_coding_t;

class USBCDC
{
public:
    size_t write(const uint8_t *bytes, size_t n);
    size_t println(const char *text);
    void flush(void);
    void _onLineCoding(uint32_t bit_rate, uint8_t stop_bits, uint8_t parity, uint8_t data_bits);
    void _onLineState(bool dtr, bool rts);
};
extern USBCDC Serial;

/** What the test makes the host do, and what the firmware did to it. */
struct UsbHost
{
    bool open = true;                 /* the host has the port open (tud_cdc_n_connected) */
    std::vector<int> takes;           /* the host takes at most this many bytes per write(), in
                                         order; when used up, everything. A negative number
                                         closes the port at that write. */
    std::vector<unsigned> write_ms;   /* each write() lasts this long, in order; then 0 */
    std::string got;                  /* every byte the host was given */
    std::string printed;              /* println() text */
    int writes = 0;                   /* write() calls */
    int flushes = 0;                  /* flush() calls */
    std::vector<std::string> packets; /* packets waiting for tud_cdc_n_read(), in order */
    uint8_t line_state = 0;           /* bit 0 DTR, bit 1 RTS */
    cdc_line_coding_t coding = { 115200, 0, 0, 8 };
    int coding_calls = 0;             /* Serial._onLineCoding() calls */
    uint32_t coding_rate = 0;         /* the rate of the last one */
    int state_calls = 0;              /* Serial._onLineState() calls */
    bool dtr = false, rts = false;    /* what the last one said */
    void reset() { *this = UsbHost(); }
};
extern UsbHost usb_host;

/** The core's table of CDC objects (USBCDC.cpp): usb_rx_begin() empties entry 0. */
extern USBCDC *devices[];

bool tud_cdc_n_connected(uint8_t itf);
uint32_t tud_cdc_n_read(uint8_t itf, void *buf, uint32_t max);
uint8_t tud_cdc_n_get_line_state(uint8_t itf);
void tud_cdc_n_get_line_coding(uint8_t itf, cdc_line_coding_t *coding);
#endif
