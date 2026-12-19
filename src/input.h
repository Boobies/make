#ifndef MAKE_INPUT_H
#define MAKE_INPUT_H

#include <stdio.h>
#include <sys/stat.h>
#include <wchar.h>

struct contents {
    char *bytes;
    size_t size;
};

struct replay_file {
    struct stat identity;
    struct contents contents;
    bool standard_input;
};

struct include_pass {
    struct inclusion *entries;
    size_t count;
    struct include_pass *previous;
};

struct replay_files {
    struct replay_file *files;
    struct include_pass *passes;
    size_t count, capacity;
};

struct inclusion {
    wchar_t *name;
    struct contents contents;
    int error;
    bool optional;
};

struct make;

int read_source(struct replay_files *replay, const char *path, bool standard_input,
                unsigned depth, struct contents *contents);
void free_replay(struct replay_files *replay);
enum include_result { INCLUDES_READY, INCLUDES_CHANGED, INCLUDES_FAILED };
enum include_result remake_includes(struct make *make);
void free_includes(struct make *make);

#endif
