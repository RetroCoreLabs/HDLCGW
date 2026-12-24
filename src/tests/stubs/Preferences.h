/* Stand-in for the ESP32 Preferences class (NVS), for the PC tests only.
 * It keeps the values in memory and follows the rules of the real class, read from the Arduino
 * core 3.3.12 Preferences.cpp and the ESP-IDF nvs.h:
 *   - begin() fails when the object is already started;
 *   - a read-only begin() of a namespace nothing was ever written to fails
 *     (ESP_ERR_NVS_NOT_FOUND);
 *   - keys and namespace names are at most 15 characters;
 *   - a string is at most 4000 bytes;
 *   - put* on a read-only object returns 0, put* returns the size stored (putString: strlen);
 *   - getString(key, buf, max) returns 0 when the stored string with its NUL is longer than
 *     max, else its length with the NUL;
 *   - get* returns the default when the key is missing or the type differs. */
#ifndef STUB_PREFERENCES_H
#define STUB_PREFERENCES_H
#include <stddef.h>
#include <stdint.h>

class Preferences
{
public:
    Preferences();
    ~Preferences();
    bool begin(const char *name, bool readOnly = false, const char *partition_label = nullptr);
    void end();
    bool isKey(const char *key);
    bool remove(const char *key);
    uint16_t getUShort(const char *key, uint16_t defaultValue = 0);
    size_t putUShort(const char *key, uint16_t value);
    uint8_t getUChar(const char *key, uint8_t defaultValue = 0);
    size_t putUChar(const char *key, uint8_t value);
    bool getBool(const char *key, bool defaultValue = false);
    size_t putBool(const char *key, bool value);
    uint32_t getULong(const char *key, uint32_t defaultValue = 0);
    size_t putULong(const char *key, uint32_t value);
    size_t getBytes(const char *key, void *buf, size_t maxLen);
    size_t putBytes(const char *key, const void *value, size_t len);
    size_t getString(const char *key, char *value, size_t maxLen);
    size_t putString(const char *key, const char *value);

private:
    bool _started;
    bool _readOnly;
    char _ns[16];
};

/** Test control: true makes every write fail (answer 0 bytes), as a full or broken store does.
 *  Reading still works. A test that sets it puts it back to false. */
extern bool stub_nvs_refuse_writes;
/** Test control: forget everything stored. */
void stub_nvs_erase_all(void);
/** Test control: how many handles are open right now (a leak shows as more than 0). */
int stub_nvs_open_handles(void);
#endif
