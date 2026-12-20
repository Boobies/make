#include "make.h"
#include "file.h"
#include "message.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

/* POSIX removes just one tab after an escaped recipe newline, after macros
   have expanded. The shell still receives the backslash and the newline. */
static void recipe_continuations(wchar_t *text)
{
    wchar_t *out = text;
    const wchar_t *p = text;
    while (*p) {
        if (p[0] == L'\\' && p[1] == L'\n') {
            *out++ = *p++;
            *out++ = *p++;
            if (*p == L'\t')
                ++p;
        } else {
            *out++ = *p++;
        }
    }
    *out = L'\0';
}

static pid_t invoke_shell(struct make *make, const wchar_t *command, struct expansion *context,
                          const struct recipe *recipe, bool recursive)
{
    wchar_t *shell = expand(&make->macros, L"$(SHELL)", context);
    char *program = to_locale(shell);
    char *bytes = to_locale(command);
    free(shell);
    struct saved_variable *saved = command_environment(&make->macros, context);
    char *base = strrchr(program, '/');
    char *args[] = { base ? base + 1 : program, recipe->ignore ? "-c" : "-ec", "--", bytes, NULL };
    pid_t pid;
    int error = spawn_shell(&pid, program, args, make->pool, recursive);
    restore_exports(saved);
    free(program);
    free(bytes);
    if (error) {
        diagnose(MSG_SHELL_ERROR, strerror(error));
        if (recipe->ignore)
            trace(recipe->indent + 1, TRACE_IGNORED_SHELL, recipe->target->name);
        return recipe->ignore ? 0 : -1;
    }
    return pid;
}

bool command_succeeded(const struct recipe *recipe, int status)
{
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
        return true;
    bool signaled = WIFSIGNALED(status);
    int value = signaled ? WTERMSIG(status) : WEXITSTATUS(status);
    if (recipe->ignore) {
        trace(recipe->indent + 1, signaled ? TRACE_IGNORED_SIGNAL : TRACE_IGNORED,
              value, recipe->target->name);
        return true;
    }
    trace(recipe->indent + 1, signaled ? TRACE_EXIT_SIGNAL : TRACE_EXIT_ERROR,
          value, recipe->target->name);
    diagnose(signaled ? MSG_COMMAND_SIGNAL : MSG_COMMAND_STATUS, recipe->target->name, value);
    return false;
}

/* Match the target being built, even when its recipe was inferred. */
static bool one_shell(const struct make *make, const wchar_t *name)
{
    if (!make->oneshell)
        return false;
    size_t length = wcslen(name);
    for (const struct rule *rule = make->oneshell; rule; rule = rule->next) {
        const struct patterns *list = &rule->prerequisites;
        if (!list->count)
            return true;
        for (size_t i = 0; i < list->count; ++i)
            if (matches_target(list->items[i], name, length))
                return true;
    }
    return false;
}

/* Expand each command separately so that a macro reference or escaped
   newline cannot consume part of the next command. In a grouped recipe
   only the first nonempty line is eligible for prefix processing. */
static wchar_t *command_text(struct make *make, struct recipe *recipe, struct expansion *context)
{
    const struct words *commands = &recipe->rule->commands;
    bool grouped = !recipe->next && commands->count > 1 && one_shell(make, recipe->target->name);
    if (grouped)
        trace(recipe->indent + 1, TRACE_GROUP, commands->count, recipe->target->name);
    struct buffer script = {0};
    do {
        size_t index = recipe->next++;
        const wchar_t *source = commands->items[index];
        if (!script.length && empty_command(recipe->rule, index))
            source = L"";
        wchar_t *line = expand(&make->macros, source, context);
        recipe_continuations(line);
        if (!grouped)
            return line;
        if (script.length)
            append_char(&script, L'\n');
        if (script.length || *skip_blanks(line))
            append_string(&script, line);
        free(line);
    } while (recipe->next < commands->count);
    return take_text(&script);
}

static pid_t run_command(struct make *make, struct recipe *recipe)
{
    struct target *target = recipe->target;
    const struct options *opts = &make->options;
    struct expansion context = { .automatic = &recipe->vars };
    size_t number = recipe->next + 1;
    wchar_t *line = command_text(make, recipe, &context);
    const wchar_t *p = skip_blanks(line);
    recipe->ignore = opts->ignore || target->ignore;
    bool quiet = opts->silent || target->silent;
    bool force = false;
    while (*p == L'-' || *p == L'@' || *p == L'+') {
        switch (*p++) {
        case L'-': recipe->ignore = true; break;
        case L'@': quiet |= !opts->dry_run; break;
        case L'+': force = true; break;
        }
    }
    bool run = force || (!(opts->question || opts->touch) &&
                         (!opts->dry_run || context.used_make || make->remaking_include));
    /* Explain execution without exposing commands hidden by @ or -s. */
    if (opts->debug) {
        enum message action = TRACE_RUN;
        if (!*p)
            action = TRACE_EMPTY;
        else if (!run)
            action = opts->question ? TRACE_QUERY : opts->touch ? TRACE_SKIP_TOUCH : TRACE_DRY;
        else if (force)
            action = TRACE_FORCE;
        else if (opts->dry_run)
            action = context.used_make ? TRACE_RECURSE : TRACE_REMAKE_COMMAND;
        trace(recipe->indent + 1, action, number, target->name);
    }
    if (*p && !quiet && (run || (opts->dry_run && !opts->question))) {
        if (printf("%ls\n", p) < 0 || fflush(stdout))
            fatal(MSG_WRITE_ERROR, strerror(errno));
    }
    pid_t pid = 0;
    if (*p && run)
        pid = invoke_shell(make, p, &context, recipe, force || context.used_make);
    /* A skipped empty expansion cannot change a prerequisite's time. */
    if (!run && *p)
        target->simulated = true;
    free(line);
    return pid;
}

/* Return a live child PID, zero on completion, or -1 on failure. */
pid_t next_command(struct make *make, struct recipe *recipe)
{
    while (recipe->rule && recipe->next < recipe->rule->commands.count) {
        pid_t pid = run_command(make, recipe);
        if (pid)
            return pid;
    }
    const struct options *opts = &make->options;
    struct target *target = recipe->target;
    if (opts->touch && !opts->question && !opts->dry_run) {
        if (target->phony) {
            trace(recipe->indent + 1, TRACE_SKIP_PHONY, target->name);
            return 0;
        }
        trace(recipe->indent + 1, TRACE_TOUCH, target->name);
        if (!touch_target(target->name))
            return -1;
        trace(recipe->indent + 1, TRACE_TOUCHED, target->name);
        if (!(opts->silent || target->silent))
            inform(MSG_TOUCH, target->name);
        target->simulated = false;
    }
    return 0;
}
