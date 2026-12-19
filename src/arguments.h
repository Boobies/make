#ifndef MAKE_ARGUMENTS_H
#define MAKE_ARGUMENTS_H

#include "make.h"

struct invocation {
    struct options options;
    struct words command;
    struct words files;
    struct words goals;
    struct words definitions;
    struct words inherited;
    bool keep_option;
    bool jobs_option;
    bool jobs_from_argv;
    bool propagate;
};

void parse_arguments(struct invocation *args, int argc, char **argv);
void initial_macros(struct make *make, const struct invocation *args, const char *program,
                    const struct words *environment);
void free_arguments(struct invocation *args);

#endif
