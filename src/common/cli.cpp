/**************************************************************************
** CLI - the command engine of the text console, shared by both firmwares **
**                                                                       **
** See cli.h for what it does and why. How it is built:                  **
**                                                                       **
**   find_in()       one lookup rule for commands and sub-commands       **
**   run_row()       help request, sub-command or handler, for one row;  **
**                   calls itself for a sub-command, so a table may nest **
**   help_list()     the short list or every command by group            **
**   help_command()  one command: usage, summary, sub-commands, detail   **
**                                                                       **
** Nothing here knows a command by name. The words HELP and ALL and the  **
** key ? are the only ones the engine itself gives a meaning.            **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#include "cli.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "cli_view.h"

/** Longest "WIFI JOIN" style path of a command and its sub-commands, with the NUL. */
#define PATH_MAX_CHARS 48

/** Widest name column of a list; a longer name pushes its own line out, nothing is cut. */
#define NAME_COLUMN_MAX 12

/** Widest "WIFI JOIN <name> <password>" column in the help of one command. */
#define USAGE_COLUMN_MAX 30

/** Column of the value in a cli_field line. */
#define FIELD_LABEL_WIDTH 28

/** A typo is suggested when it is at most this many edits from a command name. */
#define SUGGEST_MAX_EDITS 2

/**
 * @brief printf to a cli_print. One line at a time: the text is cut at 199 characters.
 * @param[in] print  Where it goes; NULL prints nothing.
 * @param[in] fmt    printf format, then its arguments.
 */
