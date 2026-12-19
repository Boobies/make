#include "make.h"
#include "file.h"
#include "inference.h"
#include "message.h"

#include <errno.h>
#include <signal.h>
#include <stdcountof.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

struct dependency {
    const struct rule *rule;
    struct target *target;  /* NULL marks a .WAIT barrier. */
    bool reported;
};

struct plan {
    struct inference inferred;
    struct dependency *deps;
    size_t count, capacity;
    unsigned depth;
    wchar_t *archive;
    wchar_t *member;
    wchar_t *explicit_stem;
    struct recipe recipe;
    struct file_stamp before;
    pid_t pid;
    size_t last_scan, blocked_at;
    bool waiting_for_slot;
    struct plan *next;
    struct plan *next_running;
};

struct schedule {
    struct make *make;
    struct plan *plans;
    struct plan *running;
    size_t active, scan;
    bool failed;
};

static void split_archive(struct plan *plan, const wchar_t *name)
{
    const wchar_t *open = wcschr(name, L'(');
    if (!open || !valid_target(name))
        return;
    plan->archive = copy_text(name, (size_t)(open - name));
    plan->member = copy_text(open + 1, wcslen(open + 1) - 1);
}

static void add_dependency(struct make *make, struct plan *plan, const struct rule *rule,
                           const wchar_t *name)
{
    struct target *child = !wcscmp(name, L".WAIT") ? NULL : get_target(make, name);
    plan->deps = grow_array(plan->deps, &plan->capacity, plan->count + 1, sizeof *plan->deps);
    plan->deps[plan->count++] = (struct dependency){ .rule = rule, .target = child };
    if (tracing() && child)
        trace(plan->recipe.indent + 1, rule == plan->inferred.rule ?
              TRACE_INFERRED_DEP : TRACE_EXPLICIT_DEP, name, plan->recipe.target->name);
}

static void gather_dependencies(struct make *make, struct plan *plan)
{
    const struct target *target = plan->recipe.target;
    const struct inference *inferred = &plan->inferred;
    const struct rule *next = inferred->rule;
    size_t position = next && next->target.slot != SIZE_MAX ? next->order : SIZE_MAX;
    for (const struct rule *rule = target->rules; rule || next; ) {
        if (next && (!rule || position < rule->order)) {
            for (size_t i = 0; i < inferred->prerequisites.count; ++i)
                add_dependency(make, plan, next, inferred->prerequisites.items[i]);
            next = NULL;
        } else {
            if (rule != target->recipe && rule->prerequisites.count)
                trace_rule(plan->recipe.indent + 1, TRACE_DECLARED, rule, target->name);
            for (size_t i = 0; i < rule->prerequisites.count; ++i) {
                const wchar_t *name = explicit_prerequisite(rule, i);
                if (name)
                    add_dependency(make, plan, rule, name);
            }
            rule = rule->next;
        }
    }
}

static bool stopped(const struct schedule *schedule)
{
    return schedule->failed && !schedule->make->options.keep_going;
}

static void complete(struct schedule *schedule, struct target *target, bool success)
{
    if (!success)
        trace(target->plan->recipe.indent, TRACE_FAILED, target->name);
    else if (target->plan->recipe.next || target->visit == RUNNING)
        trace(target->plan->recipe.indent, target->simulated ? TRACE_SIMULATED : TRACE_DONE,
              target->name);
    target->visit = success ? FINISHED : FAILED;
    schedule->failed |= !success;
}

static void release_slot(struct schedule *schedule)
{
    if (--schedule->active)
        return_token(schedule->make->pool);
}

/* Keep all filesystem work outside the signal handler. SIGCHLD wakes the
   atomic wait below even if the child exits just before sigsuspend(). */
static volatile sig_atomic_t interrupted;
static const int events[] = { SIGHUP, SIGINT, SIGQUIT, SIGTERM, SIGCHLD };
static struct sigaction saved[countof(events)];
static sigset_t watched;

static void on_event(int signal_number)
{
    if (signal_number != SIGCHLD)
        interrupted = signal_number;
}

