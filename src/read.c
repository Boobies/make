#include "make.h"
#include "message.h"

#include <errno.h>
#include <glob.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wctype.h>

struct parser {
    struct make *make;
    size_t first_rule;
    char *rule_path;
    size_t rule_line;
};

struct input {
    const char *path;
    size_t number, first;
    unsigned depth;
    char *bytes;
    size_t capacity;
};

/* Match the literal keyword in column one, before macro expansion. */
static bool starts_directive(const wchar_t *line, const wchar_t *keyword)
{
    size_t length = wcslen(keyword);
    return !wcsncmp(line, keyword, length) && iswblank((wint_t)line[length]);
}

static bool is_include(const wchar_t *line)
{
    return starts_directive(line + (*line == L'-'), L"include");
}

/* Leave escaped newlines intact until we know whether this is a command. */
static wchar_t *read_line(FILE *file, struct input *input)
{
    struct buffer result = {0};
    ssize_t n;
    while ((n = getline(&input->bytes, &input->capacity, file)) >= 0) {
        char *bytes = input->bytes;
        ++input->number;
        bool continued = n >= 2 && bytes[n - 1] == '\n' && bytes[n - 2] == '\\';
        if (!continued && n && bytes[n - 1] == '\n')
            bytes[--n] = '\0';
        if (memchr(bytes, '\0', (size_t)n))
            fatal(MSG_ENCODING);
        wchar_t *line = from_locale(bytes);
        if (is_include(line) && (continued || result.length))
            fatal(MSG_INCLUDE_PATH, line);
        if (!continued && !result.length)
            return line;
        append_string(&result, line);
        free(line);
        if (!continued)
            break;
    }
    if (n < 0 && !feof(file))
        fatal(MSG_PATH_ERROR, input->path, strerror(errno));
    if (n < 0 && !result.data)
        return NULL;
    if (n < 0 && input->depth)
        fatal(MSG_INCLUDE_PATH, result.data);
    return take_text(&result);
}

/* Stop before a possible comment so even a nested macro reference
   cannot consume the # or scan the rest of the comment. */
static wchar_t *cut_comment(wchar_t *line)
{
    wchar_t *hash = wcschr(line, L'#');
    if (hash)
        *hash = L'\0';
    return hash;
}

static void finish_rule(struct parser *parser)
{
    struct make *make = parser->make;
    if (!parser->rule_path)
        return;
    for (size_t i = parser->first_rule; i < make->rule_count; ++i) {
        const struct rule *rule = make->rules[i];
        if (rule && rule->type == RULE_INFERENCE && !rule->commands.count) {
            message_location(parser->rule_path, parser->rule_line);
            fatal(MSG_MISSING_RECIPE, rule->target.text);
        }
    }
    free(parser->rule_path);
    parser->rule_path = NULL;
}

static void command(struct parser *parser, const wchar_t *text, bool inline_command)
{
    struct make *make = parser->make;
    if (!parser->rule_path)
        fatal(MSG_STRAY_COMMAND);
    for (size_t i = parser->first_rule; i < make->rule_count; ++i) {
        struct rule *rule = make->rules[i];
        if (!rule)
            continue;
        /* Once a recipe starts, even a blank tabbed line can be data
           in a .ONESHELL here-document. Grouping may be declared later. */
        if (!rule->commands.count && !inline_command && !*skip_blanks(text))
            continue;
        if (!rule->commands.count && rule->target.slot == SIZE_MAX) {
            struct target *target = lookup_target(make, rule->target.text);
            switch (rule->type) {
            case RULE_TARGET:
                if (target->recipe)
                    fatal(MSG_DUPLICATE_COMMANDS, target->name);
                break;
            case RULE_INFERENCE:
            case RULE_DEFAULT:
            case RULE_SCCS_GET:
                break;
            default:
                fatal(MSG_SPECIAL_COMMAND, target->name);
            }
            target->recipe = rule;
        }
        add_word(&rule->commands, text);
    }
}

static bool suffix_name(const wchar_t *name)
{
    if (*name++ != L'.' || !*name || wcschr(name, L'.'))
        return false;
    size_t length = wcslen(name);
    wchar_t *plain = copy_text(name, length - (name[length - 1] == L'~'));
    bool valid = valid_name(plain, NAME_SUFFIX);
    free(plain);
    return valid;
}

static void check_target(const wchar_t *name)
{
    if (!valid_target(name))
        fatal(MSG_BAD_TARGET, name);
}

