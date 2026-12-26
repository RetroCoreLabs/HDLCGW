/* See board_idf.h. */
#include "board_idf.h"

int stub_pin_level[64];
int stub_pin_input[64];
void pinMode(int, int) {}
void digitalWrite(int pin, int level) { if (pin >= 0 && pin < 64) stub_pin_level[pin] = level; }
int digitalRead(int pin) { return (pin >= 0 && pin < 64) ? stub_pin_input[pin] : 1; }

const char *esp_err_to_name(esp_err_t e) { return e == ESP_OK ? "ESP_OK" : "ESP_FAIL"; }

StubTask stub_last_task;
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *,
                                   UBaseType_t prio, TaskHandle_t *out, BaseType_t core)
{
    stub_last_task.fn = fn;
    snprintf(stub_last_task.name, sizeof stub_last_task.name, "%s", name);
    stub_last_task.stack = stack;
    stub_last_task.prio = prio;
    stub_last_task.core = core;
    if (stub_last_task.fail) return 0;   /* pdFAIL */
    stub_last_task.made++;
    if (out) *out = &stub_last_task;
    return pdPASS;
}
void vTaskDelete(TaskHandle_t) {}
UBaseType_t stub_stack_free = 5000;
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t) { return stub_stack_free; }
static int s_main_task;
TaskHandle_t stub_current_task = &s_main_task;
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return stub_current_task; }
void vTaskDelay(TickType_t t) { stub_set_millis(millis() + t); }   /* time passes, the test sees it */

/* ---- WiFi ---- */
StubWifi WiFi;
StubMdns MDNS;
StubNetworkEvents Network;
int StubWifi::scanNetworks(bool, bool)
{
    starts++;
    if (start_fails < scan_start_fail_first) { start_fails++; return WIFI_SCAN_FAILED; }
    polls = 0;
    return WIFI_SCAN_RUNNING;
}
int StubWifi::scanComplete()
{
    if (scan_dies) return WIFI_SCAN_FAILED;
    if (polls < scan_polls_to_finish) { polls++; return WIFI_SCAN_RUNNING; }
    return net_count;
}
esp_err_t esp_wifi_get_config(int, wifi_config_t *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    memcpy(cfg->sta.ssid, WiFi.joined_ssid, strlen(WiFi.joined_ssid));
    return ESP_OK;
}
esp_err_t esp_wifi_set_protocol(int, uint8_t) { return ESP_OK; }

