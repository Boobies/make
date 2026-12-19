#ifndef MAKE_ASSIGNMENT_H
#define MAKE_ASSIGNMENT_H

#include <wchar.h>

enum assignment_kind {
    ASSIGN_NONE,
    ASSIGN_DELAYED,
    ASSIGN_IMMEDIATE,
    ASSIGN_IMMEDIATE_ESCAPED,
    ASSIGN_SHELL,
    ASSIGN_CONDITIONAL,
    ASSIGN_APPEND,
    /* An already evaluated value supplied by make itself. */
    ASSIGN_LITERAL
};

enum origin {
    ORIGIN_BUILTIN,
    ORIGIN_ENVIRONMENT,
    ORIGIN_MAKEFILE,
    ORIGIN_ENV_OVERRIDE,
    ORIGIN_MAKEFLAGS,
    ORIGIN_COMMAND_LINE
};

struct macros;

/* Return false for a non-assignment. Only makefile definitions have
   escaped newlines folded in place. */
bool read_definition(struct macros *macros, wchar_t *line, enum origin origin);

#endif
