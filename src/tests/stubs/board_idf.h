/* Stand-ins for the ESP32 and ESP-IDF headers common/board.cpp includes, for the PC tests only.
 * Only what board.cpp calls. Where a call needs an answer, stubs/board_idf.cpp gives one a
 * test can set (WiFi scan results, the state of the firmware slots, the reset cause). */
#ifndef STUB_BOARD_IDF_H
#define STUB_BOARD_IDF_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <string>
#include "Arduino.h"
#include "freertos/FreeRTOS.h"
#include "esp_heap_caps.h"
#include "Preferences.h"

/* ---- Arduino pins ---- */
#define LED_BUILTIN 15
#define OUTPUT 1
#define INPUT_PULLUP 2
#define HIGH 1
#define LOW 0
void pinMode(int pin, int mode);
void digitalWrite(int pin, int level);
int digitalRead(int pin);
/** Test control: what the pins last got, and what a read returns. */
extern int stub_pin_level[64];
extern int stub_pin_input[64];

/* ---- Arduino String (only what board.cpp does with one) ---- */
class String
{
public:
    String() {}
    String(const char *s) : v(s) {}
    const char *c_str() const { return v.c_str(); }
    size_t length() const { return v.size(); }
    std::string v;
};

/* ---- errors ---- */
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL (-1)
const char *esp_err_to_name(esp_err_t e);

/* ---- tasks ---- */
typedef void *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);
#define tskNO_AFFINITY 0x7FFFFFFF
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg,
                                   UBaseType_t prio, TaskHandle_t *out, BaseType_t core);
void vTaskDelay(TickType_t t);
/** The task that is running: stub_current_task, which a test sets to play another task. */
extern TaskHandle_t stub_current_task;
TaskHandle_t xTaskGetCurrentTaskHandle(void);
/** Test control: the last task made. `fail` makes the next creations answer pdFAIL (no memory). */
struct StubTask { TaskFunction_t fn; char name[32]; uint32_t stack; UBaseType_t prio; int core; int made; bool fail; };
extern StubTask stub_last_task;
void vTaskDelete(TaskHandle_t t);
/** Free stack of a task at its lowest: stub_stack_free, 5000 unless a test sets it. */
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t t);
extern UBaseType_t stub_stack_free;

/* ---- software timers (HDLCGW's BLINK): a timer is made and remembered, the test calls it ---- */
typedef struct StubTimer *TimerHandle_t;
typedef void (*TimerCallbackFunction_t)(TimerHandle_t);
struct StubTimer { TimerCallbackFunction_t fn; TickType_t period; bool running; const char *name; };
TimerHandle_t xTimerCreate(const char *name, TickType_t period, UBaseType_t auto_reload, void *id,
                           TimerCallbackFunction_t fn);
BaseType_t xTimerStart(TimerHandle_t t, TickType_t wait);
BaseType_t xTimerStop(TimerHandle_t t, TickType_t wait);
BaseType_t xTimerChangePeriod(TimerHandle_t t, TickType_t period, TickType_t wait);

/* ---- WiFi ---- */
#define WIFI_OFF 0
#define WIFI_MODE_STA 1
#define WIFI_STA 1
/* wl_status_t, WiFiType.h in core 3.3.12 */
#define WL_IDLE_STATUS 0
#define WL_NO_SSID_AVAIL 1
#define WL_CONNECTED 3
#define WL_CONNECT_FAILED 4
#define WL_CONNECTION_LOST 5
#define WL_DISCONNECTED 6
#define WL_STOPPED 254   /* the station was never started, or was stopped (STA.cpp, core 3.3.12) */
#define WIFI_SCAN_FAILED (-2)
#define WIFI_SCAN_RUNNING (-1)
#define WIFI_AUTH_OPEN 0
#define WIFI_AUTH_WPA2_PSK 3
#define WIFI_IF_STA 0
#define WIFI_PROTOCOL_11B 1
typedef struct { struct { uint8_t ssid[33]; uint8_t password[65]; } sta; } wifi_config_t;
esp_err_t esp_wifi_get_config(int ifx, wifi_config_t *cfg);
esp_err_t esp_wifi_set_protocol(int ifx, uint8_t proto);