/* ---- partitions and updates ---- */
StubOta stub_ota;
static esp_partition_t s_part[2] = {
    { ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, 0x10000, 0x1E0000, "app0" },
    { ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, 0x1F0000, 0x1E0000, "app1" },
};
void stub_set_slot_size(uint32_t size)
{
    s_part[0].size = size;
    s_part[1].size = size;
    s_part[1].address = s_part[0].address + size;
}
static int slot_of(const esp_partition_t *p) { return (p == &s_part[0]) ? 0 : (p == &s_part[1]) ? 1 : -1; }
const esp_partition_t *esp_partition_find_first(esp_partition_type_t t, esp_partition_subtype_t s, const char *)
{
    if (t != ESP_PARTITION_TYPE_APP) return nullptr;
    if (s == ESP_PARTITION_SUBTYPE_APP_OTA_0) return &s_part[0];
    if (s == ESP_PARTITION_SUBTYPE_APP_OTA_1) return &s_part[1];
    return nullptr;
}
const esp_app_desc_t *esp_app_get_description(void)
{
    static esp_app_desc_t d;
    snprintf(d.version, sizeof d.version, "%s", stub_ota.version[stub_ota.running]);
    memset(d.app_elf_sha256, 0, sizeof d.app_elf_sha256);
    d.app_elf_sha256[0] = stub_ota.id[stub_ota.running];
    return &d;
}
const esp_partition_t *esp_ota_get_running_partition(void) { return &s_part[stub_ota.running]; }
const esp_partition_t *esp_ota_get_boot_partition(void) { return &s_part[stub_ota.boot]; }
esp_err_t esp_ota_get_partition_description(const esp_partition_t *p, esp_app_desc_t *d)
{
    int i = slot_of(p);
    if (i < 0 || !stub_ota.has_fw[i]) return ESP_FAIL;
    memset(d, 0, sizeof *d);
    snprintf(d->version, sizeof d->version, "%s", stub_ota.version[i]);
    d->app_elf_sha256[0] = stub_ota.id[i];
    return ESP_OK;
}
esp_err_t esp_ota_begin(const esp_partition_t *p, size_t size, esp_ota_handle_t *out)
{
    int i = slot_of(p);
    stub_ota.begin_calls++;
    stub_set_millis(millis() + stub_ota.begin_takes_ms);
    if (stub_ota.begin_rc != ESP_OK || i < 0) return ESP_FAIL;
    stub_ota.has_fw[i] = false;              /* erased */
    stub_ota.open_slot = i;
    stub_ota.begin_size = size;
    stub_ota.written.clear();
    *out = 77u;
    return ESP_OK;
}
esp_err_t esp_ota_write(esp_ota_handle_t h, const void *data, size_t len)
{
    stub_set_millis(millis() + stub_ota.write_takes_ms);
    if (h != 77u || stub_ota.open_slot < 0 || stub_ota.write_rc != ESP_OK) return ESP_FAIL;
    stub_ota.written.append((const char *)data, len);
    return ESP_OK;
}
esp_err_t esp_ota_end(esp_ota_handle_t h)
{
    int i = stub_ota.open_slot;
    stub_ota.end_calls++;
    stub_set_millis(millis() + stub_ota.end_takes_ms);
    if (h != 77u || i < 0) return ESP_FAIL;
    stub_ota.open_slot = -1;
    if (stub_ota.end_rc != ESP_OK) return stub_ota.end_rc;
    stub_ota.has_fw[i] = true;
    stub_ota.id[i] = (uint8_t)(0xB0 + i);    /* another image than before */
    stub_ota.state[i] = ESP_OTA_IMG_NEW;
    return ESP_OK;
}
esp_err_t esp_ota_abort(esp_ota_handle_t h)
{
    stub_ota.abort_calls++;
    if (h != 77u || stub_ota.open_slot < 0) return ESP_FAIL;
    stub_ota.open_slot = -1;
    return ESP_OK;
}
esp_err_t esp_ota_get_state_partition(const esp_partition_t *p, esp_ota_img_states_t *s)
{
    int i = slot_of(p);
    if (i < 0) return ESP_FAIL;
    *s = stub_ota.state[i];
    return ESP_OK;
}
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p)
{
    stub_ota.set_boot_calls++;
    if (stub_ota.set_boot_rc == ESP_OK && slot_of(p) >= 0) stub_ota.boot = slot_of(p);
    return stub_ota.set_boot_rc;
}
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void)
{
    stub_ota.valid_calls++;
    stub_ota.state[stub_ota.running] = ESP_OTA_IMG_VALID;
    return ESP_OK;
}
void esp_restart(void) { stub_ota.restart_calls++; }

