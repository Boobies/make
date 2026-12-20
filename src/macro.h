#ifndef MAKE_MACRO_H
#define MAKE_MACRO_H

#include "assignment.h"
#include "text.h"

struct macro {
    wchar_t *name;
    wchar_t *value;
    enum origin origin;
    bool immediate;
    bool inherited;
    bool expanding;
};

struct macros {
    struct macro *items;
    size_t count;
    size_t capacity;
    /* An export can precede the definition of its macro. */
    struct words exports;
};

/* Names are borrowed from the targets and build plan. */
struct prerequisite {
    const wchar_t *name;
    bool first, newer;
};

struct automatic {
    const wchar_t *target, *member, *implicit, *stem;
    struct prerequisite *prerequisites;
    size_t count;
};

struct expansion {
    const struct automatic *automatic;
    bool preserve_dollars;
    bool used_make;
};

struct macro *find_macro(struct macros *macros, const wchar_t *name);
void define_macro(struct macros *macros, const wchar_t *name, const wchar_t *value,
                  enum assignment_kind kind, enum origin origin);
wchar_t *macro_definition(const struct macro *macro, bool spaced);
wchar_t *expand(struct macros *macros, const wchar_t *text, struct expansion *context);
/* Count characters before a delimiter outside macro references. */
size_t macro_span(const wchar_t *text, const wchar_t *delimiters);
void refresh_environment(struct macros *macros, struct expansion *context);
void set_environment(const wchar_t *name, const wchar_t *value);

/* Restore the explicit exports after starting each command. */
struct saved_variable;
struct saved_variable *command_environment(struct macros *macros, struct expansion *context);
void restore_exports(struct saved_variable *saved);

void free_macros(struct macros *macros);

#endif
