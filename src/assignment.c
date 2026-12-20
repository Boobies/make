#include "assignment.h"
#include "macro.h"
#include "message.h"

#include <stdlib.h>
#include <wctype.h>

/* At a possible operator, advance past a match. Leave the cursor on a miss. */
static enum assignment_kind assignment_operator(wchar_t **cursor)
{
    static const struct {
        const wchar_t *token;
        enum assignment_kind kind;
    } operators[] = {
        { L"=", ASSIGN_DELAYED },
        { L"::=", ASSIGN_IMMEDIATE },
        { L":::=", ASSIGN_IMMEDIATE_ESCAPED },
        { L"!=", ASSIGN_SHELL },
        { L"?=", ASSIGN_CONDITIONAL },
        { L"+=", ASSIGN_APPEND }
    };

    for (size_t i = 0; i < sizeof operators / sizeof operators[0]; ++i) {
        size_t length = wcslen(operators[i].token);
        if (wcsncmp(*cursor, operators[i].token, length) == 0) {
            *cursor += length;
            return operators[i].kind;
        }
    }
    return ASSIGN_NONE;
}

static wchar_t *find_assignment(wchar_t *line, enum assignment_kind *kind, wchar_t **value)
{
    wchar_t *p = line;
    for (;;) {
        p += macro_span(p, L":+=?!#;");
        if (!*p || *p == L'#' || *p == L';')
            return NULL;
        *value = p;
        *kind = assignment_operator(value);
        if (*kind != ASSIGN_NONE)
            return p;
        if (*p == L':')
            return NULL;
        ++p;
    }
}

bool read_definition(struct macros *macros, wchar_t *line, enum origin origin)
{
    enum assignment_kind kind;
    wchar_t *value;
    wchar_t *end = find_assignment(line, &kind, &value);
    if (!end)
        return false;
    if (origin != ORIGIN_MAKEFILE && kind != ASSIGN_DELAYED && kind != ASSIGN_IMMEDIATE &&
        kind != ASSIGN_IMMEDIATE_ESCAPED)
        fatal(MSG_BAD_DEFINITION, line);

    /* Determine whether this is an assignment before touching continuations.
       A rule on the same input path may have an inline shell command. */
    wchar_t *raw = copy_text(line, (size_t)(end - line));
    if (origin == ORIGIN_MAKEFILE) {
        fold_continuations(raw);
        fold_continuations(value);
    }
    end = raw + wcslen(raw);
    while (end > raw && iswblank((wint_t)end[-1]))
        *--end = L'\0';
    struct expansion context = {0};
    wchar_t *name = expand(macros, skip_blanks(raw), &context);
    free(raw);
    if (!valid_name(name, NAME_MACRO))
        fatal(MSG_BAD_DEFINITION, line);
    define_macro(macros, name, skip_blanks(value), kind, origin);
    free(name);
    return true;
}
