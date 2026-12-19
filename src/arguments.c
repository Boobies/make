#include "arguments.h"
#include "message.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wctype.h>

/* MAKEFLAGS has its own quoting convention. Never evaluate it in a shell. */
static struct words flag_words(const wchar_t *text)
{
    struct words tokens = {0};
    text = skip_blanks(text);
    if (*text && wcsspn(text, L"deiknqrstS") == wcslen(text)) {
        struct buffer letters = {0};
        append_char(&letters, L'-');
        append_string(&letters, text);
        push_word(&tokens, take_text(&letters));
        return tokens;
    }
    while (*(text = skip_blanks(text))) {
        struct buffer word = {0};
        wchar_t quote = 0;
        while (*text && (quote || !iswblank((wint_t)*text))) {
            wchar_t ch = *text++;
            if (!quote && (ch == L'\'' || ch == L'"'))
                quote = ch;
            else if (quote && ch == quote)
                quote = 0;
            else if (ch == L'\\' && quote != L'\'') {
                if (!*text)
                    fatal(MSG_BAD_OPTION, "MAKEFLAGS");
                if (quote == L'"' && !wcschr(L"\"\\$", *text))
                    append_char(&word, ch);
                append_char(&word, *text++);
            } else {
                append_char(&word, ch);
            }
        }
        if (quote)
            fatal(MSG_BAD_OPTION, "MAKEFLAGS");
        push_word(&tokens, take_text(&word));
    }
    return tokens;
}

static void option_argument(struct invocation *args, wchar_t opt, const wchar_t *value,
                            bool inherited)
{
    if (opt == L'f') {
        if (inherited)
            fatal(MSG_BAD_OPTION, "-f");
        if (contains_word(&args->files, value))
            fatal(MSG_REPEATED_FILE, value);
        add_word(&args->files, value);
        return;
    }
    wchar_t *end;
    errno = 0;
    unsigned long jobs = wcstoul(value, &end, 10);
    if (errno || *end || !jobs || *value == L'-' || iswspace((wint_t)*value))
        fatal(MSG_BAD_JOBS, value);
    args->options.jobs = jobs;
    args->jobs_option = true;
    args->jobs_from_argv = !inherited;
    args->propagate |= !inherited;
}

static void options(struct invocation *args, const struct words *words, bool inherited)
{
    bool operands_only = false;
    struct options *opts = &args->options;
    for (size_t i = 0; i < words->count; ++i) {
        const wchar_t *word = words->items[i];
        if (!operands_only && !wcscmp(word, L"--")) {
            operands_only = true;
            continue;
        }
        if (operands_only || word[0] != L'-' || !word[1]) {
            if (wcschr(word, L'=')) {
                if (!inherited && args->goals.count)
                    fatal(MSG_LATE_DEFINITION, word);
                add_word(inherited ? &args->inherited : &args->definitions, word);
                args->propagate |= !inherited;
            } else {
                if (inherited || !valid_target(word))
                    fatal(MSG_BAD_TARGET, word);
                add_word(&args->goals, word);
            }
            continue;
        }
        for (const wchar_t *p = word + 1; *p; ++p) {
            wchar_t opt = *p;
            if (opt == L'f' || opt == L'j') {
                const wchar_t *value = p + 1;
                if (!*value) {
                    if (++i == words->count)
                        fatal(MSG_MISSING_ARGUMENT, opt == L'f' ? "-f" : "-j");
                    value = words->items[i];
                }
                option_argument(args, opt, value, inherited);
                break;
            }
            switch (opt) {
            case L'd': opts->debug = true; break;
            case L'e': opts->environment = true; break;
            case L'i': opts->ignore = true; break;
            case L'k': case L'S':
                opts->keep_going = opt == L'k';
                args->keep_option = true;
                break;
            case L'n': opts->dry_run = true; break;
            case L'p':
                if (inherited)
                    fatal(MSG_BAD_OPTION, "-p");
                opts->print = true;
                break;
            case L'q': opts->question = true; break;
            case L'r': opts->no_builtins = true; break;
            case L's': opts->silent = true; break;
            case L't': opts->touch = true; break;
            default:
                fatal(MSG_BAD_OPTION, to_locale(word));
            }
            if (!inherited && opt != L'p')
                args->propagate = true;
        }
    }
}

void parse_arguments(struct invocation *args, int argc, char **argv)
{
    args->options.jobs = 1;
    const char *flags = getenv("MAKEFLAGS");
    if (flags) {
        wchar_t *value = from_locale(flags);
        struct words inherited = flag_words(value);
        options(args, &inherited, true);
        free_words(&inherited);
        free(value);
    }
    for (int i = 1; i < argc; ++i)
        push_word(&args->command, from_locale(argv[i]));
    options(args, &args->command, false);
}