static void record_rule(struct parser *parser, struct pattern name,
                        const struct patterns *prerequisites)
{
    struct make *make = parser->make;
    bool meta = name.slot != SIZE_MAX;
    enum rule_type type = meta ? RULE_INFERENCE : rule_type(make, name.text);
    if (meta || type == RULE_TARGET)
        check_target(name.text);
    struct rule *rule = new_rule(make, name, prerequisites, parser->rule_path,
                                 parser->rule_line);
    rule->type = type;
    if (meta) {
        for (size_t i = 0; i < prerequisites->count; ++i)
            check_target(prerequisites->items[i].text);
        return;
    }
    struct target *target = lookup_target(make, name.text);
    target->type = type;
    /* Keep all declarations for targets first discovered during inference. */
    if (type == RULE_ONESHELL)
        make->oneshell = target->rules;
    if (type == RULE_TARGET && !make->default_goal)
        make->default_goal = target;
    if (type == RULE_DEFAULT || type == RULE_SCCS_GET || type == RULE_INFERENCE) {
        if (target->recipe) {
            trace_rule(0, TRACE_REPLACE, target->recipe, NULL);
            trace_rule(0, TRACE_REPLACEMENT, rule, NULL);
        }
        target->recipe = NULL;
    }
    switch (type) {
    case RULE_INFERENCE:
    case RULE_DEFAULT:
    case RULE_SCCS_GET:
    case RULE_NOTPARALLEL:
    case RULE_POSIX:
    case RULE_WAIT:
        if (prerequisites->count)
            fatal(MSG_SPECIAL_PREREQ, name.text);
        break;
    default:
        break;
    }
    if (!prerequisites->count) {
        switch (type) {
        case RULE_SUFFIXES:
            free_words(&make->suffixes);
            target->rules = rule;
            break;
        case RULE_IGNORE: make->options.ignore = true; break;
        case RULE_SILENT: make->options.silent = true; break;
        case RULE_PRECIOUS: make->all_precious = true; break;
        case RULE_NOTPARALLEL: make->serial = true; break;
        default: break;
        }
    }
    for (size_t i = 0; i < prerequisites->count; ++i) {
        const wchar_t *dep = prerequisites->items[i].text;
        if (type == RULE_SUFFIXES) {
            if (!suffix_name(dep))
                fatal(MSG_BAD_TARGET, dep);
            add_word(&make->suffixes, dep);
        } else {
            check_target(dep);
            if (type == RULE_ONESHELL)
                continue;
            struct target *prereq = get_target(make, dep);
            switch (type) {
            case RULE_PHONY: prereq->phony = true; break;
            case RULE_PRECIOUS: prereq->precious = true; break;
            case RULE_IGNORE: prereq->ignore = true; break;
            case RULE_SILENT: prereq->silent = true; break;
            default: break;
            }
        }
    }
}

/* Consume quotation once. The active percent's offset must be measured
   in the decoded name, even if a literal percent precedes it. */
static struct pattern parse_path(const wchar_t **cursor, bool keep_spelling)
{
    const wchar_t *start = *cursor;
    bool quoted = false, bad_archive = false;
    struct buffer name = {0};
    struct pattern word = { .slot = SIZE_MAX };
    while (**cursor && (quoted || !iswblank((wint_t)**cursor))) {
        wchar_t ch = path_character(cursor, &quoted);
        if (!ch)
            continue;
        if (ch == L'%' && !quoted && word.slot == SIZE_MAX)
            word.slot = name.length;
        /* Archive delimiters must be unquoted and ')' must end the word. */
        if ((quoted && (ch == L'(' || ch == L')')) ||
            (ch == L')' && **cursor && !iswblank((wint_t)**cursor)))
            bad_archive = true;
        append_char(&name, ch);
    }
    if (quoted)
        fatal(MSG_UNCLOSED_PATH);
    size_t length = (size_t)(*cursor - start);
    if (bad_archive)
        fatal(MSG_BAD_TARGET, copy_text(start, length));
    if (keep_spelling && name.length != length)
        word.spelling = copy_text(start, length);
    word.text = take_text(&name);
    return word;
}

static void parse_paths(struct patterns *paths, const wchar_t *text, bool keep_spelling)
{
    while (*(text = skip_blanks(text))) {
        struct pattern name = parse_path(&text, keep_spelling);
        paths->items = grow_array(paths->items, &paths->capacity, paths->count + 1,
                                  sizeof *paths->items);
        paths->items[paths->count++] = name;
    }
}

/* Expand up to each potential delimiter. Quotes supplied by macros affect
   pathname syntax. Only a rule can have an inline recipe. */
