/* Implementations of the stand-ins for the chip's own calls, for the PC tests only.
 * See stubs/Preferences.h for the rules the NVS model follows and where they were read. */
#include "Arduino.h"
#include "Preferences.h"
#include "esp_random.h"
#include "mbedtls/pkcs5.h"
#include "freertos/semphr.h"

#include <map>
#include <string>

extern "C" {
#include <libxmsg/auth/auth_hash.h>
}

/* ------------------------------------------------------------------ clock */

static unsigned long s_now = 0;
unsigned long millis(void) { return s_now; }
void delay(unsigned long ms) { s_now += ms; }
void stub_set_millis(unsigned long now) { s_now = now; }

/* ------------------------------------------------------------- semaphores */

struct stub_sem
{
    int held;        /* how many takes are open */
    bool recursive;
};
static int s_held_total = 0;

extern "C" {
SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    return (SemaphoreHandle_t)calloc(1, sizeof(stub_sem));
}
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void)
{
    stub_sem *s = (stub_sem *)calloc(1, sizeof(stub_sem));
    s->recursive = true;
    return s;
}
void vSemaphoreDelete(SemaphoreHandle_t s) { free(s); }
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait)
{
    (void)wait;
    if (s->held > 0) return pdFALSE;   /* one thread: nobody could give it while we wait */
    s->held = 1;
    s_held_total++;
    return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t s)
{
    if (s->held == 0) return pdFALSE;   /* giving a mutex that is not held fails on the chip too */
    s->held = 0;
    s_held_total--;
    return pdTRUE;
}
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t wait)
{
    (void)wait;
    if (s->held == 0) s_held_total++;
    s->held++;
    return pdTRUE;
}
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t s)
{
    if (s->held == 0) return pdFALSE;
    s->held--;
    if (s->held == 0) s_held_total--;
    return pdTRUE;
}
int stub_sem_held_count(void) { return s_held_total; }
}

/* ----------------------------------------------------------------- random */

extern "C" void esp_fill_random(void *buf, size_t len)
{
    static uint32_t x = 12345u;
    uint8_t *p = (uint8_t *)buf;
    for (size_t i = 0; i < len; i++)
    {
        x = x * 1664525u + 1013904223u;
        p[i] = (uint8_t)(x >> 24);
    }
}

/* ------------------------------------------------------------------ mbedtls */

extern "C" int mbedtls_pkcs5_pbkdf2_hmac_ext(mbedtls_md_type_t md_alg, const unsigned char *password,
                                             size_t plen, const unsigned char *salt, size_t slen,
                                             unsigned int iteration_count, uint32_t key_length,
                                             unsigned char *output)
{
    if (md_alg != MBEDTLS_MD_SHA256) return -1;
    return auth_pbkdf2_sha256(password, plen, salt, slen, iteration_count, output, key_length);
}

/* -------------------------------------------------------------------- NVS */

namespace {
struct Value
{
    char type;   /* 'u' = uint16, 'c' = uint8, 'l' = uint32, 's' = string, 'b' = bytes */
    uint32_t u;
    std::string s;
};
typedef std::map<std::string, Value> Space;
std::map<std::string, Space> g_nvs;   /* only a namespace written to is in here */
int g_open = 0;
}

bool stub_nvs_refuse_writes = false;
void stub_nvs_erase_all(void) { g_nvs.clear(); }
int stub_nvs_open_handles(void) { return g_open; }

Preferences::Preferences() : _started(false), _readOnly(false) { _ns[0] = '\0'; }
Preferences::~Preferences() { end(); }

bool Preferences::begin(const char *name, bool readOnly, const char *partition_label)
{
    (void)partition_label;
    if (_started) return false;
    if (name == nullptr || name[0] == '\0' || strlen(name) > 15) return false;
    if (readOnly && g_nvs.find(name) == g_nvs.end()) return false;   /* ESP_ERR_NVS_NOT_FOUND */
    if (!readOnly) (void)g_nvs[name];
    _readOnly = readOnly;
    strcpy(_ns, name);
    _started = true;
    g_open++;
    return true;
}

void Preferences::end()
{
    if (!_started) return;
    _started = false;
    g_open--;
}

bool Preferences::isKey(const char *key)
{
    if (!_started || key == nullptr) return false;
    return g_nvs[_ns].count(key) != 0;
}

bool Preferences::remove(const char *key)
{
    if (!_started || key == nullptr || _readOnly) return false;
    return g_nvs[_ns].erase(key) != 0;   /* nvs_erase_key fails when the key is missing */
}

uint16_t Preferences::getUShort(const char *key, uint16_t d)
{
    if (!_started || key == nullptr) return d;
    Space &sp = g_nvs[_ns];
    Space::iterator it = sp.find(key);
    return (it != sp.end() && it->second.type == 'u') ? it->second.u : d;
}

size_t Preferences::putUShort(const char *key, uint16_t v)
{
    if (!_started || key == nullptr || _readOnly || stub_nvs_refuse_writes || strlen(key) > 15) return 0;
    Value x;
    x.type = 'u';
    x.u = v;
    g_nvs[_ns][key] = x;
    return 2;
}

uint8_t Preferences::getUChar(const char *key, uint8_t d)
{
    if (!_started || key == nullptr) return d;
    Space &sp = g_nvs[_ns];
    Space::iterator it = sp.find(key);
    return (it != sp.end() && it->second.type == 'c') ? (uint8_t)it->second.u : d;
}