/** An IPv4 address the way IPAddress gives it: a number (first part in the low byte) and text. */
struct StubIp
{
    uint32_t v = 0;
    operator uint32_t() const { return v; }
    String toString() const
    {
        char t[20];
        snprintf(t, sizeof t, "%u.%u.%u.%u", (unsigned)(v & 0xFFu), (unsigned)((v >> 8) & 0xFFu),
                 (unsigned)((v >> 16) & 0xFFu), (unsigned)(v >> 24));
        return String(t);
    }
};

/** What a test sets for a scan. */
struct StubNetwork { const char *ssid; int rssi; int channel; int auth; };
struct StubWifi
{
    int mode_value = 1;           /* WIFI_MODE_STA */
    int status_value = WL_DISCONNECTED;
    int enable_sta_ok = 1;
    int scan_start_fail_first = 0;/* this many starts answer WIFI_SCAN_FAILED first (radio busy) */
    int scan_polls_to_finish = 0; /* scanComplete() answers WIFI_SCAN_RUNNING this many times first */
    bool scan_dies = false;       /* scanComplete() answers WIFI_SCAN_FAILED: the scan stopped */
    int starts = 0, deletes = 0, disconnects = 0;
    const StubNetwork *nets = nullptr;
    int net_count = 0;

    int getMode() { return mode_value; }
    bool mode(int m) { mode_value = m; mode_sets++; return true; }
    int status() { return status_value; }
    bool enableSTA(bool) { if (enable_sta_ok) mode_value |= 1; return enable_sta_ok != 0; }
    void scanDelete() { deletes++; }
    int scanNetworks(bool async, bool show_hidden);
    int scanComplete();
    bool disconnect(bool radio_off, bool) { disconnects++; if (radio_off) radio_offs++; return true; }

    /* The station (common/wifi_station.cpp). A test sets status_value to play the network;
     * begin() does not change it, as on the chip, where the answer comes later. */
    int begins = 0, mode_sets = 0, radio_offs = 0;
    char begin_ssid[33] = "", begin_pass[65] = "", hostname[33] = "";
    bool begin_open = false;      /* the last begin() gave no password (an open network) */
    bool sleep_on = true, persistent_on = true;
    uint32_t ip = 0x2801A8C0u;    /* 192.168.1.40, first number in the low byte */
    int rssi_value = -60;
    void persistent(bool p) { persistent_on = p; }
    void setSleep(bool s) { sleep_on = s; }
    void setHostname(const char *h) { snprintf(hostname, sizeof hostname, "%s", h); }
    int begin(const char *ssid, const char *pass)
    {
        begins++;
        snprintf(begin_ssid, sizeof begin_ssid, "%s", ssid);
        begin_open = (pass == NULL);
        snprintf(begin_pass, sizeof begin_pass, "%s", (pass != NULL) ? pass : "");
        return status_value;
    }
    StubIp localIP() { StubIp a; a.v = ip; return a; }
    int RSSI() { return rssi_value; }
    String SSID(uint8_t i) { return String(nets[i].ssid); }
    int RSSI(uint8_t i) { return nets[i].rssi; }
    int channel(uint8_t i) { return nets[i].channel; }
    int encryptionType(uint8_t i) { return nets[i].auth; }
    int polls = 0;
    int start_fails = 0;
    char joined_ssid[33] = "";   /* what esp_wifi_get_config() says is configured */
    void reset() { *this = StubWifi(); }
};
extern StubWifi WiFi;

/* ---- the name on the network (ESPmDNS.h) and the driver's events (Network.h) ---- */
struct StubMdns
{
    int begins = 0;
    bool begin_ok = true;
    char name[33] = "";
    bool begin(const char *n) { begins++; snprintf(name, sizeof name, "%s", n); return begin_ok; }
    void reset() { *this = StubMdns(); }
};
extern StubMdns MDNS;

