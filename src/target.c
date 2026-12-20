#include "make.h"
#include "message.h"

#include <errno.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>

/* Targets live until free_make(). Only the index moves when it grows,
   so rules and build plans can retain pointers to the targets. */
static struct target **target_slot(const struct target_table *table, const wchar_t *name)
{
    /* FNV-1a mixing on decoded characters. Compare full names on collisions. */
    size_t hash = 2166136261u;
    for (const wchar_t *p = name; *p; ++p)
        hash = (hash ^ (size_t)*p) * 16777619u;
    size_t i = hash % table->capacity;
    while (table->slots[i] && wcscmp(table->slots[i]->name, name))
        i = (i + 1) % table->capacity;
    return &table->slots[i];
}

static void grow_targets(struct target_table *table)
{
    struct target_table larger = { .count = table->count, .capacity = 16 };
    if (table->capacity && ckd_mul(&larger.capacity, table->capacity, 2))
        fatal(MSG_MEMORY);
    larger.slots = calloc(larger.capacity, sizeof *larger.slots);
    if (!larger.slots)
        fatal(MSG_MEMORY);
    for (size_t i = 0; i < table->capacity; ++i) {
        struct target *target = table->slots[i];
        if (target)
            *target_slot(&larger, target->name) = target;
    }
    free(table->slots);
    *table = larger;
}

struct target *lookup_target(const struct make *make, const wchar_t *name)
{
    return make->targets.capacity ? *target_slot(&make->targets, name) : NULL;
}

struct target *get_target(struct make *make, const wchar_t *name)
{
    struct target_table *table = &make->targets;
    if (!table->capacity)
        grow_targets(table);
    struct target **slot = target_slot(table, name);
    if (*slot)
        return *slot;
    if (wcschr(name, L'\n'))
        fatal(MSG_BAD_TARGET, name);
    /* Keep at least half the slots free for linear probing. */
    if (table->count == table->capacity / 2) {
        grow_targets(table);
        slot = target_slot(table, name);
    }
    struct target *target = calloc(1, sizeof *target);
    if (!target)
        fatal(MSG_MEMORY);
    target->name = copy_text(name, wcslen(name));
    *slot = target;
    ++table->count;
    return target;
}

static bool valid_part(const wchar_t *name, bool member)
{
    bool valid = valid_name(name, NAME_PATHNAME);
    if (valid && member) {
        size_t length = wcslen(name);
        valid = length > 2 && !wcscmp(name + length - 2, L".o");
    }
    return valid;
}

bool valid_target(const wchar_t *name)
{
    const wchar_t *open = wcschr(name, L'(');
    if (!open)
        return valid_part(name, false);
    const wchar_t *end = wcschr(open + 1, L')');
    if (!end || end[1])
        return false;
    wchar_t *archive = copy_text(name, (size_t)(open - name));
    wchar_t *member = copy_text(open + 1, (size_t)(end - open - 1));
    bool valid = valid_part(archive, false) && valid_part(member, true);
    free(archive);
    free(member);
    return valid;
}

bool matches_target(struct pattern pattern, const wchar_t *name, size_t length)
{
    if (pattern.slot == SIZE_MAX)
        return !wcscmp(pattern.text, name);
    const wchar_t *suffix = pattern.text + pattern.slot + 1;
    size_t tail = wcslen(suffix);
    return length > pattern.slot + tail &&
           !wmemcmp(pattern.text, name, pattern.slot) &&
           !wmemcmp(suffix, name + length - tail, tail);
}

/* When .ONESHELL itself is requested, only its named prerequisites need
   building. In ordinary target rules a percent sign is literal. */
const wchar_t *explicit_prerequisite(const struct rule *rule, size_t index)
{
    const struct pattern *word = &rule->prerequisites.items[index];
    if (rule->type == RULE_ONESHELL && word->slot != SIZE_MAX)
        return NULL;
    return word->text;
}

enum rule_type rule_type(const struct make *make, const wchar_t *name)
{
    static const struct {
        const wchar_t *name;
        enum rule_type type;
    } special[] = {
        { L".DEFAULT", RULE_DEFAULT }, { L".IGNORE", RULE_IGNORE },
        { L".NOTPARALLEL", RULE_NOTPARALLEL }, { L".ONESHELL", RULE_ONESHELL },
        { L".PHONY", RULE_PHONY }, { L".POSIX", RULE_POSIX },
        { L".PRECIOUS", RULE_PRECIOUS }, { L".SCCS_GET", RULE_SCCS_GET },
        { L".SILENT", RULE_SILENT }, { L".SUFFIXES", RULE_SUFFIXES },
        { L".WAIT", RULE_WAIT }
    };
    if (name[0] != L'.')
        return RULE_TARGET;
    for (size_t i = 0; i < sizeof special / sizeof special[0]; ++i)
        if (!wcscmp(name, special[i].name))
            return special[i].type;
    const wchar_t *second = wcschr(name + 1, L'.');
    if (!second)
        return contains_word(&make->suffixes, name) ? RULE_INFERENCE : RULE_TARGET;
    if (!contains_word(&make->suffixes, second))
        return RULE_TARGET;
    wchar_t *source = copy_text(name, (size_t)(second - name));
    bool known = contains_word(&make->suffixes, source);
    free(source);
    return known ? RULE_INFERENCE : RULE_TARGET;
}

