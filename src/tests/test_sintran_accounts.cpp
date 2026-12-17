/* PC tests for XMSGGW/sintran_accounts.cpp - the SINTRAN user and password kept for each
 * gateway user (used by the FTP side). The real file runs here; only the chip calls are
 * stand-ins. */
#include "sintran_accounts.h"
#include "esp_heap_caps.h"
#include "Preferences.h"
#include "freertos/semphr.h"
#include "test_util.h"

static void no_leaks(void)
{
    CHECK_EQ(stub_sem_held_count(), 0);
    CHECK_EQ(stub_nvs_open_handles(), 0);
    CHECK(stub_heap_guards_ok());
}

static void before_init_everything_refuses(void)
{
    char u[40], p[40], list[128];
    CHECK_EQ(sintran_account_get("ronny", u, p), -1);
    CHECK_EQ(sintran_account_set("ronny", "SYSTEM", "x"), -1);
    CHECK_EQ(sintran_account_remove("ronny"), -1);
    CHECK_EQ(sintran_accounts_list(list, sizeof list), 0);
}

static void field_rules(void)
{
    CHECK(sintran_account_field_ok("SYSTEM"));
    CHECK(sintran_account_field_ok("a"));
    CHECK(!sintran_account_field_ok(""));
    CHECK(!sintran_account_field_ok(NULL));
    CHECK(!sintran_account_field_ok("two words"));   /* a space ends a SINTRAN word */
    CHECK(!sintran_account_field_ok("tab\there"));
    CHECK(!sintran_account_field_ok("line\nbreak"));
    CHECK(!sintran_account_field_ok("a(b"));         /* these four mean something to SINTRAN */
    CHECK(!sintran_account_field_ok("a)b"));
    CHECK(!sintran_account_field_ok("a.b"));
    CHECK(!sintran_account_field_ok("a:b"));
    CHECK(!sintran_account_field_ok("caf\xc3\xa9"));  /* above '~' */
    CHECK(sintran_account_field_ok("12345678901234567890123456789012"));    /* 32 */
    CHECK(!sintran_account_field_ok("123456789012345678901234567890123"));  /* 33 */
}

static void set_get_replace_remove(void)
{
    char u[40], p[40];
    stub_nvs_erase_all();
    CHECK_EQ(sintran_accounts_init(), 0);
    CHECK_EQ(sintran_account_get("ronny", u, p), -1);
    CHECK_EQ(sintran_account_set("ronny", "SYSTEM", "secret"), 0);
    CHECK_EQ(sintran_account_get("ronny", u, p), 0);
    CHECK(strcmp(u, "SYSTEM") == 0);
    CHECK(strcmp(p, "secret") == 0);
    CHECK_EQ(sintran_account_set("ronny", "OTHER", ""), 0);       /* an empty password is allowed */
    CHECK_EQ(sintran_account_get("ronny", u, p), 0);
    CHECK(strcmp(u, "OTHER") == 0);
    CHECK(strcmp(p, "") == 0);
    CHECK_EQ(sintran_account_get("ronny", NULL, NULL), 0);        /* both outputs are optional */
    CHECK_EQ(sintran_account_get("Ronny", u, p), -1);             /* gateway names are case sensitive */
    CHECK_EQ(sintran_account_remove("ronny"), 0);
    CHECK_EQ(sintran_account_remove("ronny"), -1);
    CHECK_EQ(sintran_account_get("ronny", u, p), -1);
    no_leaks();
}

static void bad_input_is_refused_and_stores_nothing(void)
{
    char list[256];
    stub_nvs_erase_all();
    CHECK_EQ(sintran_accounts_init(), 0);
    CHECK_EQ(sintran_account_set("ronny", "", "x"), -1);          /* empty SINTRAN user */
    CHECK_EQ(sintran_account_set("ronny", "A B", "x"), -1);
    CHECK_EQ(sintran_account_set("ronny", "SYSTEM", "a b"), -1);
    CHECK_EQ(sintran_account_set("ronny", "SYSTEM", NULL), -1);
    CHECK_EQ(sintran_account_set(NULL, "SYSTEM", "x"), -1);
    CHECK_EQ(sintran_account_set("", "SYSTEM", "x"), -1);
    /* A gateway name with a tab or a newline would break the stored line into pieces. */
    CHECK_EQ(sintran_account_set("ro\tnny", "SYSTEM", "x"), -1);
    CHECK_EQ(sintran_account_set("ro\nnny", "SYSTEM", "x"), -1);
    CHECK_EQ(sintran_accounts_list(list, sizeof list), 0);
    no_leaks();
}

static void sixteen_accounts_fit_in_full_length(void)
{
    char gw[40], u[40], p[40], f[40];
    stub_nvs_erase_all();
    CHECK_EQ(sintran_accounts_init(), 0);
    memset(f, 'x', 32);
    f[32] = '\0';
    for (int i = 0; i < SINTRAN_ACCOUNTS_MAX; i++)
    {
        memset(gw, 'g', 32);
        gw[32] = '\0';
        gw[0] = (char)('a' + i);
        CHECK_EQ(sintran_account_set(gw, f, f), 0);
    }
    CHECK_EQ(sintran_account_set("one-too-many", "A", "b"), -1);   /* the 17th */
    CHECK(stub_heap_guards_ok());
    for (int i = 0; i < SINTRAN_ACCOUNTS_MAX; i++)
    {
        memset(gw, 'g', 32);
        gw[32] = '\0';
        gw[0] = (char)('a' + i);
        CHECK_EQ(sintran_account_get(gw, u, p), 0);
        CHECK(strcmp(u, f) == 0);
        CHECK(strcmp(p, f) == 0);
    }
    /* an existing one can still change when the list is full */
    memset(gw, 'g', 32);
    gw[32] = '\0';
    gw[0] = 'a';
    CHECK_EQ(sintran_account_set(gw, "NEW", "pw"), 0);
    CHECK_EQ(sintran_account_get(gw, u, p), 0);
    CHECK(strcmp(u, "NEW") == 0);
    /* removing the first keeps all the others in their place */
    CHECK_EQ(sintran_account_remove(gw), 0);
    for (int i = 1; i < SINTRAN_ACCOUNTS_MAX; i++)
    {
        memset(gw, 'g', 32);
        gw[32] = '\0';
        gw[0] = (char)('a' + i);
        CHECK_EQ(sintran_account_get(gw, u, p), 0);
    }
    no_leaks();
}

static void list_text_and_small_buffers(void)
{
    char list[256];
    char tiny[4];
    stub_nvs_erase_all();
    CHECK_EQ(sintran_accounts_init(), 0);
    CHECK_EQ(sintran_account_set("ronny", "SYSTEM", "secret"), 0);
    CHECK_EQ(sintran_account_set("guest", "GUEST", ""), 0);
    CHECK_EQ(sintran_accounts_list(list, sizeof list), 2);
    CHECK(strstr(list, "password set") != NULL);
    CHECK(strstr(list, "no password") != NULL);
    CHECK(strstr(list, "secret") == NULL);                        /* the password is never listed */
    memset(tiny, 'X', sizeof tiny);
    (void)sintran_accounts_list(tiny, sizeof tiny);
    CHECK(memchr(tiny, '\0', sizeof tiny) != NULL);
    no_leaks();
}


int main(void)
{
    before_init_everything_refuses();
    field_rules();
    set_get_replace_remove();
    bad_input_is_refused_and_stores_nothing();
    sixteen_accounts_fit_in_full_length();
    list_text_and_small_buffers();
    TEST_DONE();
}
