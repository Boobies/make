#include "macro.h"
#include "message.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

struct macro *find_macro(struct macros *macros, const wchar_t *name)
{
    for (size_t i = 0; i < macros->count; ++i)
        if (wcscmp(macros->items[i].name, name) == 0)
            return &macros->items[i];
    return NULL;
}

static wchar_t *shell_value(const wchar_t *command)
{
    char *bytes = to_locale(command);
    FILE *pipe = popen(bytes, "r");
    if (!pipe)
        fatal(MSG_SHELL_ERROR, strerror(errno));
    free(bytes);

    struct buffer output = {0};
    bool leading = true, pending_newline = false;
    char *line = NULL;
    size_t capacity = 0;
    while (getline(&line, &capacity, pipe) >= 0) {
        wchar_t *decoded = from_locale(line);
        const wchar_t *p = decoded;
        if (leading)
            while (iswspace((wint_t)*p))
                ++p;
        for (; *p; ++p) {
            leading = false;
            if (pending_newline)
                append_char(&output, L' ');
            pending_newline = *p == L'\n';
            if (!pending_newline)
                append_char(&output, *p);
        }
        free(decoded);
    }
    int read_error = feof(pipe) ? 0 : errno;
    free(line);
    if (pclose(pipe) == -1 || read_error)
        fatal(MSG_SHELL_ERROR, strerror(read_error ? read_error : errno));
    return take_text(&output);
}

void define_macro(struct macros *macros, const wchar_t *name, const wchar_t *value,
                  enum assignment_kind kind, enum origin origin)
{
    struct macro *entry = find_macro(macros, name);
    if (entry && (entry->origin > origin || kind == ASSIGN_CONDITIONAL))
        return;

    bool immediate = kind == ASSIGN_LITERAL || kind == ASSIGN_IMMEDIATE ||
                     (kind == ASSIGN_APPEND && entry && entry->immediate);
    bool expand_now = (immediate && kind != ASSIGN_LITERAL) ||
                      kind == ASSIGN_IMMEDIATE_ESCAPED || kind == ASSIGN_SHELL;
    struct expansion context = { .preserve_dollars = kind == ASSIGN_IMMEDIATE_ESCAPED };
    wchar_t *result = expand_now ? expand(macros, value, &context)
                                 : copy_text(value, wcslen(value));
    if (kind == ASSIGN_SHELL) {
        struct saved_variable *saved = command_environment(macros, &(struct expansion){0});
        wchar_t *captured = shell_value(result);
        restore_exports(saved);
        free(result);
        result = captured;
    }
    if (entry && kind == ASSIGN_APPEND) {
        struct buffer joined = {0};
        append_string(&joined, entry->value);
        append_char(&joined, L' ');
        append_string(&joined, result);
        free(result);
        result = take_text(&joined);
    }
    if (!entry) {
        macros->items = grow_array(macros->items, &macros->capacity, macros->count + 1,
                                   sizeof *macros->items);
        entry = &macros->items[macros->count++];
        *entry = (struct macro){ .name = copy_text(name, wcslen(name)) };
    }
    free(entry->value);
    entry->value = result;
    entry->origin = origin;
    entry->immediate = immediate;
}

/* Both -p and MAKEFLAGS produce definitions that make may read again.
   Protect leading blanks from the assignment parser and literal dollars
   from immediate expansion. Delayed values still contain macro references. */
wchar_t *macro_definition(const struct macro *macro, bool spaced)
{
    struct buffer definition = {0};
    append_string(&definition, macro->name);
    if (spaced)
        append_char(&definition, L' ');
    append_string(&definition, macro->immediate ? L"::=" : L"=");
    if (spaced)
        append_char(&definition, L' ');
    if (iswblank((wint_t)macro->value[0]))
        append_string(&definition, L"$()");
    for (const wchar_t *p = macro->value; *p; ++p) {
        if (macro->immediate && *p == L'$')
            append_char(&definition, *p);
        append_char(&definition, *p);
    }
    return take_text(&definition);
}

static wchar_t closing(wchar_t opening)
{
    if (opening == L'(')
        return L')';
    if (opening == L'{')
        return L'}';
    return L'\0';
}

static const wchar_t *after_reference(const wchar_t *dollar)
{
    wchar_t end = closing(dollar[1]);
    if (!end)
        return dollar + (dollar[1] ? 2 : 1);
    const wchar_t *p = dollar + 2;
    while (*p && *p != end)
        p = *p == L'$' ? after_reference(p) : p + 1;
    if (!*p)
        fatal(MSG_UNCLOSED_MACRO, dollar);
    return p + 1;
}

size_t macro_span(const wchar_t *text, const wchar_t *delimiters)
{
    const wchar_t *p = text;
    while (*p && !wcschr(delimiters, *p))
        p = *p == L'$' ? after_reference(p) : p + 1;
    return (size_t)(p - text);
}

