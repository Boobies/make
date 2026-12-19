#include "arguments.h"
#include "file.h"
#include "message.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

extern char **environ;

static void read_files(struct make *make, const struct words *files)
{
    if (files->count) {
        for (size_t i = 0; i < files->count; ++i) {
            char *path = to_locale(files->items[i]);
            int error = read_named_makefile(make, path, !strcmp(path, "-"));
            if (error)
                fatal(MSG_PATH_ERROR, path, strerror(error));
            free(path);
        }
        return;
    }
    static const char *const names[] = { "makefile", "Makefile" };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i) {
        int error = read_named_makefile(make, names[i], false);
        if (!error)
            return;
        if (error != ENOENT && error != ENOTDIR)
            fatal(MSG_PATH_ERROR, names[i], strerror(error));
    }
    for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i) {
        wchar_t *name = from_locale(names[i]);
        wchar_t *history = sccs_history(name, 0);
        if (history) {
            free(history);
            struct target *target = get_target(make, name);
            make->remaking_include = true;
            bool ok = update_target(make, target);
            make->remaking_include = false;
            if (!ok)
                exit(2);
            int error = read_named_makefile(make, names[i], false);
            if (error)
                fatal(MSG_PATH_ERROR, names[i], strerror(error));
            free(name);
            return;
        }
        free(name);
    }
}

static void print_database(const struct make *make)
{
    for (size_t i = 0; i < make->macros.count; ++i) {
        wchar_t *definition = macro_definition(&make->macros.items[i], true);
        printf("%ls\n", definition);
        free(definition);
    }
    putchar('\n');
    for (size_t i = 0; i < make->rule_count; ++i) {
        const struct rule *rule = make->rules[i];
        if (!rule)
            continue;
        if (rule->target.slot == SIZE_MAX && rule->commands.count &&
            lookup_target(make, rule->target.text)->recipe != rule)
            continue;
        wchar_t *header = rule_header(rule);
        printf("%ls", header);
        free(header);
        size_t first = 0;
        if (rule->commands.count && empty_command(rule, 0)) {
            fputs(" ;", stdout);
            first = 1;
        }
        putchar('\n');
        for (size_t j = first; j < rule->commands.count; ++j)
            printf("\t%ls\n", rule->commands.items[j]);
    }
    if (ferror(stdout) || fflush(stdout))
        fatal(MSG_WRITE_ERROR, strerror(errno));
}

static void restore_environment(struct words *original, const struct macros *macros)
{
    /* A restarted parse must observe the environment of the original invocation. */
    for (size_t i = 0; i < macros->count; ++i) {
        const struct macro *m = &macros->items[i];
        if (m->origin != ORIGIN_COMMAND_LINE && !m->inherited &&
            wcscmp(m->name, L"MAKEFLAGS") && wcscmp(m->name, L"CURDIR"))
            continue;
        const wchar_t *old = NULL;
        size_t length = wcslen(m->name);
        for (size_t j = 0; j < original->count; ++j) {
            const wchar_t *entry = original->items[j];
            if (!wcsncmp(entry, m->name, length) && entry[length] == L'=') {
                old = entry + length + 1;
                break;
            }
        }
        if (old)
            set_environment(m->name, old);
        else {
            char *key = to_locale(m->name);
            if (unsetenv(key))
                fatal(MSG_PATH_ERROR, key, strerror(errno));
            free(key);
        }
    }
}

int main(int argc, char **argv)
{
    init_messages();
    struct invocation invocation = {0};
    parse_arguments(&invocation, argc, argv);
    const char *program = argc && argv[0] ? argv[0] : "make";
    if (invocation.options.debug)
        enable_trace(program);
    struct job_pool pool;
    open_pool(&pool, invocation.options.jobs, invocation.jobs_from_argv);
    struct words environment = {0};
    for (char **p = environ; *p; ++p)
        push_word(&environment, from_locale(*p));
    struct replay_files replay = {0};
    bool any_outdated = false;
    int status;
    for (;;) {
        struct make make = { .pool = &pool, .options = invocation.options, .replay = &replay };
        initial_macros(&make, &invocation, program, &environment);
        trace(0, make.options.no_builtins ? TRACE_NO_BUILTINS : TRACE_BUILTINS);
        load_builtins(&make);
        read_files(&make, &invocation.files);
        enum include_result includes = remake_includes(&make);
        any_outdated |= make.out_of_date;
        if (includes == INCLUDES_CHANGED) {
            restore_environment(&environment, &make.macros);
            free_make(&make);
            continue;
        }
        if (make.options.print)
            print_database(&make);
        bool ok = includes == INCLUDES_READY && update_goals(&make, &invocation.goals);
        any_outdated |= make.out_of_date;
        if (ok && !any_outdated)
            inform(MSG_NO_ACTION);
        status = !ok ? 2 : make.options.question && any_outdated ? 1 : 0;
        free_make(&make);
        break;
    }
    close_pool(&pool);
    free_replay(&replay);
    free_words(&environment);
    free_arguments(&invocation);
    if (fflush(stdout))
        fatal(MSG_WRITE_ERROR, strerror(errno));
    return status;
}