static void watch_events(const struct options *options)
{
    sigemptyset(&watched);
    struct sigaction action = { .sa_handler = on_event };
    sigemptyset(&action.sa_mask);
    for (size_t i = 0; i < countof(events); ++i) {
        int event = events[i];
        if (sigaction(event, NULL, &saved[i]))
            fatal(MSG_SIGNAL_ERROR, strerror(errno));
        if (event != SIGCHLD && (saved[i].sa_handler == SIG_IGN ||
            options->dry_run || options->print || options->question))
            continue;
        sigaddset(&watched, event);
        if (sigaction(event, &action, NULL))
            fatal(MSG_SIGNAL_ERROR, strerror(errno));
    }
}

static void restore_events(void)
{
    for (size_t i = 0; i < countof(events); ++i)
        if (sigismember(&watched, events[i]) && sigaction(events[i], &saved[i], NULL))
            fatal(MSG_SIGNAL_ERROR, strerror(errno));
}

static void remove_changed(const struct make *make, const struct plan *plan)
{
    const struct target *target = plan->recipe.target;
    if (target->phony || target->precious || make->all_precious || S_ISDIR(plan->before.mode))
        return;
    struct file_stamp now = file_stamp(target->name);
    if (!now.exists || S_ISDIR(now.mode))
        return;
    if (plan->before.exists && now.modified.tv_sec == plan->before.modified.tv_sec &&
        now.modified.tv_nsec == plan->before.modified.tv_nsec)
        return;
    if (remove_target(target->name))
        diagnose(MSG_REMOVED, target->name);
}

[[noreturn]] static void interrupt_build(struct schedule *schedule, pid_t reaped)
{
    int event = interrupted;
    for (struct plan *p = schedule->running; p; p = p->next_running) {
        if (p->pid > 0 && p->pid != reaped)
            kill(p->pid, event);
        release_slot(schedule);
    }
    for (struct plan *p = schedule->running; p; p = p->next_running)
        remove_changed(schedule->make, p);
    struct sigaction action = { .sa_handler = SIG_DFL };
    sigemptyset(&action.sa_mask);
    sigaction(event, &action, NULL);
    raise(event);
    _Exit(2);
}

static pid_t wait_for_child(struct schedule *schedule, int *status)
{
    sigset_t original;
    if (sigprocmask(SIG_BLOCK, &watched, &original))
        fatal(MSG_SIGNAL_ERROR, strerror(errno));
    sigset_t waiting = original;
    sigdelset(&waiting, SIGCHLD);
    pid_t pid = 0;
    while (!interrupted) {
        pid = waitpid(-1, status, WNOHANG);
        if (pid > 0)
            break;
        if (pid < 0 && errno != EINTR)
            fatal(MSG_SHELL_ERROR, strerror(errno));
        sigsuspend(&waiting);
    }
    if (sigprocmask(SIG_SETMASK, &original, NULL))
        fatal(MSG_SIGNAL_ERROR, strerror(errno));
    if (interrupted)
        interrupt_build(schedule, pid);
    return pid;
}

static void wait_one(struct schedule *schedule)
{
    int status;
    pid_t pid = wait_for_child(schedule, &status);
    struct plan **link = &schedule->running;
    while (*link && (*link)->pid != pid)
        link = &(*link)->next_running;
    if (!*link)
        return;
    struct plan *plan = *link;
    if (interrupted)
        interrupt_build(schedule, pid);
    bool ok = command_succeeded(&plan->recipe, status);
    if (ok && !stopped(schedule)) {
        plan->pid = next_command(schedule->make, &plan->recipe);
        if (plan->pid > 0)
            return;
        ok = plan->pid == 0;
    }
    if (interrupted)
        interrupt_build(schedule, pid);
    *link = plan->next_running;
    release_slot(schedule);
    complete(schedule, plan->recipe.target, ok);
}

static void start_recipe(struct schedule *schedule, struct plan *plan)
{
    struct make *make = schedule->make;
    struct target *target = plan->recipe.target;
    ++schedule->active;
    if (interrupted) {
        release_slot(schedule);
        interrupt_build(schedule, 0);
    }
    plan->pid = next_command(make, &plan->recipe);
    if (plan->pid <= 0) {
        if (interrupted) {
            remove_changed(make, plan);
            release_slot(schedule);
            interrupt_build(schedule, 0);
        }
        release_slot(schedule);
        complete(schedule, target, plan->pid == 0);
        return;
    }
    target->visit = RUNNING;
    plan->next_running = schedule->running;
    schedule->running = plan;
    if (make->serial && make->options.jobs > 1)
        trace(plan->recipe.indent + 1, TRACE_SERIAL, target->name);
    if (make->serial || make->options.jobs == 1) {
        while (schedule->active)
            wait_one(schedule);
    }
}