/* ---- flash, efuse, chip ---- */
esp_err_t esp_flash_read(void *, void *buf, uint32_t, uint32_t len)
{
    uint8_t *b = (uint8_t *)buf;
    memset(b, 0, len);
    if (len >= 4) { b[0] = ESP_IMAGE_HEADER_MAGIC; b[2] = 2; }   /* a bootloader image header */
    return ESP_OK;
}
esp_err_t esp_flash_read_id(void *, uint32_t *id) { *id = 0x1640EF; return ESP_OK; }
esp_err_t esp_flash_get_physical_size(void *, uint32_t *size) { *size = 4u * 1024u * 1024u; return ESP_OK; }
int esp_efuse_get_field_size(const esp_efuse_desc_t *const *) { return 3; }
esp_err_t esp_efuse_read_field_blob(const esp_efuse_desc_t *const *, void *dst, size_t bits)
{
    memset(dst, 0, (bits + 7) / 8);
    return ESP_OK;
}
esp_err_t esp_efuse_mac_get_default(uint8_t *mac)
{
    static const uint8_t m[6] = { 0x7C, 0xDF, 0xA1, 0x00, 0x11, 0x22 };
    memcpy(mac, m, 6);
    return ESP_OK;
}
static const esp_efuse_desc_t s_ef = { 0 };
static const esp_efuse_desc_t *const s_field[] = { &s_ef, nullptr };
const esp_efuse_desc_t *const ESP_EFUSE_PKG_VERSION[] = { &s_ef, nullptr };
const esp_efuse_desc_t *const ESP_EFUSE_BLK_VERSION_MAJOR[] = { &s_ef, nullptr };
const esp_efuse_desc_t *const ESP_EFUSE_BLK_VERSION_MINOR[] = { &s_ef, nullptr };
const esp_efuse_desc_t *const ESP_EFUSE_FLASH_VERSION[] = { &s_ef, nullptr };
const esp_efuse_desc_t *const ESP_EFUSE_PSRAM_VERSION[] = { &s_ef, nullptr };
const esp_efuse_desc_t *const ESP_EFUSE_DIS_USB[] = { &s_ef, nullptr };
const esp_efuse_desc_t *const ESP_EFUSE_DIS_USB_DOWNLOAD_MODE[] = { &s_ef, nullptr };
const esp_efuse_desc_t *const ESP_EFUSE_USB_EXCHG_PINS[] = { &s_ef, nullptr };
const esp_efuse_desc_t *const ESP_EFUSE_USB_EXT_PHY_ENABLE[] = { &s_ef, nullptr };
const esp_efuse_desc_t *const ESP_EFUSE_VDD_SPI_FORCE[] = { &s_ef, nullptr };
const esp_efuse_desc_t *const ESP_EFUSE_VDD_SPI_TIEH[] = { &s_ef, nullptr };
const esp_efuse_desc_t *const ESP_EFUSE_VDD_SPI_XPD[] = { &s_ef, nullptr };
const esp_efuse_desc_t *const ESP_EFUSE_OPTIONAL_UNIQUE_ID[] = { &s_ef, nullptr };
void esp_chip_info(esp_chip_info_t *c)
{
    c->features = CHIP_FEATURE_WIFI_BGN;
    c->revision = 101;
    c->cores = (uint8_t)SOC_CPU_CORES_NUM;
    c->model = 2;
}
extern "C" size_t heap_caps_get_free_size(unsigned) { return 200000; }
extern "C" size_t heap_caps_get_minimum_free_size(unsigned) { return 150000; }
extern "C" size_t heap_caps_get_largest_free_block(unsigned) { return 100000; }

esp_reset_reason_t stub_reset_reason = ESP_RST_POWERON;
int stub_rom_reset_reason = 1;
esp_reset_reason_t esp_reset_reason(void) { return stub_reset_reason; }
int esp_rom_get_reset_reason(int) { return stub_rom_reset_reason; }

int stub_usb_restart_mode = -1;
void usb_persist_restart(int mode) { stub_usb_restart_mode = mode; }
char stub_tz_env[80];
char stub_ntp_tz[80];
int setenv(const char *name, const char *value, int)
{
    if (strcmp(name, "TZ") == 0) snprintf(stub_tz_env, sizeof stub_tz_env, "%s", value);
    return 0;
}
void configTzTime(const char *tz, const char *, const char *) { snprintf(stub_ntp_tz, sizeof stub_ntp_tz, "%s", tz); }

/* ---- software timers ---- */
TimerHandle_t xTimerCreate(const char *name, TickType_t period, UBaseType_t, void *, TimerCallbackFunction_t fn)
{
    StubTimer *t = new StubTimer();
    t->fn = fn;
    t->period = period;
    t->running = false;
    t->name = name;
    return t;
}
BaseType_t xTimerStart(TimerHandle_t t, TickType_t) { t->running = true; return pdPASS; }
BaseType_t xTimerStop(TimerHandle_t t, TickType_t) { t->running = false; return pdPASS; }
BaseType_t xTimerChangePeriod(TimerHandle_t t, TickType_t period, TickType_t) { t->period = period; return pdPASS; }