static wchar_t *expand_paths(struct make *make, wchar_t *line, const wchar_t **command)
{
    struct expansion context = {0};
    struct buffer header = {0};
    bool quoted = false;
    for (;;) {
        wchar_t *hash = cut_comment(line);
        size_t length = command ? macro_span(line, L";") : wcslen(line);
        /* A quoted pathname or an inline recipe can still use this #. */
        if (hash)
            *hash = L'#';
        wchar_t delimiter = line[length];
        line[length] = L'\0';
        fold_continuations(line);
        wchar_t *part = expand(&make->macros, line, &context);
        const wchar_t *p = part;
        while (*p)
            path_character(&p, &quoted);
        append_string(&header, part);
        free(part);
        if (!delimiter || !quoted) {
            if (command && delimiter == L';')
                *command = line + length + 1;
            return take_text(&header);
        }
        append_char(&header, delimiter);
        line += length + 1;
    }
}

static void parse_rule(struct parser *parser, wchar_t *line, const struct input *input)
{
    const wchar_t *inline_command = NULL;
    wchar_t *expanded = expand_paths(parser->make, line, &inline_command);
    wchar_t *colon = wcschr(expanded, L':');
    if (!colon)
        fatal(MSG_EXPECT_RULE, line);
    *colon++ = L'\0';
    struct patterns targets = {0}, prerequisites = {0};
    bool keep_spelling = parser->make->options.print || parser->make->options.debug;
    parse_paths(&targets, expanded, keep_spelling);
    if (!targets.count)
        fatal(MSG_EXPECT_RULE, line);
    bool meta = targets.items[0].slot != SIZE_MAX;
    for (size_t i = 1; i < targets.count; ++i)
        if ((targets.items[i].slot != SIZE_MAX) != meta)
            fatal(MSG_MIXED_TARGETS);
    parse_paths(&prerequisites, colon, keep_spelling);
    parser->first_rule = parser->make->rule_count;
    parser->rule_line = input->first;
    parser->rule_path = strdup(input->path);
    if (!parser->rule_path)
        fatal(MSG_MEMORY);
    for (size_t i = 0; i < targets.count; ++i)
        record_rule(parser, targets.items[i], &prerequisites);
    if (inline_command)
        command(parser, inline_command, true);
    free_patterns(&prerequisites);
    free_patterns(&targets);
    free(expanded);
}

static void read_snapshot(struct parser *parser, struct contents source, const char *path,
                          unsigned depth);

static void include_path(struct parser *parser, const wchar_t *name, bool optional,
                         const struct input *parent)
{
    if (wcschr(name, L'\n'))
        fatal(MSG_INCLUDE_PATH, name);
    /* Count active includes, even when a file re-enters itself. */
    unsigned depth = parent->depth + 1;
    struct make *make = parser->make;
    make->includes = grow_array(make->includes, &make->include_capacity, make->include_count + 1,
                                sizeof *make->includes);
    struct inclusion *entry = &make->includes[make->include_count++];
    *entry = (struct inclusion){ .name = copy_text(name, wcslen(name)), .optional = optional };
    char *path = to_locale(name);
    trace(depth, optional ? TRACE_OPTIONAL : TRACE_INCLUDE, name, parent->path, parent->first);
    entry->error = read_source(make->replay, path, false, depth, &entry->contents);
    if (entry->error && make->options.debug)
        trace(depth, TRACE_MISSING_INCLUDE, name, strerror(entry->error));
    if (!entry->error && entry->contents.size) {
        read_snapshot(parser, entry->contents, path, depth);
        message_location(parent->path, parent->number);
    }
    free(path);
}

static void include_field(struct parser *parser, const wchar_t *name, const wchar_t *pattern,
                          bool optional, const struct input *input)
{
    trace(input->depth, TRACE_INCLUDE_FIELD, name, input->path, input->first);
    char *bytes = to_locale(pattern);
    glob_t matches = {0};
    int error = glob(bytes, 0, NULL, &matches);
    free(bytes);
    if (error == GLOB_NOSPACE)
        fatal(MSG_MEMORY);
    if (error == GLOB_NOMATCH) {
        /* A rule may create this file. Keep the decoded pathname, without
           the backslashes that were added solely for glob(). */
        include_path(parser, name, optional, input);
    } else if (error) {
        fatal(MSG_INCLUDE_PATH, name);
    } else {
        for (size_t i = 0; i < matches.gl_pathc; ++i) {
            wchar_t *path = from_locale(matches.gl_pathv[i]);
            include_path(parser, path, optional, input);
            free(path);
        }
    }
    globfree(&matches);
}

