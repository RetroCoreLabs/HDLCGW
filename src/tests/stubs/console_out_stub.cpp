/* console_out_* for the PC tests: the firmware's own console_out.cpp drives the USB port; here
 * the text is kept in a buffer so a test can read what the firmware would have printed. */
#include "console_out.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static char g_out[8192];
static size_t g_len = 0;

static void put(const char *s, size_t n)
{
    if (g_len + n >= sizeof g_out) n = sizeof g_out - 1 - g_len;
    memcpy(&g_out[g_len], s, n);
    g_len += n;
    g_out[g_len] = '\0';
}

void console_out_print(const char *s) { put(s, strlen(s)); }
void console_out_text(const char *s, int n) { put(s, (size_t)n); }
void console_out_println(const char *s) { put(s, strlen(s)); put("\r\n", 2); }
void console_out_printf(const char *fmt, ...)
{
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n > 0) put(tmp, (size_t)(n < (int)sizeof tmp ? n : (int)sizeof tmp - 1));
}
void console_out_log(uint8_t level, const char *fmt, ...)
{
    (void)level;
    (void)fmt;   /* log lines are not part of what the tests check */
}

/** Test control: true plays a program that sent the line in a COMMAND control frame. */
bool stub_console_in_reply = false;
bool console_out_in_reply(void) { return stub_console_in_reply; }

/** console_out_reply_push(): how often it was called, and how much text had been printed
 *  when it last was (what the asker has in hand before the command goes quiet). */
int stub_console_pushes = 0;
size_t stub_console_pushed_len = 0;
void console_out_reply_push(void)
{
    stub_console_pushes++;
    stub_console_pushed_len = g_len;
}

/** Test control: what was printed since the last clear. */
const char *stub_console_text(void) { return g_out; }
void stub_console_clear(void) { g_len = 0; g_out[0] = '\0'; }