size_t Preferences::putUChar(const char *key, uint8_t v)
{
    if (!_started || key == nullptr || _readOnly || stub_nvs_refuse_writes || strlen(key) > 15) return 0;
    Value x;
    x.type = 'c';
    x.u = v;
    g_nvs[_ns][key] = x;
    return 1;
}

uint32_t Preferences::getULong(const char *key, uint32_t d)
{
    if (!_started || key == nullptr) return d;
    Space &sp = g_nvs[_ns];
    Space::iterator it = sp.find(key);
    return (it != sp.end() && it->second.type == 'l') ? it->second.u : d;
}

size_t Preferences::putULong(const char *key, uint32_t v)
{
    if (!_started || key == nullptr || _readOnly || stub_nvs_refuse_writes || strlen(key) > 15) return 0;
    Value x;
    x.type = 'l';
    x.u = v;
    g_nvs[_ns][key] = x;
    return 4;
}

/* A blob: nvs_get_blob returns the stored length, 0 when missing, the wrong type, or too long
 * for the buffer. */
size_t Preferences::getBytes(const char *key, void *buf, size_t maxLen)
{
    if (!_started || key == nullptr || buf == nullptr) return 0;
    Space &sp = g_nvs[_ns];
    Space::iterator it = sp.find(key);
    if (it == sp.end() || it->second.type != 'b' || it->second.s.size() > maxLen) return 0;
    memcpy(buf, it->second.s.data(), it->second.s.size());
    return it->second.s.size();
}

size_t Preferences::putBytes(const char *key, const void *value, size_t len)
{
    if (!_started || key == nullptr || value == nullptr || _readOnly || stub_nvs_refuse_writes || strlen(key) > 15) return 0;
    Value x;
    x.type = 'b';
    x.u = 0;
    x.s.assign((const char *)value, len);
    g_nvs[_ns][key] = x;
    return len;
}

bool Preferences::getBool(const char *key, bool d) { return getUChar(key, d ? 1 : 0) == 1; }
size_t Preferences::putBool(const char *key, bool v) { return putUChar(key, v ? 1 : 0); }

size_t Preferences::getString(const char *key, char *value, size_t maxLen)
{
    if (!_started || key == nullptr || value == nullptr || maxLen == 0) return 0;
    Space &sp = g_nvs[_ns];
    Space::iterator it = sp.find(key);
    if (it == sp.end() || it->second.type != 's') return 0;
    size_t len = it->second.s.size() + 1;   /* nvs_get_str counts the NUL */
    if (len > maxLen) return 0;             /* "not enough space in value" */
    memcpy(value, it->second.s.c_str(), len);
    return len;
}

size_t Preferences::putString(const char *key, const char *value)
{
    if (!_started || key == nullptr || value == nullptr || _readOnly || stub_nvs_refuse_writes || strlen(key) > 15) return 0;
    if (strlen(value) + 1 > 4000) return 0;   /* ESP_ERR_NVS_VALUE_TOO_LONG */
    Value x;
    x.type = 's';
    x.u = 0;
    x.s = value;
    g_nvs[_ns][key] = x;
    return strlen(value);
}

/* ------------------------------------------------------------------- heap */

#include "esp_heap_caps.h"
#include <vector>

namespace {
struct Block { unsigned char *p; size_t size; };
std::vector<Block> g_blocks;
const size_t GUARD = 16;
const unsigned char GUARD_BYTE = 0xA5;
}

extern "C" {
void *heap_caps_calloc(size_t n, size_t size, unsigned caps)
{
    (void)caps;
    size_t total = n * size;
    unsigned char *p = (unsigned char *)calloc(1, total + GUARD);
    if (p == NULL) return NULL;
    memset(p + total, GUARD_BYTE, GUARD);
    g_blocks.push_back(Block{p, total});
    return p;
}
void *heap_caps_malloc(size_t size, unsigned caps) { return heap_caps_calloc(1, size, caps); }
void heap_caps_free(void *p)
{
    for (size_t i = 0; i < g_blocks.size(); i++)
    {
        if (g_blocks[i].p == p)
        {
            g_blocks.erase(g_blocks.begin() + (long)i);
            break;
        }
    }
    free(p);
}
bool stub_heap_guards_ok(void)
{
    for (size_t i = 0; i < g_blocks.size(); i++)
        for (size_t k = 0; k < GUARD; k++)
            if (g_blocks[i].p[g_blocks[i].size + k] != GUARD_BYTE) return false;
    return true;
}
}

/* ---- ESP object and the task list (TASK command) ---- */
EspClass ESP;

/* Test control: how many tasks the chip says it has. A number no memory can hold makes the
 * list of them impossible to get (TASK: "Out of memory"). */
UBaseType_t stub_task_count = 2;
extern "C" UBaseType_t uxTaskGetNumberOfTasks(void) { return stub_task_count; }
extern "C" UBaseType_t uxTaskGetSystemState(TaskStatus_t *out, UBaseType_t cap,
                                            configRUN_TIME_COUNTER_TYPE *total)
{
    static const TaskStatus_t T[2] = {
        { "Node", 1, 4, 1200, 7, 5000 },
        { "IDLE", 0, 0, 800, 1, 9000 },
    };
    UBaseType_t n = cap < 2 ? cap : 2;
    for (UBaseType_t i = 0; i < n; i++) out[i] = T[i];
    *total = 14000;
    return n;
}

extern "C" int64_t esp_timer_get_time(void) { return (int64_t)millis() * 1000; }