static void say(cli_print print, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(cli_print print, const char *fmt, ...)
{
    char line[200];
    va_list ap;

    if (print == NULL)
    {
        return;
    }
    va_start(ap, fmt);
    (void)vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    print(line);
}

/**
 * @brief Step over spaces.
 * @param[in] p  Text.
 * @return The first character that is not a space (may be the NUL).
 */
static const char *skip_spaces(const char *p)
{
    while (*p == ' ')
    {
        p++;
    }
    return p;
}

/**
 * @brief Length of the word at p: up to a space or the NUL.
 * @param[in] p  Text, at the start of a word.
 * @return Number of characters, 0 at the end of the text.
 */
static int word_length(const char *p)
{
    int n = 0;

    while (p[n] != '\0' && p[n] != ' ')
    {
        n++;
    }
    return n;
}

/**
 * @brief Is the text exactly one given word (any case), with nothing but spaces after it?
 * @param[in] text  Text, leading spaces already removed; may be NULL.
 * @param[in] word  The word, upper case.
 * @return true when it is.
 */
static bool is_only_word(const char *text, const char *word)
{
    int len;

    if (text == NULL)
    {
        return false;
    }
    len = word_length(text);
    return len == (int)strlen(word) && strncasecmp(text, word, (size_t)len) == 0
           && *skip_spaces(text + len) == '\0';
}

/**
 * @brief The lookup rule, the same for commands and sub-commands.
 *
 * The full name in any case always wins (so STAT is STAT although STATUS starts the same).
 * Otherwise, when shortening is allowed, a word of two or more characters that starts
 * exactly one listed name is that command. Hidden rows are found by their full name only.
 *
 * @param[in]  list     Rows, ended by a row with name NULL.
 * @param[in]  word     The word (not NUL terminated: len says where it ends).
 * @param[in]  len      Its length.
 * @param[in]  shorten  Whether a start of a name counts.
 * @param[out] matches  How many rows the word fits; 0 none, 2 or more unclear.
 * @return The row when exactly one fits, else NULL.
 */
static const cli_command *find_in(const cli_command *list, const char *word, int len, bool shorten,
                                  int *matches)
{
    const cli_command *only = NULL;
    int count = 0;

    for (const cli_command *c = list; c->name != NULL; c++)
    {
        if ((int)strlen(c->name) == len && strncasecmp(c->name, word, (size_t)len) == 0)
        {
            *matches = 1;
            return c;
        }
    }
    if (shorten && len >= 2)
    {
        for (const cli_command *c = list; c->name != NULL; c++)
        {
            if ((c->flags & CLI_HIDDEN) == 0u && (int)strlen(c->name) > len
                && strncasecmp(c->name, word, (size_t)len) == 0)
            {
                count++;
                only = c;
            }
        }
    }
    *matches = count;
    return (count == 1) ? only : NULL;
}

/**
 * @brief How many single-character edits (insert, delete, replace) turn a into b, any case.
 * @param[in] a     First word.
 * @param[in] alen  Its length, at most 15.
 * @param[in] b     Second word, NUL terminated, at most 15 long.
 * @return The edit count; 99 when either word is too long to compare.
 */
static int edit_distance(const char *a, int alen, const char *b)
{
    int row[16];
    int blen = (int)strlen(b);

    if (alen > 15 || blen > 15)
    {
        return 99;
    }
    for (int j = 0; j <= blen; j++)
    {
        row[j] = j;
    }
    for (int i = 1; i <= alen; i++)
    {
        int diagonal = row[0];
        char ca = a[i - 1];

        if (ca >= 'a' && ca <= 'z')
        {
            ca = (char)(ca - 'a' + 'A');
        }
        row[0] = i;
        for (int j = 1; j <= blen; j++)
        {
            int best = diagonal + ((ca == b[j - 1]) ? 0 : 1);

            if (row[j] + 1 < best)
            {
                best = row[j] + 1;
            }
            if (row[j - 1] + 1 < best)
            {
                best = row[j - 1] + 1;
            }
            diagonal = row[j];
            row[j] = best;
        }
    }
    return row[blen];
}

/**
 * @brief The listed name closest to a mistyped word, for "Did you mean".
 * @param[in] list  Rows, ended by a row with name NULL.
 * @param[in] word  The word as typed.
 * @param[in] len   Its length.
 * @return The name, or NULL when none is close (more than SUGGEST_MAX_EDITS edits, or
 *         the word is so short that anything would be close).
 */
static const char *closest_name(const cli_command *list, const char *word, int len)
{
    const char *best = NULL;
    int best_edits = SUGGEST_MAX_EDITS + 1;

    if (len < 3)
    {
        return NULL;
    }
    for (const cli_command *c = list; c->name != NULL; c++)
    {
        int edits;

        if ((c->flags & CLI_HIDDEN) != 0u)
        {
            continue;
        }
        edits = edit_distance(word, len, c->name);
        if (edits < best_edits)
        {
            best_edits = edits;
            best = c->name;
        }
    }
    return best;
}

/**
 * @brief Say that a shortened word fits several rows, and list them.
 * @param[in] table  The command set (for print).
 * @param[in] list   The rows searched.
 * @param[in] word   The word as typed.
 * @param[in] len    Its length.
 */
static void say_unclear(const cli_table *table, const cli_command *list, const char *word, int len)
{
    bool first = true;

    say(table->print, "'%.*s' fits more than one:", len, word);
    for (const cli_command *c = list; c->name != NULL; c++)
    {
        if ((c->flags & CLI_HIDDEN) == 0u && strncasecmp(c->name, word, (size_t)len) == 0)
        {
            say(table->print, "%s %s", first ? "" : ",", c->name);
            first = false;
        }
    }
    say(table->print, ". Type more of the word.\r\n");
}

/**
 * @brief The names of a table's rows on one line: "JOIN, SCAN, ON, OFF".
 * @param[in] table  The command set (for print).
 * @param[in] list   Rows, ended by a row with name NULL.
 */
static void say_names(const cli_table *table, const cli_command *list)
{
    bool first = true;

    for (const cli_command *c = list; c->name != NULL; c++)
    {
        if ((c->flags & CLI_HIDDEN) == 0u)
        {
            say(table->print, "%s%s", first ? "" : ", ", c->name);
            first = false;
        }
    }
}

/**
 * @brief Print text that holds several lines ('\n' between), each indented and ended with
 *        CR LF. A line of any length is printed whole, in pieces.
 * @param[in] print   Where it goes.
 * @param[in] text    The lines; NULL prints nothing.
 * @param[in] indent  Spaces before each line.
 */
static void say_lines(cli_print print, const char *text, int indent)
{
    char piece[96];

    if (text == NULL || print == NULL)
    {
        return;
    }
    while (*text != '\0')
    {
        const char *end = strchr(text, '\n');
        size_t len = (end != NULL) ? (size_t)(end - text) : strlen(text);

        if (len > 0)
        {
            say(print, "%*s", indent, "");
        }
        while (len > 0)
        {
            size_t n = (len < sizeof piece - 1u) ? len : sizeof piece - 1u;

            memcpy(piece, text, n);
            piece[n] = '\0';
            print(piece);
            text += n;
            len -= n;
        }
        print("\r\n");
        if (*text == '\n')
        {
            text++;
        }
    }
}

/**
 * @brief Width of the name column for the rows of a list that pass a filter.
 * @param[in] list   Rows, ended by a row with name NULL.
 * @param[in] group  Only rows of this group; -1 for every group.
 * @param[in] flag   Only rows with this flag set; 0 for every row.
 * @return The longest name's length, at most NAME_COLUMN_MAX.
 */
static int name_column(const cli_command *list, int group, uint8_t flag)
{
    int width = 0;

    for (const cli_command *c = list; c->name != NULL; c++)
    {
        int len = (int)strlen(c->name);

        if ((c->flags & CLI_HIDDEN) != 0u || (group >= 0 && c->group != group)
            || (flag != 0u && (c->flags & flag) == 0u))
        {
            continue;
        }
        if (len > width)
        {
            width = len;
        }
    }
    return (width > NAME_COLUMN_MAX) ? NAME_COLUMN_MAX : width;
}

/**
 * @brief Print "  NAME    summary" for the rows of a list that pass a filter.
 * @param[in] table  The command set.
 * @param[in] group  Only rows of this group; -1 for every group.
 * @param[in] flag   Only rows with this flag set; 0 for every row.
 * @param[in] width  Width of the name column.
 * @return Number of rows printed.
 */
static int say_rows(const cli_table *table, int group, uint8_t flag, int width)
{
    int printed = 0;

    for (const cli_command *c = table->commands; c->name != NULL; c++)
    {
        if ((c->flags & CLI_HIDDEN) != 0u || (group >= 0 && c->group != group)
            || (flag != 0u && (c->flags & flag) == 0u))
        {
            continue;
        }
        say(table->print, "  %-*s  %s\r\n", width, c->name, c->summary);
        printed++;
    }
    return printed;
}

/**
 * @brief HELP with no command: the short list, or every command under its group heading.
 * @param[in] table  The command set.
 * @param[in] all    true for every command.
 */
static void help_list(const cli_table *table, bool all)
{
    if (!all)
    {
        say(table->print, "%s - the commands you need (HELP ALL lists every one)\r\n\r\n", table->title);
        (void)say_rows(table, -1, CLI_SHORT, name_column(table->commands, -1, CLI_SHORT));
        say(table->print, "\r\n");
        say_lines(table->print, table->short_footer, 0);
        return;
    }
    say(table->print, "%s - every command\r\n", table->title);
    /* One name column for the whole list, so the groups line up under each other. */
    int width = name_column(table->commands, -1, 0u);
    for (int g = 0; table->groups != NULL && table->groups[g] != NULL; g++)
    {
        if (name_column(table->commands, g, 0u) == 0)
        {
            continue;   /* a group with no listed row gets no heading */
        }
        say(table->print, "\r\n%s\r\n", table->groups[g]);
        (void)say_rows(table, g, 0u, width);
    }
    say(table->print, "\r\nHELP <command> or <command> ? explains one command. "
                      "A command can be shortened: STATU, ADV.\r\n");
}

/**
 * @brief Help for one command or sub-command: the usage line, the summary, its
 *        sub-commands in columns, then the long text and the run-time part.
 * @param[in] table  The command set.
 * @param[in] c      The row.
 * @param[in] path   "WIFI" or "WIFI JOIN": the words that lead to the row.
 */
static void help_command(const cli_table *table, const cli_command *c, const char *path)
{
    char usage[96];

    say(table->print, "%s%s%s\r\n", path, (c->args != NULL && c->args[0] != '\0') ? " " : "",
        (c->args != NULL) ? c->args : "");
    say(table->print, "  %s\r\n", c->summary);

    if (c->subs != NULL)
    {
        int width = 0;

        for (const cli_command *s = c->subs; s->name != NULL; s++)
        {
            int len = (int)strlen(path) + 1 + (int)strlen(s->name)
                      + ((s->args != NULL && s->args[0] != '\0') ? 1 + (int)strlen(s->args) : 0);

            if ((s->flags & CLI_HIDDEN) == 0u && len > width)
            {
                width = len;
            }
        }
        if (width > USAGE_COLUMN_MAX)
        {
            width = USAGE_COLUMN_MAX;
        }
        say(table->print, "\r\n");
        for (const cli_command *s = c->subs; s->name != NULL; s++)
        {
            if ((s->flags & CLI_HIDDEN) != 0u)
            {
                continue;
            }
            (void)snprintf(usage, sizeof usage, "%s %s%s%s", path, s->name,
                           (s->args != NULL && s->args[0] != '\0') ? " " : "",
                           (s->args != NULL) ? s->args : "");
            say(table->print, "  %-*s  %s\r\n", width, usage, s->summary);
        }
    }
    if (c->detail != NULL)
    {
        say(table->print, "\r\n");
        say_lines(table->print, c->detail, 2);
    }
    if (c->explain != NULL)
    {
        say(table->print, "\r\n");
        c->explain();
    }
}

/**
 * @brief Say that a one-way command was shortened and must be typed in full.
 * @param[in] table  The command set.
 * @param[in] c      The row the word fits.
 * @param[in] len    Length of the word as typed.
 * @return true when the word was a shortened CLI_EXACT row (and the text was printed).
 */
static bool refuse_shortened(const cli_table *table, const cli_command *c, int len)
{
    if ((c->flags & CLI_EXACT) == 0u || (int)strlen(c->name) == len)
    {
        return false;
    }
    say(table->print, "Type %s in full: it cannot be undone, so it is not run from a short form.\r\n", c->name);
    return true;
}

/**
 * @brief One row with its arguments: answer a help request, hand on to a sub-command, or
 *        run the handler.
 * @param[in]     table  The command set.
 * @param[in]     c      The row.
 * @param[in]     args   Words after the row's name, leading spaces removed, or NULL.
 * @param[in,out] path   The words that led here ("WIFI"); a sub-command's name is added.
 */
static void run_row(const cli_table *table, const cli_command *c, const char *args, char *path)
{
    if ((c->flags & CLI_LITERAL) == 0u && (is_only_word(args, "?") || is_only_word(args, "HELP")))
    {
        help_command(table, c, path);
        return;
    }
    if (c->subs != NULL && args != NULL)
    {
        int len = word_length(args);
        int matches = 0;
        /* A command that also takes free words (REMOTE <host> <port>) gets its sub-commands
         * by full name only: a host called "of" must not be read as OFF. */
        const cli_command *sub = find_in(c->subs, args, len, (c->flags & CLI_FREE) == 0u, &matches);

        if (sub != NULL)
        {
            const char *rest = skip_spaces(args + len);
            size_t used = strlen(path);

            if (refuse_shortened(table, sub, len))
            {
                return;
            }
            (void)snprintf(path + used, PATH_MAX_CHARS - used, " %s", sub->name);
            run_row(table, sub, (*rest != '\0') ? rest : NULL, path);
            return;
        }
        if (matches > 1)
        {
            say_unclear(table, c->subs, args, len);
            return;
        }
        if ((c->flags & CLI_FREE) == 0u)
        {
            const char *close_name = closest_name(c->subs, args, len);

            say(table->print, "%s has no '%.*s'.", path, len, args);
            if (close_name != NULL)
            {
                say(table->print, " Did you mean %s %s?", path, close_name);
            }
            say(table->print, " It takes: ");
            say_names(table, c->subs);
            say(table->print, ". %s ? explains them.\r\n", path);
            return;
        }
    }
    if (c->handler != NULL)
    {
        c->handler(args);
    }
}

const cli_command *cli_find(const cli_table *table, const char *word, int *matches)
{
    int count = 0;
    const cli_command *c = NULL;

    if (table != NULL && word != NULL)
    {
        word = skip_spaces(word);
        c = find_in(table->commands, word, word_length(word), true, &count);
    }
    if (matches != NULL)
    {
        *matches = count;
    }
    return c;
}

/**
 * @brief Say that no command has this name, with the closest one when there is one.
 * @param[in] table  The command set.
 * @param[in] word   The word as typed.
 * @param[in] len    Its length.
 */
static void say_unknown(const cli_table *table, const char *word, int len)
{
    const char *close_name = closest_name(table->commands, word, len);

    say(table->print, "Unknown command '%.*s'.", len, word);
    if (close_name != NULL)
    {
        say(table->print, " Did you mean %s?", close_name);
    }
    say(table->print, " HELP lists the commands.\r\n");
}

void cli_run(const cli_table *table, const char *line)
{
    char path[PATH_MAX_CHARS];
    const cli_command *c;
    const char *rest;
    int matches = 0;
    int len;

    if (table == NULL || line == NULL)
    {
        return;
    }
    line = skip_spaces(line);
    len = word_length(line);
    if (len == 0)
    {
        return;
    }
    rest = skip_spaces(line + len);
    if (len == 1 && line[0] == '?')
    {
        cli_help(table, (*rest != '\0') ? rest : NULL);   /* "?" and "? WIFI" */
        return;
    }
    c = find_in(table->commands, line, len, true, &matches);
    if (c == NULL)
    {
        if (matches > 1)
        {
            say_unclear(table, table->commands, line, len);
        }
        else
        {
            say_unknown(table, line, len);
        }
        return;
    }
    if (refuse_shortened(table, c, len))
    {
        return;
    }
    (void)snprintf(path, sizeof path, "%s", c->name);
    run_row(table, c, (*rest != '\0') ? rest : NULL, path);
}

void cli_help(const cli_table *table, const char *args)
{
    char path[PATH_MAX_CHARS];
    const cli_command *c;
    const char *p;
    int matches = 0;
    int len;

    if (table == NULL)
    {
        return;
    }
    p = (args != NULL) ? skip_spaces(args) : "";
    if (*p == '\0')
    {
        help_list(table, cli_advanced());
        return;
    }
    if (is_only_word(p, "ALL"))
    {
        help_list(table, true);
        return;
    }
    len = word_length(p);
    c = find_in(table->commands, p, len, true, &matches);
    if (c == NULL)
    {
        if (matches > 1)
        {
            say_unclear(table, table->commands, p, len);
        }
        else
        {
            say_unknown(table, p, len);
        }
        return;
    }
    (void)snprintf(path, sizeof path, "%s", c->name);
    /* Further words walk down the sub-commands: HELP WIFI JOIN. */
    p = skip_spaces(p + len);
    while (*p != '\0' && c->subs != NULL)
    {
        const cli_command *sub;
        size_t used = strlen(path);

        len = word_length(p);
        sub = find_in(c->subs, p, len, true, &matches);
        if (sub == NULL)
        {
            say(table->print, "%s has no '%.*s'. Here is %s:\r\n\r\n", path, len, p, path);
            break;
        }
        (void)snprintf(path + used, sizeof path - used, " %s", sub->name);
        c = sub;
        p = skip_spaces(p + len);
    }
    help_command(table, c, path);
}

int cli_on_off(const char *args)
{
    if (args == NULL || *skip_spaces(args) == '\0')
    {
        return -1;
    }
    args = skip_spaces(args);
    if (is_only_word(args, "ON"))
    {
        return 1;
    }
    if (is_only_word(args, "OFF"))
    {
        return 0;
    }
    return -2;
}

void cli_heading(cli_print print, const char *title)
{
    say(print, "%s\r\n", (title != NULL) ? title : "");
}

void cli_field(cli_print print, const char *label, const char *fmt, ...)
{
    char value[128];
    va_list ap;

    va_start(ap, fmt);
    (void)vsnprintf(value, sizeof value, fmt, ap);
    va_end(ap);
    say(print, "  %-*s %s\r\n", FIELD_LABEL_WIDTH, (label != NULL) ? label : "", value);
}
