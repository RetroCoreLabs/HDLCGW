/* PC tests for XMSGGW/settings.cpp - the values kept in NVS: node number, terminal type,
 * parity, the Flags1 counters, the port seed and the alias list.
 * The real settings.cpp runs here; only the chip calls are stand-ins (stubs/). */
#include "settings.h"
#include "Preferences.h"
#include "freertos/semphr.h"
#include "test_util.h"

static void clean_start(void)
{
    stub_nvs_erase_all();
}

/** Every call must give back its lock and close its NVS handle. */
static void no_leaks(void)
{
    CHECK_EQ(stub_sem_held_count(), 0);
    CHECK_EQ(stub_nvs_open_handles(), 0);
}

static void defaults_on_an_empty_nvs(void)
{
    uint16_t v = 99;
    clean_start();
    CHECK_EQ(settings_node(), 0);
    CHECK_EQ(settings_ttyp(), 0);
    CHECK(settings_parity());                       /* parity is ON until set otherwise */
    CHECK_EQ(settings_flags1_load(NULL, 100, &v), -1);
    CHECK_EQ(v, 99);                                /* a failed load leaves the value alone */
    CHECK_EQ(settings_port_seed_load(NULL, &v), -1);
    CHECK_EQ(v, 99);
    CHECK_EQ(settings_alias("X", &v), -1);
    no_leaks();
}

static void values_survive_a_round_trip(void)
{
    uint16_t v = 0;
    clean_start();
    CHECK_EQ(settings_set_node(210), 0);
    CHECK_EQ(settings_node(), 210);
    CHECK_EQ(settings_set_ttyp(93), 0);
    CHECK_EQ(settings_ttyp(), 93);
    CHECK_EQ(settings_set_parity(false), 0);
    CHECK(!settings_parity());
    CHECK_EQ(settings_set_parity(true), 0);
    CHECK(settings_parity());
    CHECK_EQ(settings_flags1_save(NULL, 100, 0xFFFE), 0);
    CHECK_EQ(settings_flags1_save(NULL, 65535, 7), 0);   /* the longest key, "f1_65535" */
    CHECK_EQ(settings_flags1_load(NULL, 100, &v), 0);
    CHECK_EQ(v, 0xFFFE);
    CHECK_EQ(settings_flags1_load(NULL, 65535, &v), 0);
    CHECK_EQ(v, 7);
    CHECK_EQ(settings_flags1_load(NULL, 101, &v), -1);   /* another peer keeps its own counter */
    CHECK_EQ(settings_port_seed_save(NULL, 0x1234), 0);
    CHECK_EQ(settings_port_seed_load(NULL, &v), 0);
    CHECK_EQ(v, 0x1234);
    no_leaks();
}

static void alias_rules(void)
{
    uint16_t v = 0;
    clean_start();
    CHECK_EQ(settings_alias_set("SINTRAN", 100), 0);
    CHECK_EQ(settings_alias("SINTRAN", &v), 0);
    CHECK_EQ(v, 100);
    CHECK_EQ(settings_alias("sintran", &v), 0);          /* case is ignored */
    CHECK_EQ(settings_alias_set("sintran", 102), 0);     /* the same name again: replaced */
    CHECK_EQ(settings_alias("SINTRAN", &v), 0);
    CHECK_EQ(v, 102);
    char list[256];
    CHECK_EQ(settings_alias_list(list, sizeof list), 1); /* still one entry */

    CHECK_EQ(settings_alias_set("", 100), -1);           /* empty name */
    CHECK_EQ(settings_alias_set("A=B", 100), -1);        /* '=' would break the stored line */
    CHECK_EQ(settings_alias_set("A B", 100), -1);        /* a space would split the command */
    CHECK_EQ(settings_alias_set("1234", 100), -1);       /* a number already means that system */
    CHECK_EQ(settings_alias_set("OK", 0), -1);           /* system 0 is no system */
    CHECK_EQ(settings_alias_set("ABCDEFGHIJKLMNO", 5), 0);   /* 15 characters: the longest */
    CHECK_EQ(settings_alias_set("ABCDEFGHIJKLMNOP", 5), -1); /* 16: too long */
    CHECK_EQ(settings_alias_set("TOP", 65535), 0);
    CHECK_EQ(settings_alias("TOP", &v), 0);
    CHECK_EQ(v, 65535);
    no_leaks();
}

static void alias_list_fills_to_the_limit_and_deletes(void)
{
    char name[16];
    uint16_t v = 0;
    char list[SETTINGS_ALIAS_MAX * 32];
    clean_start();
    for (int i = 0; i < SETTINGS_ALIAS_MAX; i++)
    {
        snprintf(name, sizeof name, "SYS%02d", i);
        CHECK_EQ(settings_alias_set(name, (uint16_t)(100 + i)), 0);
    }
    CHECK_EQ(settings_alias_set("ONEMORE", 5), -1);      /* the 33rd is refused */
    CHECK_EQ(settings_alias_set("SYS05", 555), 0);       /* but an existing one can change */
    CHECK_EQ(settings_alias_list(list, sizeof list), SETTINGS_ALIAS_MAX);
    CHECK_EQ(settings_alias_delete("SYS00"), 0);
    CHECK_EQ(settings_alias_delete("SYS00"), -1);        /* already gone */
    CHECK_EQ(settings_alias("SYS00", &v), -1);
    CHECK_EQ(settings_alias("SYS05", &v), 0);
    CHECK_EQ(v, 555);
    CHECK_EQ(settings_alias_list(list, sizeof list), SETTINGS_ALIAS_MAX - 1);
    /* every other one is still there with its own value */
    for (int i = 1; i < SETTINGS_ALIAS_MAX; i++)
    {
        snprintf(name, sizeof name, "SYS%02d", i);
        CHECK_EQ(settings_alias(name, &v), 0);
        CHECK_EQ(v, (i == 5) ? 555 : 100 + i);
    }
    /* delete them all: the stored list goes away and a new one can start */
    for (int i = 1; i < SETTINGS_ALIAS_MAX; i++)
    {
        snprintf(name, sizeof name, "SYS%02d", i);
        CHECK_EQ(settings_alias_delete(name), 0);
    }
    CHECK_EQ(settings_alias_list(list, sizeof list), 0);
    CHECK_EQ(settings_alias_set("NEW", 9), 0);
    CHECK_EQ(settings_alias("NEW", &v), 0);
    no_leaks();
}

static void alias_list_into_a_small_buffer(void)
{
    char list[8];
    clean_start();
    CHECK_EQ(settings_alias_set("ALPHA", 100), 0);
    CHECK_EQ(settings_alias_set("BETA", 101), 0);
    /* The count is of stored entries; the text must stay inside the buffer and end in NUL. */
    memset(list, 'X', sizeof list);
    (void)settings_alias_list(list, sizeof list);
    CHECK(memchr(list, '\0', sizeof list) != NULL);
    no_leaks();
}

static void a_namespace_that_does_not_exist_reads_as_defaults(void)
{
    clean_start();
    CHECK_EQ(settings_node(), 0);
    CHECK_EQ(stub_nvs_open_handles(), 0);
    /* reading did not create the namespace, so a read-only open still fails */
    Preferences p;
    CHECK(!p.begin("xmsggw", true));
}

int main(void)
{
    defaults_on_an_empty_nvs();
    values_survive_a_round_trip();
    alias_rules();
    alias_list_fills_to_the_limit_and_deletes();
    alias_list_into_a_small_buffer();
    a_namespace_that_does_not_exist_reads_as_defaults();
    TEST_DONE();
}