static void include_files(struct parser *parser, wchar_t *line, const struct input *input)
{
    bool optional = *line == L'-';
    wchar_t *names = line + 7 + optional;
    /* POSIX tests for double quotes before macro expansion. With none,
       even quotes produced by expansion are ordinary filename data. */
    const wchar_t *first = wcspbrk(names, L"\"#");
    bool quotation = first && *first == L'"';
    wchar_t *expanded;
    if (quotation) {
        expanded = expand_paths(parser->make, names, NULL);
    } else {
        wchar_t *hash = cut_comment(names);
        if (hash) {
            while (hash > names && iswblank((wint_t)hash[-1]))
                --hash;
            *hash = L'\0';
        }
        expanded = expand(&parser->make->macros, names, &(struct expansion){0});
    }
    const wchar_t *p = skip_blanks(expanded);
    if (!*p)
        fatal(MSG_INCLUDE_PATH, line);
    while (*p) {
        bool quoted = false;
        struct buffer name = {0}, pattern = {0};
        while (*p && (quoted || !iswblank((wint_t)*p))) {
            wchar_t ch = quotation ? path_character(&p, &quoted) : *p++;
            if (!ch)
                continue;
            append_char(&name, ch);
            if (quoted && wcschr(L"\\*?[]-!^", ch))
                append_char(&pattern, L'\\');
            append_char(&pattern, ch);
        }
        if (quoted)
            fatal(MSG_UNCLOSED_PATH);
        if (!name.length)
            fatal(MSG_INCLUDE_PATH, line);
        include_field(parser, name.data, pattern.data, optional, input);
        free(pattern.data);
        free(name.data);
        p = skip_blanks(p);
    }
    free(expanded);
}

static void export_names(struct macros *macros, wchar_t *names)
{
    fold_continuations(names);
    wchar_t *expanded = expand(macros, names, &(struct expansion){0});
    const wchar_t *p = skip_blanks(expanded);
    if (!*p)
        fatal(MSG_EXPORT_EMPTY);
    while (*p) {
        const wchar_t *start = p;
        while (*p && !iswblank((wint_t)*p))
            ++p;
        wchar_t *name = copy_text(start, (size_t)(p - start));
        if (!valid_name(name, NAME_MACRO))
            fatal(MSG_EXPORT_NAME, name);
        if (contains_word(&macros->exports, name))
            free(name);
        else
            push_word(&macros->exports, name);
        p = skip_blanks(p);
    }
    free(expanded);
}

static void parse_line(struct parser *parser, wchar_t *line, const struct input *input)
{
    if (*line == L'\t' && parser->rule_path) {
        command(parser, line + 1, false);
        return;
    }
    const wchar_t *content = skip_blanks(line);
    if (!*content || *content == L'#')
        return;
    if (is_include(line)) {
        include_files(parser, line, input);
        return;
    }

    finish_rule(parser);
    wchar_t *hash = cut_comment(line);
    if (starts_directive(line, L"export") || !wcscmp(line, L"export")) {
        export_names(&parser->make->macros, line + 6);
        return;
    }
    if (read_definition(&parser->make->macros, line, ORIGIN_MAKEFILE))
        return;
    if (hash)
        *hash = L'#';
    parse_rule(parser, line, input);
}

static void read_snapshot(struct parser *parser, struct contents source, const char *path,
                          unsigned depth)
{
    if (!source.size)
        return;
    FILE *file = fmemopen(source.bytes, source.size, "r");
    if (!file)
        fatal(MSG_PATH_ERROR, path, strerror(errno));
    struct input input = { .path = path, .depth = depth };
    for (;;) {
        input.first = input.number + 1;
        message_location(path, input.first);
        wchar_t *line = read_line(file, &input);
        if (!line)
            break;
        parse_line(parser, line, &input);
        free(line);
    }
    free(input.bytes);
    fclose(file);
}

void read_makefile(struct make *make, struct contents source, const char *path)
{
    struct parser parser = { .make = make };
    read_snapshot(&parser, source, path, 0);
    finish_rule(&parser);
    message_location(NULL, 0);
}

int read_named_makefile(struct make *make, const char *path, bool standard_input)
{
    struct contents source = {0};
    trace(0, TRACE_READ, path);
    int error = read_source(make->replay, path, standard_input, 0, &source);
    if (error && make->options.debug)
        trace(0, TRACE_UNREADABLE, path, strerror(error));
    if (!error)
        read_makefile(make, source, path);
    free(source.bytes);
    return error;
}