typedef int arduino_event_id_t;
#define ARDUINO_EVENT_WIFI_STA_DISCONNECTED 5
typedef struct { struct { uint8_t reason; } wifi_sta_disconnected; } arduino_event_info_t;
typedef void (*StubEventCb)(arduino_event_id_t, arduino_event_info_t);
struct StubNetworkEvents
{
    StubEventCb cb = nullptr;
    int hooks = 0;                /* onEvent() calls */
    int hooked_event = 0;
    void onEvent(StubEventCb c, arduino_event_id_t e) { cb = c; hooked_event = e; hooks++; }
    /** Test control: the driver says the station was disconnected, with a reason. */
    void disconnected(uint8_t reason)
    {
        arduino_event_info_t i;
        i.wifi_sta_disconnected.reason = reason;
        if (cb != nullptr) cb(ARDUINO_EVENT_WIFI_STA_DISCONNECTED, i);
    }
    void reset() { *this = StubNetworkEvents(); }
};
extern StubNetworkEvents Network;

/* ---- partitions and updates ---- */
typedef enum { ESP_PARTITION_TYPE_APP = 0 } esp_partition_type_t;
typedef enum { ESP_PARTITION_SUBTYPE_APP_OTA_0 = 0x10, ESP_PARTITION_SUBTYPE_APP_OTA_1 = 0x11 } esp_partition_subtype_t;
typedef struct { esp_partition_type_t type; esp_partition_subtype_t subtype; uint32_t address; uint32_t size; char label[17]; } esp_partition_t;
const esp_partition_t *esp_partition_find_first(esp_partition_type_t t, esp_partition_subtype_t s, const char *label);
typedef struct
{
    char version[32];
    char project_name[32];
    char time[16];
    char date[16];
    char idf_ver[32];
    uint8_t app_elf_sha256[32];
} esp_app_desc_t;
const esp_app_desc_t *esp_app_get_description(void);
typedef enum { ESP_OTA_IMG_NEW = 0, ESP_OTA_IMG_PENDING_VERIFY = 1, ESP_OTA_IMG_VALID = 2, ESP_OTA_IMG_INVALID = 3,
               ESP_OTA_IMG_ABORTED = 4, ESP_OTA_IMG_UNDEFINED = -1 } esp_ota_img_states_t;
const esp_partition_t *esp_ota_get_running_partition(void);
const esp_partition_t *esp_ota_get_boot_partition(void);
esp_err_t esp_ota_get_partition_description(const esp_partition_t *p, esp_app_desc_t *d);
esp_err_t esp_ota_get_state_partition(const esp_partition_t *p, esp_ota_img_states_t *s);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p);
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void);
/* Writing a slot. begin empties it; end makes it hold a firmware again (a new image: its mark
 * changes), unless the test says the chip refuses it. */
typedef uint32_t esp_ota_handle_t;
#define OTA_WITH_SEQUENTIAL_WRITES 0xfffffffe   /* esp_ota_ops.h: erase as the writes go */
esp_err_t esp_ota_begin(const esp_partition_t *p, size_t size, esp_ota_handle_t *out);
esp_err_t esp_ota_write(esp_ota_handle_t h, const void *data, size_t len);
esp_err_t esp_ota_end(esp_ota_handle_t h);
esp_err_t esp_ota_abort(esp_ota_handle_t h);
void esp_restart(void);
/** Test control: the size of both slots (slot 2 starts where slot 1 ends). The table starts,
 *  and stub_ota = StubOta() leaves it, as the layout the boards have now: 0x1E0000. */
void stub_set_slot_size(uint32_t size);
/** Test control: what the OTA calls were asked, and what they answer. */
struct StubOta
{
    int running = 0;                         /* slot the running firmware is in */
    int boot = 0;                            /* slot the next start uses */
    bool has_fw[2] = { true, true };         /* does the slot hold an image */
    esp_ota_img_states_t state[2] = { ESP_OTA_IMG_VALID, ESP_OTA_IMG_VALID };
    esp_err_t set_boot_rc = ESP_OK;
    int set_boot_calls = 0, valid_calls = 0, restart_calls = 0;
    char version[2][32] = { "slot-0-fw", "slot-1-fw" };
    uint8_t id[2] = { 0xA0, 0xA1 };          /* first byte of each image's mark (ELF SHA-256) */
    /* writing a slot */
    esp_err_t begin_rc = ESP_OK, write_rc = ESP_OK, end_rc = ESP_OK;
    int begin_calls = 0, end_calls = 0, abort_calls = 0;
    int open_slot = -1;                      /* slot being written, -1 none */
    size_t begin_size = 0;
    std::string written;                     /* every byte given to esp_ota_write */
    unsigned long begin_takes_ms = 0, write_takes_ms = 0, end_takes_ms = 0;   /* the clock moves on by this in each call */
};
extern StubOta stub_ota;