static wchar_t *explicit_stem(const struct make *make, const wchar_t *name)
{
    const wchar_t *suffix = wcsrchr(name, L'.');
    if (!suffix || !contains_word(&make->suffixes, suffix))
        return NULL;
    return copy_text(name, (size_t)(suffix - name));
}

static void trace_comparison(unsigned indent, const wchar_t *name, struct file_stamp current,
                             const struct target *child, struct file_stamp time)
{
    trace_stamp(indent, child->name, time);
    enum message reason;
    if (child->phony)
        reason = TRACE_PHONY_DEP;
    else if (child->simulated)
        reason = TRACE_SIMULATED_DEP;
    else if (!time.exists)
        reason = TRACE_MISSING_DEP;
    else if (!current.exists)
        return;
    else if (later(time.modified, current.modified))
        reason = TRACE_NEWER;
    else if (later(current.modified, time.modified))
        reason = TRACE_OLDER;
    else
        reason = TRACE_EQUAL;
    trace(indent, reason, child->name, name);
}

static void prepare_recipe(struct schedule *schedule, struct plan *plan)
{
    struct make *make = schedule->make;
    struct target *target = plan->recipe.target;
    /* A prerequisite's recipe may also have created or modified this target. */
    unsigned indent = plan->recipe.indent + 1;
    struct file_stamp current = file_stamp(target->name);
    /* A blocked recipe can be checked again after another job changes
       the files. Report changed decisions without repeating the wait. */
    bool explain = make->options.debug && (!plan->waiting_for_slot ||
        current.exists != plan->before.exists ||
        current.modified.tv_sec != plan->before.modified.tv_sec ||
        current.modified.tv_nsec != plan->before.modified.tv_nsec);
    if (explain)
        trace_stamp(indent, target->name, current);
    struct automatic *vars = &plan->recipe.vars;
    bool outdated = !current.exists || target->phony;
    for (size_t i = 0; i < vars->count; ++i) {
        struct prerequisite *dep = &vars->prerequisites[i];
        const wchar_t *name = dep->name;
        const struct target *child = lookup_target(make, name);
        struct file_stamp time = file_stamp(name);
        bool newer = !current.exists || !time.exists || child->phony || child->simulated ||
                     later(time.modified, current.modified);
        if (explain || (make->options.debug && newer != dep->newer))
            trace_comparison(indent, target->name, current, child, time);
        dep->newer = newer;
        outdated |= newer;
    }
    if (explain && outdated)
        trace(indent, target->phony ? TRACE_OUTDATED_PHONY :
              !current.exists ? TRACE_OUTDATED_MISSING : TRACE_OUTDATED_NEWER, target->name);
    bool touch_empty = make->options.touch && !target->phony && !vars->count;
    if (!outdated || (!plan->recipe.rule && !touch_empty)) {
        trace(plan->recipe.indent, outdated ? TRACE_NO_COMMANDS : TRACE_CURRENT, target->name);
        make->out_of_date |= outdated;
        complete(schedule, target, true);
    } else if (schedule->active && !take_token(make->pool)) {
        if (!plan->waiting_for_slot)
            trace(indent, TRACE_WAIT_JOB, target->name);
        plan->before = current;
        plan->waiting_for_slot = true;
        target->visit = WAITING;
    } else {
        make->out_of_date = true;
        plan->before = current;
        start_recipe(schedule, plan);
    }
}