static wchar_t *entry_value(struct macros *macros, struct macro *entry,
                            struct expansion *context)
{
    if (!entry)
        return copy_text(L"", 0);
    if (entry->immediate)
        return copy_text(entry->value, wcslen(entry->value));
    if (entry->expanding)
        fatal(MSG_MACRO_CYCLE, entry->name);
    entry->expanding = true;
    wchar_t *result = expand(macros, entry->value, context);
    entry->expanding = false;
    return result;
}

/* All strings borrow storage from the expanded substitution operands. */
struct substitution {
    const wchar_t *prefix, *suffix;
    size_t prefix_length, suffix_length;
    /* For a constant replacement, before is NULL and after holds all the text. */
    const wchar_t *before, *after;
    int (*separator)(wint_t);
};

static int suffix_separator(wint_t ch)
{
    return iswblank(ch) || ch == L'\n';
}

static struct substitution parse_substitution(wchar_t *text)
{
    wchar_t *equal = wcschr(text, L'=');
    if (!equal)
        fatal(MSG_BAD_DEFINITION, text);
    *equal = L'\0';
    wchar_t *percent = wcschr(text, L'%');
    const wchar_t *suffix = percent ? percent + 1 : text;
    struct substitution sub = {
        .prefix = text, .prefix_length = percent ? (size_t)(percent - text) : 0,
        .suffix = suffix, .suffix_length = wcslen(suffix),
        .before = L"", .after = equal + 1,
        .separator = percent ? iswspace : suffix_separator
    };
    if (percent) {
        wchar_t *slot = wcschr(equal + 1, L'%');
        if (slot) {
            *slot = L'\0';
            sub.before = equal + 1;
            sub.after = slot + 1;
        } else {
            sub.before = NULL;
        }
    }
    return sub;
}

static bool replace_word(struct buffer *out, const struct substitution *sub,
                         const wchar_t *word, size_t length)
{
    size_t prefix = sub->prefix_length, suffix = sub->suffix_length;
    if (length < prefix || length - prefix < suffix ||
        wmemcmp(word, sub->prefix, prefix) || wmemcmp(word + length - suffix, sub->suffix, suffix))
        return false;

    if (sub->before) {
        append_string(out, sub->before);
        append_text(out, word + prefix, length - prefix - suffix);
    }
    append_string(out, sub->after);
    return true;
}

static wchar_t *substitute(const wchar_t *value, const struct substitution *sub)
{
    struct buffer result = {0};
    while (*value) {
        if (sub->separator((wint_t)*value)) {
            append_char(&result, *value++);
            continue;
        }
        const wchar_t *start = value;
        while (*value && !sub->separator((wint_t)*value))
            ++value;
        size_t length = (size_t)(value - start);
        if (!replace_word(&result, sub, start, length))
            append_text(&result, start, length);
    }
    return take_text(&result);
}

/* Select D/F on the actual name. Escape each list item separately so
   the separating spaces remain visible to the recipe interpreter. */
static void automatic_word(struct buffer *out, const wchar_t *path, wchar_t modifier)
{
    size_t length = wcslen(path);
    const wchar_t *slash = modifier ? wcsrchr(path, L'/') : NULL;
    if (modifier == L'F' && slash) {
        path = slash + 1;
        length = wcslen(path);
    } else if (modifier == L'D') {
        if (slash) {
            while (slash > path && slash[-1] == L'/')
                --slash;
            length = slash == path ? 1 : (size_t)(slash - path);
        } else {
            path = L".";
            length = 1;
        }
    }
    /* POSIX shell 2.2, for an ordinary unquoted filename argument.
       A path from PROJECTDIR can contain $ even when rule names cannot.
       Make won't rescan this expansion, so the shell needs \$ here.
       Substitutions operate on this same string, as for any other macro. */
    static const wchar_t special[] = L" \t|&;<>()$`\\\"'*?[]^!#~={,}";
    size_t start = 0;
    for (size_t i = 0; i < length; ++i) {
        if (wcschr(special, path[i])) {
            append_text(out, path + start, i - start);
            append_char(out, L'\\');
            start = i;
        }
    }
    append_text(out, path + start, length - start);
}

static wchar_t *automatic_value(const struct automatic *vars, const wchar_t *name)
{
    if (!name[0] || (name[1] && (name[2] || (name[1] != L'D' && name[1] != L'F'))))
        return NULL;
    struct buffer result = {0};
    const wchar_t *path = NULL;
    switch (name[0]) {
    case L'@': path = vars->target; break;
    case L'%': path = vars->member; break;
    case L'<': path = vars->implicit; break;
    case L'*': path = vars->stem; break;
    case L'^': case L'+': case L'?': {
        bool separate = false;
        for (size_t i = 0; i < vars->count; ++i) {
            const struct prerequisite *dep = &vars->prerequisites[i];
            if ((name[0] == L'^' && !dep->first) || (name[0] == L'?' && !dep->newer))
                continue;
            if (separate)
                append_char(&result, L' ');
            automatic_word(&result, dep->name, name[1]);
            separate = true;
        }
        break;
    }
    default: return NULL;
    }
    if (path)
        automatic_word(&result, path, name[1]);
    return take_text(&result);
}