/* ---- flash, efuse, chip ---- */
typedef struct { int dummy; } esp_efuse_desc_t;
#define ESP_IMAGE_HEADER_MAGIC 0xE9
#define CONFIG_BOOTLOADER_OFFSET_IN_FLASH 0x1000
esp_err_t esp_flash_read(void *chip, void *buf, uint32_t addr, uint32_t len);
esp_err_t esp_flash_read_id(void *chip, uint32_t *id);
esp_err_t esp_flash_get_physical_size(void *chip, uint32_t *size);
int esp_efuse_get_field_size(const esp_efuse_desc_t *const *field);
esp_err_t esp_efuse_read_field_blob(const esp_efuse_desc_t *const *field, void *dst, size_t bits);
esp_err_t esp_efuse_mac_get_default(uint8_t *mac);
extern const esp_efuse_desc_t *const ESP_EFUSE_PKG_VERSION[];
extern const esp_efuse_desc_t *const ESP_EFUSE_BLK_VERSION_MAJOR[];
extern const esp_efuse_desc_t *const ESP_EFUSE_BLK_VERSION_MINOR[];
extern const esp_efuse_desc_t *const ESP_EFUSE_FLASH_VERSION[];
extern const esp_efuse_desc_t *const ESP_EFUSE_PSRAM_VERSION[];
extern const esp_efuse_desc_t *const ESP_EFUSE_DIS_USB[];
extern const esp_efuse_desc_t *const ESP_EFUSE_DIS_USB_DOWNLOAD_MODE[];
extern const esp_efuse_desc_t *const ESP_EFUSE_USB_EXCHG_PINS[];
extern const esp_efuse_desc_t *const ESP_EFUSE_USB_EXT_PHY_ENABLE[];
extern const esp_efuse_desc_t *const ESP_EFUSE_VDD_SPI_FORCE[];
extern const esp_efuse_desc_t *const ESP_EFUSE_VDD_SPI_TIEH[];
extern const esp_efuse_desc_t *const ESP_EFUSE_VDD_SPI_XPD[];
extern const esp_efuse_desc_t *const ESP_EFUSE_OPTIONAL_UNIQUE_ID[];
typedef struct { uint32_t features; uint16_t revision; uint8_t cores; int model; } esp_chip_info_t;
#define CHIP_FEATURE_WIFI_BGN 1
#define CHIP_FEATURE_BT 2
#define CHIP_FEATURE_BLE 4
#define CHIP_FEATURE_EMB_PSRAM 8
void esp_chip_info(esp_chip_info_t *c);
#define MALLOC_CAP_DMA 8
#define MALLOC_CAP_32BIT 16
#ifdef __cplusplus
extern "C" {
#endif
size_t heap_caps_get_free_size(unsigned caps);
size_t heap_caps_get_minimum_free_size(unsigned caps);
size_t heap_caps_get_largest_free_block(unsigned caps);
#ifdef __cplusplus
}
#endif

/* ---- reset cause ---- */
typedef enum { ESP_RST_UNKNOWN = 0, ESP_RST_POWERON = 1, ESP_RST_SW = 3, ESP_RST_PANIC = 4, ESP_RST_INT_WDT = 5,
               ESP_RST_TASK_WDT = 6, ESP_RST_WDT = 7, ESP_RST_DEEPSLEEP = 8, ESP_RST_BROWNOUT = 9 } esp_reset_reason_t;
esp_reset_reason_t esp_reset_reason(void);
int esp_rom_get_reset_reason(int cpu);
extern esp_reset_reason_t stub_reset_reason;
extern int stub_rom_reset_reason;

/* ---- USB restart, time zone ---- */
#define RESTART_BOOTLOADER 1
void usb_persist_restart(int mode);
extern int stub_usb_restart_mode;
int setenv(const char *name, const char *value, int overwrite);
void configTzTime(const char *tz, const char *server1, const char *server2);
extern char stub_tz_env[80];
extern char stub_ntp_tz[80];
#endif