static void set_automatic(const struct make *make, struct plan *plan)
{
    const struct target *target = plan->recipe.target;
    const struct rule *recipe = plan->recipe.rule;
    struct automatic *vars = &plan->recipe.vars;
    vars->target = plan->archive ? plan->archive : target->name;
    vars->member = plan->member;
    if (recipe && recipe->type == RULE_DEFAULT) {
        vars->implicit = target->name;
    } else if (plan->inferred.rule) {
        vars->stem = plan->inferred.stem;
    } else {
        plan->explicit_stem = explicit_stem(make, plan->member ? plan->member : target->name);
        vars->stem = plan->explicit_stem;
    }

    if (!plan->count)
        return;
    vars->prerequisites = calloc(plan->count, sizeof *vars->prerequisites);
    if (!vars->prerequisites)
        fatal(MSG_MEMORY);

    /* Each decoded name has one target. Mark its first occurrence for $^
       and clear all marks before descending into any prerequisite. */
    for (size_t i = 0; i < plan->count; ++i) {
        const struct dependency *dep = &plan->deps[i];
        struct target *child = dep->target;
        if (!child)
            continue;
        if (!vars->implicit && (!plan->inferred.rule || dep->rule == plan->inferred.rule))
            vars->implicit = child->name;
        vars->prerequisites[vars->count++] = (struct prerequisite){
            .name = child->name, .first = !child->listed
        };
        child->listed = true;
    }
    for (size_t i = 0; i < plan->count; ++i)
        if (plan->deps[i].target)
            plan->deps[i].target->listed = false;
}

static void new_plan(struct schedule *schedule, struct target *target, unsigned depth,
                     unsigned indent)
{
    struct make *make = schedule->make;
    struct plan *plan = calloc(1, sizeof *plan);
    if (!plan)
        fatal(MSG_MEMORY);
    plan->depth = depth;
    plan->recipe.target = target;
    plan->recipe.indent = indent;
    trace(indent, TRACE_VISIT, target->name);
    plan->next = schedule->plans;
    schedule->plans = plan;
    target->plan = plan;
    split_archive(plan, target->name);
    const struct rule *recipe = target->recipe;
    if (target->phony)
        trace(indent + 1, TRACE_PHONY, target->name);
    if (!recipe && !target->phony && target->type == RULE_TARGET) {
        struct file_stamp before = probe_file(target->name, indent + 1);
        plan->inferred = find_inference(make, target, depth, indent + 1, before);
        recipe = plan->inferred.rule;
        if (!recipe && !target->rules && !before.exists) {
            const struct target *fallback = lookup_target(make, L".DEFAULT");
            if (fallback)
                recipe = fallback->recipe;
        }
    }
    if (recipe && make->options.debug) {
        enum message choice = TRACE_EXPLICIT;
        if (recipe->type == RULE_DEFAULT)
            choice = TRACE_FALLBACK;
        else if (recipe->type == RULE_SCCS_GET)
            choice = TRACE_GET;
        else if (recipe->type == RULE_INFERENCE)
            choice = recipe->target.slot == SIZE_MAX ? TRACE_SUFFIX : TRACE_META;
        trace_rule(indent + 1, choice, recipe, target->name);
    }
    plan->recipe.rule = recipe;
    gather_dependencies(make, plan);
    set_automatic(make, plan);
}

/* Return to this node after running children finish. Only VISITING marks the
   current recursion stack, so two branches can wait on one shared prerequisite. */
