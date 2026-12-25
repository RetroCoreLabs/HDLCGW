/* The USB port as a scripted host, for the PC tests: see USBCDC.h in this folder. */
#include <string.h>

#include "Arduino.h"
#include "USBCDC.h"

USBCDC Serial;
UsbHost usb_host;
USBCDC *devices[1] = { &Serial };

size_t USBCDC::write(const uint8_t *bytes, size_t n)
{
    size_t take = n;
    int call = usb_host.writes++;

    if ((size_t)call < usb_host.write_ms.size())
    {
        stub_set_millis(millis() + usb_host.write_ms[(size_t)call]);   /* the write took time */
    }
    if ((size_t)call < usb_host.takes.size())
    {
        int t = usb_host.takes[(size_t)call];
        if (t < 0)
        {
            usb_host.open = false;   /* the program on the PC closed the port */
            return 0;
        }
        take = ((size_t)t < n) ? (size_t)t : n;
    }
    usb_host.got.append((const char *)bytes, take);
    return take;
}

void USBCDC::onEvent(int event, esp_event_handler_t handler)
{
    usb_host.event_hooks++;
    if (event == ARDUINO_USB_CDC_DISCONNECTED_EVENT)
    {
        usb_host.on_disconnected = handler;
    }
    else if (event == ARDUINO_USB_CDC_RX_OVERFLOW_EVENT)
    {
        usb_host.on_rx_overflow = handler;
    }
}

size_t USBCDC::println(const char *text)
{
    usb_host.printed += text;
    usb_host.printed += "\r\n";
    return strlen(text) + 2u;
}

void USBCDC::flush(void) { usb_host.flushes++; }

void USBCDC::_onLineCoding(uint32_t bit_rate, uint8_t, uint8_t, uint8_t)
{
    usb_host.coding_calls++;
    usb_host.coding_rate = bit_rate;
}

void USBCDC::_onLineState(bool dtr, bool rts)
{
    usb_host.state_calls++;
    usb_host.dtr = dtr;
    usb_host.rts = rts;
}

bool tud_cdc_n_connected(uint8_t) { return usb_host.open; }

uint32_t tud_cdc_n_read(uint8_t, void *buf, uint32_t max)
{
    if (usb_host.packets.empty())
    {
        return 0;
    }
    /* One packet per call; what does not fit stays for the next call. */
    std::string &p = usb_host.packets.front();
    uint32_t n = (p.size() < max) ? (uint32_t)p.size() : max;
    memcpy(buf, p.data(), n);
    p.erase(0, n);
    if (p.empty())
    {
        usb_host.packets.erase(usb_host.packets.begin());
    }
    return n;
}

uint8_t tud_cdc_n_get_line_state(uint8_t) { return usb_host.line_state; }

void tud_cdc_n_get_line_coding(uint8_t, cdc_line_coding_t *coding) { *coding = usb_host.coding; }
