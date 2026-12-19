#include "make.h"
#include "file.h"
#include "message.h"

#include <pwd.h>
#include <stdlib.h>
#include <sys/stat.h>

static void directory(struct buffer *path, const wchar_t *dir)
{
    append_string(path, dir);
    if (path->length && path->data[path->length - 1] != L'/')
        append_char(path, L'/');
}

static wchar_t *project_directory(unsigned indent)
{
    const char *project = getenv("PROJECTDIR");
    if (!project || !*project)
        return NULL;
    if (*project != '/') {
        struct passwd *user = getpwnam(project);
        if (user) {
            wchar_t *home_dir = from_locale(user->pw_dir);
            static const wchar_t *const names[] = { L"src", L"source" };
            for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i) {
                struct buffer candidate = {0};
                directory(&candidate, home_dir);
                append_string(&candidate, names[i]);
                struct file_stamp stamp = pathname_stamp(candidate.data);
                trace_stamp(indent, candidate.data, stamp);
                if (S_ISDIR(stamp.mode)) {
                    free(home_dir);
                    return take_text(&candidate);
                }
                free(candidate.data);
            }
            free(home_dir);
        }
    }
    return from_locale(project);
}

static wchar_t *history_name(const wchar_t *name, const wchar_t *project, const wchar_t *insert)
{
    const wchar_t *base = wcsrchr(name, L'/');
    base = base ? base + 1 : name;
    struct buffer candidate = {0};
    if (project)
        directory(&candidate, project);
    append_text(&candidate, name, (size_t)(base - name));
    append_string(&candidate, insert);
    append_string(&candidate, base);
    return take_text(&candidate);
}

wchar_t *sccs_history(const wchar_t *name, unsigned indent)
{
    trace(indent, TRACE_SCCS, name);
    wchar_t *history = history_name(name, NULL, L"s.");
    if (probe_file(history, indent + 1).exists)
        return history;
    free(history);

    wchar_t *project = project_directory(indent + 1);
    history = history_name(name, project, L"SCCS/s.");
    free(project);
    if (probe_file(history, indent + 1).exists)
        return history;
    free(history);
    return NULL;
}