static enum visit advance(struct schedule *schedule, struct target *target,
                          unsigned depth, unsigned indent, bool optional)
{
    switch (target->visit) {
    case FINISHED: case RUNNING: case FAILED:
        return target->visit;
    case VISITING:
        trace(indent, TRACE_CYCLE, target->name);
        diagnose(MSG_TARGET_CYCLE, target->name);
        schedule->failed = true;
        return FAILED;
    case WAITING:
        if (target->plan->last_scan == schedule->scan)
            return WAITING;
        break;
    case UNSEEN:
        new_plan(schedule, target, depth, indent);
        break;
    }
    struct make *make = schedule->make;
    struct plan *plan = target->plan;
    /* A shared target may be resumed through a different parent. */
    indent = plan->recipe.indent + 1;
    target->visit = VISITING;
    plan->last_scan = schedule->scan;
    bool waiting = false;
    const wchar_t *failed = NULL;
    /* A .WAIT only constrains the remainder of its own declaration. */
    const struct rule *group = NULL;
    bool pending = false, blocked = false;
    for (size_t i = 0; i < plan->count && !stopped(schedule); ++i) {
        struct dependency *dep = &plan->deps[i];
        if (dep->rule != group) {
            group = dep->rule;
            blocked = pending = false;
        }
        struct target *child = dep->target;
        if (!child) {
            blocked = pending;
            if (make->options.debug && blocked != dep->reported) {
                trace(indent, blocked ? TRACE_BARRIER : TRACE_RESUME, target->name);
                dep->reported = blocked;
            }
            continue;
        }
        if (blocked)
            continue;
        if (schedule->active >= make->options.jobs) {
            if (plan->blocked_at != i + 1)
                trace(indent, TRACE_JOB_LIMIT, target->name);
            plan->blocked_at = i + 1;
            waiting = true;
            break;
        }
        unsigned child_depth = dep->rule == plan->inferred.rule ? plan->depth + 1 : 0;
        bool first = make->options.debug && !dep->reported;
        if (first && child->visit == FINISHED)
            trace(indent, TRACE_REUSE, child->name, target->name);
        if (first && (child->visit == RUNNING || child->visit == WAITING))
            trace(indent, TRACE_SHARED, target->name, child->name);
        enum visit state = advance(schedule, child, child_depth, indent, false);
        if (first) {
            if (state == WAITING || state == RUNNING)
                trace(indent, TRACE_WAIT_DEP, target->name, child->name);
            dep->reported = true;
        }
        pending |= state != FINISHED;
        if (state == FAILED && !failed)
            failed = child->name;
        waiting |= state == WAITING || state == RUNNING;
    }
    if (waiting && !stopped(schedule)) {
        target->visit = WAITING;
    } else if (failed || stopped(schedule)) {
        if (failed)
            trace(indent, TRACE_DEP_FAILED, target->name, failed);
        complete(schedule, target, false);
    } else if (!target->rules && !target->phony && !plan->recipe.rule &&
               !file_stamp(target->name).exists) {
        if (optional) {
            trace(indent, TRACE_DEFER, target->name);
            target->visit = UNSEEN;
            return FINISHED;
        }
        if (plan->inferred.limited)
            diagnose(MSG_INFERENCE_LIMIT, target->name, INFERENCE_LIMIT);
        else if (plan->inferred.cycle)
            diagnose(MSG_TARGET_CYCLE, target->name);
        else
            diagnose(MSG_NO_RULE, target->name);
        complete(schedule, target, false);
    } else {
        prepare_recipe(schedule, plan);
    }
    return target->visit;
}

static void free_plans(struct schedule *schedule)
{
    while (schedule->plans) {
        struct plan *plan = schedule->plans;
        schedule->plans = plan->next;
        plan->recipe.target->plan = NULL;
        free_inference(&plan->inferred);
        free(plan->deps);
        free(plan->explicit_stem);
        free(plan->archive);
        free(plan->member);
        free(plan->recipe.vars.prerequisites);
        free(plan);
    }
}

static bool build(struct make *make, struct target *const targets[], size_t count, bool optional)
{
    struct schedule schedule = { .make = make };
    size_t blocked = count;
    watch_events(&make->options);
    do {
        ++schedule.scan;
        for (size_t i = 0; i < count && !stopped(&schedule); ++i) {
            if (schedule.active >= make->options.jobs) {
                if (blocked != i)
                    trace(0, TRACE_JOB_LIMIT, targets[i]->name);
                blocked = i;
                break;
            }
            if (advance(&schedule, targets[i], 0, 0, optional) == FAILED)
                schedule.failed = true;
        }
        if (!schedule.active)
            break;
        wait_one(&schedule);
    } while (!stopped(&schedule));
    while (schedule.active)
        wait_one(&schedule);
    restore_events();
    if (interrupted)
        interrupt_build(&schedule, 0);
    free_plans(&schedule);
    return !schedule.failed;
}

bool update_goals(struct make *make, const struct words *goals)
{
    if (!goals->count) {
        if (!make->default_goal)
            fatal(MSG_NO_TARGET);
        trace(0, TRACE_DEFAULT_GOAL, make->default_goal->name);
        return update_target(make, make->default_goal);
    }
    struct target **targets = calloc(goals->count, sizeof *targets);
    if (!targets)
        fatal(MSG_MEMORY);
    for (size_t i = 0; i < goals->count; ++i) {
        trace(0, TRACE_GOAL, goals->items[i]);
        targets[i] = get_target(make, goals->items[i]);
    }
    bool ok = build(make, targets, goals->count, false);
    free(targets);
    return ok;
}

bool update_target(struct make *make, struct target *target)
{
    return build(make, &target, 1, false);
}

bool update_include(struct make *make, struct target *target)
{
    return build(make, &target, 1, true);
}
