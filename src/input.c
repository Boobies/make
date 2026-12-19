#include "input.h"
#include "make.h"
#include "message.h"

#include <errno.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct contents read_contents(FILE *file, const char *path)
{
    struct contents contents = {0};
    size_t capacity = 0;
    char chunk[8192];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, file))) {
        size_t end;
        if (ckd_add(&end, contents.size, n))
            fatal(MSG_MEMORY);
        contents.bytes = grow_array(contents.bytes, &capacity, end, 1);
        memcpy(contents.bytes + contents.size, chunk, n);
        contents.size = end;
    }
    if (ferror(file))
        fatal(MSG_PATH_ERROR, path, strerror(errno));
    return contents;
}

static struct contents copy_contents(struct contents source)
{
    struct contents copy = { .size = source.size };
    if (source.size) {
        copy.bytes = malloc(source.size);
        if (!copy.bytes)
            fatal(MSG_MEMORY);
        memcpy(copy.bytes, source.bytes, source.size);
    }
    return copy;
}

int read_source(struct replay_files *replay, const char *path, bool standard_input,
                unsigned depth, struct contents *contents)
{
    constexpr unsigned max_depth = 16;
    struct stat identity;
    if (standard_input) {
        if (fstat(fileno(stdin), &identity))
            return errno;
    } else if (stat(path, &identity)) {
        return errno;
    }
    /* Missing paths still participate in delayed remaking. For an existing
       file, enforce the nesting limit before opening even a blocking FIFO. */
    if (depth > max_depth)
        fatal(MSG_INCLUDE_DEPTH, path, max_depth);
    if (standard_input || !S_ISREG(identity.st_mode)) {
        for (size_t i = 0; i < replay->count; ++i) {
            const struct replay_file *saved = &replay->files[i];
            if (saved->standard_input == standard_input &&
                saved->identity.st_dev == identity.st_dev &&
                saved->identity.st_ino == identity.st_ino) {
                *contents = copy_contents(saved->contents);
                return 0;
            }
        }
    }
    FILE *file = standard_input ? stdin : fopen(path, "r");
    if (!file)
        return errno;
    if (fstat(fileno(file), &identity))
        fatal(MSG_PATH_ERROR, path, strerror(errno));
    *contents = read_contents(file, path);
    if (!standard_input && fclose(file))
        fatal(MSG_PATH_ERROR, path, strerror(errno));
    if (standard_input || !S_ISREG(identity.st_mode)) {
        replay->files = grow_array(replay->files, &replay->capacity, replay->count + 1,
                                   sizeof *replay->files);
        replay->files[replay->count++] = (struct replay_file){
            identity, *contents, standard_input
        };
        *contents = copy_contents(*contents);
    }
    return 0;
}

static void free_entries(struct inclusion *entries, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        free(entries[i].name);
        free(entries[i].contents.bytes);
    }
    free(entries);
}

void free_replay(struct replay_files *replay)
{
    for (size_t i = 0; i < replay->count; ++i)
        free(replay->files[i].contents.bytes);
    free(replay->files);
    while (replay->passes) {
        struct include_pass *pass = replay->passes;
        replay->passes = pass->previous;
        free_entries(pass->entries, pass->count);
        free(pass);
    }
}

static bool same_contents(struct contents a, struct contents b)
{
    return a.size == b.size && (!a.size || memcmp(a.bytes, b.bytes, a.size) == 0);
}

static bool same_pass(const struct make *make, const struct include_pass *pass)
{
    if (make->include_count != pass->count)
        return false;
    for (size_t i = 0; i < pass->count; ++i) {
        const struct inclusion *a = &make->includes[i];
        const struct inclusion *b = &pass->entries[i];
        if (wcscmp(a->name, b->name) || a->error != b->error ||
            a->optional != b->optional || !same_contents(a->contents, b->contents))
            return false;
    }
    return true;
}

/* Remember only parses that required a restart. A stable parse may legitimately
   reproduce an earlier state after its recipes have finished converging. */
static enum include_result restart(struct make *make)
{
    constexpr unsigned max_restarts = 16;
    unsigned restarts = 0;
    struct replay_files *replay = make->replay;
    for (struct include_pass *pass = replay->passes; pass; pass = pass->previous) {
        if (same_pass(make, pass)) {
            trace(0, TRACE_REPEATED);
            diagnose(MSG_INCLUDE_LOOP);
            return INCLUDES_FAILED;
        }
        ++restarts;
    }
    if (restarts >= max_restarts) {
        trace(0, TRACE_RESTART_LIMIT, max_restarts);
        diagnose(MSG_RESTART_LIMIT, max_restarts);
        return INCLUDES_FAILED;
    }
    struct include_pass *pass = malloc(sizeof *pass);
    if (!pass)
        fatal(MSG_MEMORY);
    *pass = (struct include_pass){ make->includes, make->include_count, replay->passes };
    replay->passes = pass;
    make->includes = NULL;
    make->include_count = make->include_capacity = 0;
    trace(0, TRACE_RESTART, restarts + 1);
    return INCLUDES_CHANGED;
}

enum include_result remake_includes(struct make *make)
{
    bool changed = false;
    bool ok = true;
    make->remaking_include = true;
    for (size_t i = 0; i < make->include_count; ++i) {
        struct target *target = get_target(make, make->includes[i].name);
        trace(0, TRACE_REMAKE, target->name);
        if (!update_include(make, target)) {
            ok = false;
            if (!make->options.keep_going)
                break;
        }
    }
    make->remaking_include = false;
    if (!ok)
        return INCLUDES_FAILED;

    /* Recheck only after all remakes. One include's recipe can produce another. */
    for (size_t i = 0; i < make->include_count; ++i) {
        struct inclusion *entry = &make->includes[i];
        char *path = to_locale(entry->name);
        struct contents now = {0};
        int error = read_source(make->replay, path, false, 0, &now);
        bool different = error ? !entry->error :
            entry->error || !same_contents(now, entry->contents);
        if (error && entry->error)
            entry->error = error;
        changed |= different;
        trace(0, different ? TRACE_CHANGED : TRACE_UNCHANGED, entry->name);
        free(now.bytes);
        free(path);
    }
    if (changed)
        return restart(make);
    for (size_t i = 0; i < make->include_count; ++i) {
        const struct inclusion *entry = &make->includes[i];
        if (entry->error && entry->optional)
            trace(0, TRACE_SKIP_INCLUDE, entry->name);
        if (entry->error && !entry->optional) {
            char *path = to_locale(entry->name);
            diagnose(MSG_PATH_ERROR, path, strerror(entry->error));
            free(path);
            ok = false;
        }
    }
    return ok ? INCLUDES_READY : INCLUDES_FAILED;
}

void free_includes(struct make *make)
{
    free_entries(make->includes, make->include_count);
}