/* pwd -L trusts PWD only if it names this directory without dot components. */
static bool logical_directory(const char *path)
{
    if (!path || *path != '/')
        return false;
    for (const char *p = path; *p; ) {
        p += strspn(p, "/");
        size_t length = strcspn(p, "/");
        if ((length == 1 && p[0] == '.') || (length == 2 && !strncmp(p, "..", 2)))
            return false;
        p += length;
    }
    struct stat logical, current;
    return stat(path, &logical) == 0 && stat(".", &current) == 0 &&
           logical.st_dev == current.st_dev && logical.st_ino == current.st_ino;
}

static wchar_t *working_directory(void)
{
    const char *logical = getenv("PWD");
    if (logical_directory(logical))
        return from_locale(logical);
    size_t capacity = 0;
    char *path = NULL;
    do {
        path = grow_array(path, &capacity, capacity + 1, 1);
        if (getcwd(path, capacity)) {
            wchar_t *result = from_locale(path);
            free(path);
            return result;
        }
    } while (errno == ERANGE);
    fatal(MSG_PATH_ERROR, ".", strerror(errno));
}

static wchar_t *system_shell(void)
{
    size_t n = confstr(_CS_PATH, NULL, 0);
    if (!n)
        fatal(MSG_SHELL_ERROR, strerror(errno));
    char *path = malloc(n);
    if (!path)
        fatal(MSG_MEMORY);
    if (!confstr(_CS_PATH, path, n))
        fatal(MSG_SHELL_ERROR, strerror(errno));
    char *save = NULL;
    for (char *dir = strtok_r(path, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
        struct buffer name = {0};
        wchar_t *part = from_locale(dir);
        append_string(&name, part);
        free(part);
        append_string(&name, L"/sh");
        char *bytes = to_locale(name.data);
        bool found = access(bytes, X_OK) == 0;
        free(bytes);
        if (found) {
            free(path);
            return take_text(&name);
        }
        free(name.data);
    }
    fatal(MSG_SHELL_ERROR, strerror(ENOENT));
}

static void flag_word(struct buffer *output, const wchar_t *word)
{
    if (output->length)
        append_char(output, L' ');
    for (; *word; ++word) {
        if (iswblank((wint_t)*word) || wcschr(L"\\\"'", *word))
            append_char(output, L'\\');
        append_char(output, *word);
    }
}

static void flag_definition(struct buffer *flags, const wchar_t *word, bool *operands_only)
{
    if (*word == L'-' && !*operands_only) {
        flag_word(flags, L"--");
        *operands_only = true;
    }
    flag_word(flags, word);
}

static wchar_t *format_flags(const struct invocation *args, const struct make *make,
                             bool replace_inherited)
{
    struct buffer flags = {0}, letters = {0};
    append_char(&letters, L'-');
    const struct options *opts = &args->options;
    if (opts->debug) append_char(&letters, L'd');
    if (opts->environment) append_char(&letters, L'e');
    if (opts->ignore) append_char(&letters, L'i');
    if (args->keep_option) append_char(&letters, opts->keep_going ? L'k' : L'S');
    if (opts->dry_run) append_char(&letters, L'n');
    if (opts->question) append_char(&letters, L'q');
    if (opts->no_builtins) append_char(&letters, L'r');
    if (opts->silent) append_char(&letters, L's');
    if (opts->touch) append_char(&letters, L't');
    if (letters.length > 1)
        flag_word(&flags, letters.data);
    free(letters.data);
    if (args->jobs_option) {
        wchar_t number[sizeof(unsigned long) * CHAR_BIT + 1];
        swprintf(number, sizeof number / sizeof number[0], L"%lu", opts->jobs);
        flag_word(&flags, L"-j");
        flag_word(&flags, number);
    }
    /* Store effective values so a sub-make recovers an immediate definition
       even if the macros used in its original expression have since changed. */
    bool operands_only = false;
    if (replace_inherited) {
        for (size_t i = 0; i < args->inherited.count; ++i)
            flag_definition(&flags, args->inherited.items[i], &operands_only);
    }
    for (size_t i = 0; i < make->macros.count; ++i) {
        const struct macro *m = &make->macros.items[i];
        bool inherited = !replace_inherited && m->origin == ORIGIN_MAKEFLAGS;
        if ((!inherited && m->origin != ORIGIN_COMMAND_LINE) || !wcscmp(m->name, L"MAKEFLAGS"))
            continue;
        wchar_t *definition = macro_definition(m, false);
        flag_definition(&flags, definition, &operands_only);
        free(definition);
    }
    return take_text(&flags);
}

static void publish_flags(struct make *make, const struct invocation *args, const wchar_t *original)
{
    struct macro *assigned = find_macro(&make->macros, L"MAKEFLAGS");
    enum origin origin = assigned ? assigned->origin : ORIGIN_BUILTIN;
    wchar_t *encoded = NULL;
    if (assigned) {
        /* Reuse the argument parser to merge the replacement with the real
           command line, without applying the replacement to our own options. */
        struct expansion context = {0};
        wchar_t *text = expand(&make->macros, L"$(MAKEFLAGS)", &context);
        struct words base = flag_words(text);
        struct invocation child = {0};
        options(&child, &base, true);
        options(&child, &args->command, false);
        encoded = format_flags(&child, make, true);
        free_arguments(&child);
        free_words(&base);
        free(text);
    } else if (args->propagate) {
        encoded = format_flags(args, make, false);
    }
    const wchar_t *value = encoded ? encoded : original;
    if (assigned || wcscmp(value, original))
        set_environment(L"MAKEFLAGS", value);
    define_macro(&make->macros, L"MAKEFLAGS", value, ASSIGN_LITERAL, origin);
    free(encoded);
}

static void read_operands(struct make *make, const struct words *words, enum origin source)
{
    for (size_t i = 0; i < words->count; ++i)
        if (!read_definition(&make->macros, words->items[i], source))
            fatal(MSG_BAD_DEFINITION, words->items[i]);
}

void initial_macros(struct make *make, const struct invocation *args, const char *program,
                    const struct words *environment)
{
    read_operands(make, &args->definitions, ORIGIN_COMMAND_LINE);
    read_operands(make, &args->inherited, ORIGIN_MAKEFLAGS);

    wchar_t *cwd = working_directory();
    bool inherited_curdir = false;
    const wchar_t *flags = L"";
    enum origin env = args->options.environment ? ORIGIN_ENV_OVERRIDE : ORIGIN_ENVIRONMENT;
    for (size_t i = 0; i < environment->count; ++i) {
        const wchar_t *item = environment->items[i];
        const wchar_t *equal = wcschr(item, L'=');
        if (!equal || equal == item)
            continue;
        wchar_t *name = copy_text(item, (size_t)(equal - item));
        if (!wcscmp(name, L"MAKEFLAGS"))
            flags = equal + 1;
        else if (!wcscmp(name, L"CURDIR") && !args->options.environment)
            inherited_curdir = true;
        else if (wcscmp(name, L"SHELL"))
            define_macro(&make->macros, name, equal + 1, ASSIGN_DELAYED, env);
        struct macro *m = find_macro(&make->macros, name);
        if (m)
            m->inherited = true;
        free(name);
    }
    define_macro(&make->macros, L"CURDIR", cwd, ASSIGN_LITERAL, ORIGIN_BUILTIN);
    if (inherited_curdir) {
        struct macro *curdir = find_macro(&make->macros, L"CURDIR");
        curdir->inherited = true;
        set_environment(L"CURDIR", curdir->value);
    }
    wchar_t *invoked = from_locale(program);
    struct buffer absolute = {0};
    if (*invoked != L'/' && wcschr(invoked, L'/')) {
        append_string(&absolute, cwd);
        if (cwd[wcslen(cwd) - 1] != L'/')
            append_char(&absolute, L'/');
    }
    append_string(&absolute, invoked);
    define_macro(&make->macros, L"MAKE", absolute.data, ASSIGN_LITERAL, ORIGIN_BUILTIN);
    free(absolute.data);
    free(invoked);
    free(cwd);
    wchar_t *shell = system_shell();
    define_macro(&make->macros, L"SHELL", shell, ASSIGN_LITERAL, ORIGIN_BUILTIN);
    free(shell);

    publish_flags(make, args, flags);
    refresh_environment(&make->macros, &(struct expansion){0});
    for (size_t i = 0; i < make->macros.count; ++i) {
        const struct macro *m = &make->macros.items[i];
        if (m->origin == ORIGIN_COMMAND_LINE && wcscmp(m->name, L"SHELL") &&
            wcscmp(m->name, L"MAKEFLAGS"))
            set_environment(m->name, m->value);
    }
}

void free_arguments(struct invocation *args)
{
    free_words(&args->command);
    free_words(&args->files);
    free_words(&args->goals);
    free_words(&args->definitions);
    free_words(&args->inherited);
}