static void free_pattern(struct pattern pattern)
{
    free(pattern.text);
    free(pattern.spelling);
}

void free_patterns(struct patterns *patterns)
{
    for (size_t i = 0; i < patterns->count; ++i)
        free_pattern(patterns->items[i]);
    free(patterns->items);
    *patterns = (struct patterns){0};
}

static void free_rule(struct rule *rule)
{
    free(rule->source);
    free_pattern(rule->target);
    free_patterns(&rule->prerequisites);
    free_words(&rule->commands);
    free(rule);
}

static bool same_pattern(struct pattern a, struct pattern b)
{
    return a.slot == b.slot && !wcscmp(a.text, b.text);
}

static bool same_rule(const struct rule *a, const struct rule *b)
{
    if (!same_pattern(a->target, b->target) ||
        a->prerequisites.count != b->prerequisites.count)
        return false;
    for (size_t i = 0; i < a->prerequisites.count; ++i)
        if (!same_pattern(a->prerequisites.items[i], b->prerequisites.items[i]))
            return false;
    return true;
}

static struct pattern copy_pattern(struct pattern name)
{
    name.text = copy_text(name.text, wcslen(name.text));
    if (name.spelling)
        name.spelling = copy_text(name.spelling, wcslen(name.spelling));
    return name;
}

/* A semicolon by itself can supply an empty inference recipe. This
   test does not apply to data lines within a grouped shell script. */
bool empty_command(const struct rule *rule, size_t index)
{
    const wchar_t *p = skip_blanks(rule->commands.items[index]);
    return !*p || (rule->type == RULE_INFERENCE && *p == L';' && !*skip_blanks(p + 1));
}

/* Both -p and -d use the expanded makefile spelling, including quotes. */
wchar_t *rule_header(const struct rule *rule)
{
    struct buffer header = {0};
    append_pattern(&header, rule->target);
    append_char(&header, L':');
    for (size_t i = 0; i < rule->prerequisites.count; ++i) {
        append_char(&header, L' ');
        append_pattern(&header, rule->prerequisites.items[i]);
    }
    return take_text(&header);
}

void trace_rule(unsigned indent, enum message id, const struct rule *rule, const wchar_t *target)
{
    if (!tracing())
        return;
    int saved = errno;
    wchar_t *header = rule_header(rule);
    trace(indent, id, header, rule->source, rule->line, target);
    free(header);
    errno = saved;
}

struct rule *new_rule(struct make *make, struct pattern name, const struct patterns *prerequisites,
                      const char *source, size_t line)
{
    struct rule *rule = calloc(1, sizeof *rule);
    if (!rule)
        fatal(MSG_MEMORY);
    if (make->options.debug) {
        rule->source = strdup(source);
        if (!rule->source)
            fatal(MSG_MEMORY);
        rule->line = line;
    }
    rule->target = copy_pattern(name);
    struct patterns *deps = &rule->prerequisites;
    deps->items = grow_array(NULL, &deps->capacity, prerequisites->count, sizeof *deps->items);
    for (size_t i = 0; i < prerequisites->count; ++i)
        deps->items[deps->count++] = copy_pattern(prerequisites->items[i]);
    make->rules = grow_array(make->rules, &make->rule_capacity, make->rule_count + 1,
                             sizeof *make->rules);
    rule->order = make->rule_count;
    make->rules[make->rule_count++] = rule;
    if (name.slot != SIZE_MAX) {
        /* Newest first. A redefinition also moves the rule past intervening
           explicit prerequisite declarations. */
        for (struct rule **link = &make->metarules; *link; link = &(*link)->next) {
            struct rule *old = *link;
            if (same_rule(old, rule)) {
                trace_rule(0, TRACE_REPLACE, old, NULL);
                trace_rule(0, TRACE_REPLACEMENT, rule, NULL);
                *link = old->next;
                make->rules[old->order] = NULL;
                free_rule(old);
                break;
            }
        }
        rule->next = make->metarules;
        make->metarules = rule;
    } else {
        struct target *target = get_target(make, name.text);
        if (target->last_rule)
            target->last_rule->next = rule;
        else
            target->rules = rule;
        target->last_rule = rule;
    }
    return rule;
}

void free_make(struct make *make)
{
    for (size_t i = 0; i < make->rule_count; ++i)
        if (make->rules[i])
            free_rule(make->rules[i]);
    free(make->rules);
    for (size_t i = 0; i < make->targets.capacity; ++i) {
        struct target *target = make->targets.slots[i];
        if (target) {
            free(target->name);
            free(target);
        }
    }
    free(make->targets.slots);
    free_words(&make->suffixes);
    free_macros(&make->macros);
    free_includes(make);
}