static wchar_t *macro_value(struct macros *macros, const wchar_t *name,
                            struct expansion *context, const struct substitution *sub)
{
    wchar_t *value = context->automatic ? automatic_value(context->automatic, name) : NULL;
    if (!value) {
        if (!wcscmp(name, L"MAKE"))
            context->used_make = true;
        value = entry_value(macros, find_macro(macros, name), context);
    }
    if (sub) {
        wchar_t *replaced = substitute(value, sub);
        free(value);
        return replaced;
    }
    return value;
}

static wchar_t *expand_reference(struct macros *macros, const wchar_t *start,
                                 const wchar_t *end, struct expansion *context)
{
    const wchar_t *colon = start;
    while (colon < end && *colon != L':')
        colon = *colon == L'$' ? after_reference(colon) : colon + 1;
    wchar_t *source = copy_text(start, (size_t)(colon - start));
    wchar_t *name = expand(macros, source, context);
    free(source);
    struct substitution sub = {0};
    wchar_t *expanded = NULL;
    if (colon < end) {
        source = copy_text(colon + 1, (size_t)(end - colon - 1));
        expanded = expand(macros, source, context);
        free(source);
        sub = parse_substitution(expanded);
    }
    wchar_t *value = macro_value(macros, name, context, colon < end ? &sub : NULL);
    free(expanded);
    free(name);
    return value;
}

wchar_t *expand(struct macros *macros, const wchar_t *text, struct expansion *context)
{
    struct buffer out = {0};
    while (*text) {
        const wchar_t *dollar = wcschr(text, L'$');
        if (!dollar) {
            append_string(&out, text);
            break;
        }
        append_text(&out, text, (size_t)(dollar - text));
        text = after_reference(dollar);
        if (dollar[1] == L'$') {
            append_char(&out, L'$');
            if (context->preserve_dollars)
                append_char(&out, L'$');
        } else if (closing(dollar[1])) {
            wchar_t *value = expand_reference(macros, dollar + 2, text - 1, context);
            append_string(&out, value);
            free(value);
        } else if (dollar[1]) {
            wchar_t name[] = { dollar[1], L'\0' };
            wchar_t *value = macro_value(macros, name, context, NULL);
            append_string(&out, value);
            free(value);
        }
    }
    return take_text(&out);
}

static void set_variable(const char *key, const wchar_t *value)
{
    char *bytes = to_locale(value);
    if (setenv(key, bytes, 1))
        fatal(MSG_PATH_ERROR, key, strerror(errno));
    free(bytes);
}

void set_environment(const wchar_t *name, const wchar_t *value)
{
    char *key = to_locale(name);
    set_variable(key, value);
    free(key);
}

static bool updates_environment(const struct macro *m)
{
    return (m->origin == ORIGIN_MAKEFILE || m->origin == ORIGIN_MAKEFLAGS) &&
           (m->inherited || !wcscmp(m->name, L"MAKEFLAGS")) && wcscmp(m->name, L"SHELL");
}

void refresh_environment(struct macros *macros, struct expansion *context)
{
    for (size_t i = 0; i < macros->count; ++i) {
        struct macro *m = &macros->items[i];
        if (!updates_environment(m))
            continue;
        wchar_t *value = entry_value(macros, m, context);
        set_environment(m->name, value);
        free(value);
    }
}

struct saved_variable {
    char *key, *value;
    struct saved_variable *next;
};

/* popen() and the recipe launcher both inherit environ. Apply explicit
   exports only for the command, so they cannot affect make's own lookups
   (for example PROJECTDIR) or a restarted makefile parse. */
struct saved_variable *command_environment(struct macros *macros, struct expansion *context)
{
    refresh_environment(macros, context);
    struct saved_variable *saved = NULL;
    for (size_t i = 0; i < macros->exports.count; ++i) {
        const wchar_t *name = macros->exports.items[i];
        struct macro *m = find_macro(macros, name);
        if (!m || updates_environment(m))
            continue;
        struct saved_variable *entry = malloc(sizeof *entry);
        if (!entry)
            fatal(MSG_MEMORY);
        entry->key = to_locale(name);
        const char *old = getenv(entry->key);
        entry->value = old ? strdup(old) : NULL;
        if (old && !entry->value)
            fatal(MSG_MEMORY);
        entry->next = saved;
        saved = entry;
        wchar_t *value = entry_value(macros, m, context);
        set_variable(entry->key, value);
        free(value);
    }
    return saved;
}

void restore_exports(struct saved_variable *saved)
{
    while (saved) {
        struct saved_variable *next = saved->next;
        if (saved->value ? setenv(saved->key, saved->value, 1) : unsetenv(saved->key))
            fatal(MSG_PATH_ERROR, saved->key, strerror(errno));
        free(saved->key);
        free(saved->value);
        free(saved);
        saved = next;
    }
}

void free_macros(struct macros *macros)
{
    for (size_t i = 0; i < macros->count; ++i) {
        free(macros->items[i].name);
        free(macros->items[i].value);
    }
    free(macros->items);
    free_words(&macros->exports);
    *macros = (struct macros){0};
}
