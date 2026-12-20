/* PC tests for XMSGGW/users.cpp - the login list kept in NVS: the default admin, add and
 * replace, the 16-user limit, lookup, and the lock, handle and buffer discipline.
 * The real users.cpp and the real libxmsg password code run here. */
#include "users.h"
#include "esp_heap_caps.h"
#include "Preferences.h"
#include "freertos/semphr.h"
#include <string>
#include "test_util.h"

static void clean_start(void)
{
    stub_nvs_erase_all();
}

static void no_leaks(void)
{
    CHECK_EQ(stub_sem_held_count(), 0);
    CHECK_EQ(stub_nvs_open_handles(), 0);
    CHECK(stub_heap_guards_ok());
}

static AuthUser make(const char *name, const char *pw)
{
    AuthUser u;
    memset(&u, 0, sizeof u);
    CHECK_EQ(auth_user_make(&u, name, pw, 10, users_random()), 0);
    return u;
}

/* B5: the fake check for an unknown name must cost what a stored user costs. */
static void the_store_says_how_many_rounds_its_users_have(void)
{
    CHECK_EQ(users_store()->dummy_iterations, USERS_ITERATIONS);
    CHECK_EQ(auth_user_dummy_iterations(users_store()), USERS_ITERATIONS);
    clean_start();
    CHECK_EQ(users_init(), 0);
    AuthUser u;
    CHECK_EQ(users_lookup("admin", &u), 0);
    CHECK_EQ(u.iterations, USERS_ITERATIONS);        /* what a real record has ... */
    CHECK_EQ(auth_user_dummy_iterations(users_store()), u.iterations);   /* ... the fake one matches */
}

static void first_start_writes_the_default_admin(void)
{
    AuthUser u;
    clean_start();
    CHECK_EQ(users_init(), 0);
    CHECK_EQ(users_lookup("admin", &u), 0);
    CHECK(u.level == AUTH_LEVEL_ADMIN);
    CHECK(u.must_change);                       /* it must be changed at the first login */
    CHECK(auth_user_check(&u, "admin"));
    CHECK(!auth_user_check(&u, "Admin"));
    CHECK(!auth_user_check(&u, ""));
    CHECK_EQ(users_lookup("nobody", &u), -1);
    no_leaks();
}

static void a_second_start_keeps_what_is_stored(void)
{
    AuthUser a = make("ronny", "secret");
    AuthUser u;
    clean_start();
    CHECK_EQ(users_init(), 0);
    CHECK_EQ(users_put(&a), 0);
    CHECK_EQ(users_init(), 0);                  /* a restart */
    CHECK_EQ(users_lookup("ronny", &u), 0);
    CHECK(auth_user_check(&u, "secret"));
    CHECK_EQ(users_lookup("admin", &u), 0);     /* the admin is still there too */
    no_leaks();
}

static void put_replaces_one_with_the_same_name(void)
{
    AuthUser a = make("ronny", "one");
    AuthUser b = make("ronny", "two");
    AuthUser list[USERS_MAX];
    AuthUser u;
    clean_start();
    CHECK_EQ(users_init(), 0);
    CHECK_EQ(users_put(&a), 0);
    CHECK_EQ(users_put(&b), 0);
    CHECK_EQ(users_read(list, USERS_MAX), 2);   /* admin and ronny, not two ronny */
    CHECK_EQ(users_lookup("ronny", &u), 0);
    CHECK(auth_user_check(&u, "two"));
    CHECK(!auth_user_check(&u, "one"));
    no_leaks();
}

static void the_list_is_full_at_sixteen_and_every_user_still_logs_in(void)
{
    char name[AUTH_NAME_MAX + 1];
    char pw[24];
    AuthUser u;
    clean_start();
    CHECK_EQ(users_init(), 0);                  /* admin is user 1 */
    for (int i = 1; i < USERS_MAX; i++)
    {
        /* the longest name the library allows, so every line is as long as it gets */
        memset(name, 'a' + (i % 26), AUTH_NAME_MAX);
        name[AUTH_NAME_MAX] = '\0';
        name[0] = (char)('A' + i);
        snprintf(pw, sizeof pw, "pw%d", i);
        AuthUser a = make(name, pw);
        a.must_change = true;                   /* longest flags too */
        a.level = AUTH_LEVEL_ADMIN;
        CHECK_EQ(users_put(&a), 0);
    }
    AuthUser extra = make("one-too-many", "x");
    CHECK_EQ(users_put(&extra), -1);            /* the 17th is refused */
    CHECK(stub_heap_guards_ok());               /* the stored text stayed inside its buffer */
    for (int i = 1; i < USERS_MAX; i++)
    {
        memset(name, 'a' + (i % 26), AUTH_NAME_MAX);
        name[AUTH_NAME_MAX] = '\0';
        name[0] = (char)('A' + i);
        snprintf(pw, sizeof pw, "pw%d", i);
        CHECK_EQ(users_lookup(name, &u), 0);
        CHECK(auth_user_check(&u, pw));
    }
    CHECK_EQ(users_lookup("admin", &u), 0);
    no_leaks();
}

static void a_damaged_stored_list(void)
{
    AuthUser u;
    clean_start();
    CHECK_EQ(users_init(), 0);
    AuthUser a = make("ronny", "secret");
    CHECK_EQ(users_put(&a), 0);
    /* One line of the stored text is damaged by hand; the rest must still be usable. */
    {
        Preferences p;
        char text[2048];
        CHECK(p.begin("xmsgusr", false));
        size_t len = p.getString("users", text, sizeof text);
        CHECK(len > 0);
        std::string damaged = std::string("garbage line without colons\n") + text;
        CHECK(p.putString("users", damaged.c_str()) > 0);
        p.end();
    }
    CHECK_EQ(users_lookup("ronny", &u), 0);
    CHECK_EQ(users_lookup("admin", &u), 0);
    no_leaks();
}

int main(void)
{
    CHECK_EQ(users_init(), 0);   /* starts the lock and the buffers */
    first_start_writes_the_default_admin();
    the_store_says_how_many_rounds_its_users_have();
    a_second_start_keeps_what_is_stored();
    put_replaces_one_with_the_same_name();
    the_list_is_full_at_sixteen_and_every_user_still_logs_in();
    a_damaged_stored_list();
    TEST_DONE();
}
