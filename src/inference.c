#include "inference.h"
#include "message.h"

#include <stdlib.h>

/* Probes look up existing declarations but never register a target, run a
   command, or change the scheduler's visit state. */
struct search {
    const struct make *make;
    bool cycle, limited;
};

struct path {
    const wchar_t *name;
    unsigned depth, indent;
    const struct path *parent;
};

static bool infer(struct search *search, const struct path *path,
                  const struct target *target, struct file_stamp before,
                  struct inference *result);

void free_inference(struct inference *result)
{
    free_words(&result->prerequisites);
    free(result->stem);
    *result = (struct inference){0};
}

static bool cyclic(struct search *search, const struct path *parent,
                   const wchar_t *name, const struct target *target)
{
    bool found = target && target->visit == VISITING;
    for (const struct path *p = parent; p && !found; p = p->parent)
        found = !wcscmp(p->name, name);
    if (found) {
        trace(parent->indent + 1, TRACE_PROBE_CYCLE, name, parent->name);
        search->cycle = true;
    }
    return found;
}

static bool can_make(struct search *search, const struct path *parent,
                     const wchar_t *name, unsigned depth)
{
    if (!wcscmp(name, L".WAIT"))
        return true;
    unsigned indent = parent->indent + 2;
    trace(indent - 1, TRACE_CHECK_PREREQ, name, parent->name);
    const struct target *target = lookup_target(search->make, name);
    if (cyclic(search, parent, name, target))
        return false;
    struct file_stamp before = probe_file(name, indent);
    if (before.exists)
        return true;
    if (target && target->visit == FINISHED) {
        trace(indent, TRACE_PROBE_KNOWN, name);
        return true;
    }
    struct path path = { name, depth, indent, parent };
    if (target && (target->rules || target->phony)) {
        trace(indent, TRACE_PROBE_DECLARED, name);
        /* An explicit dependency breaks a run of consecutive inferences.
           A recipe-less target can also serve as a grouping rule. */
        for (const struct rule *rule = target->rules; rule; rule = rule->next)
            for (size_t i = 0; i < rule->prerequisites.count; ++i) {
                const wchar_t *dep = explicit_prerequisite(rule, i);
                if (dep && !can_make(search, &path, dep, 0)) {
                    trace(indent, TRACE_PROBE_BLOCKED, name, dep);
                    return false;
                }
            }
        trace(indent, TRACE_PROBE_READY, name);
        return true;
    }
    struct inference nested = {0};
    bool found = infer(search, &path, target, before, &nested);
    if (found)
        trace_rule(indent, TRACE_PROBE_RULE, nested.rule, name);
    else
        trace(indent, TRACE_PROBE_MISSING, name);
    free_inference(&nested);
    return found;
}

static bool specializes(struct pattern a, struct pattern b)
{
    const wchar_t *at = a.text + a.slot + 1;
    const wchar_t *bt = b.text + b.slot + 1;
    size_t alen = wcslen(at), blen = wcslen(bt);
    return a.slot >= b.slot && alen >= blen && (a.slot > b.slot || alen > blen) &&
           !wmemcmp(a.text, b.text, b.slot) && !wmemcmp(at + alen - blen, bt, blen);
}

static wchar_t *instantiate(struct pattern pattern, const wchar_t *stem)
{
    if (pattern.slot == SIZE_MAX)
        return copy_text(pattern.text, wcslen(pattern.text));
    struct buffer name = {0};
    append_text(&name, pattern.text, pattern.slot);
    append_string(&name, stem);
    append_string(&name, pattern.text + pattern.slot + 1);
    return take_text(&name);
}

static bool try_metarule(struct search *search, const struct path *path,
                         const struct rule *rule, struct inference *result)
{
    trace_rule(path->indent, TRACE_TRY_META, rule, path->name);
    struct pattern pattern = rule->target;
    size_t length = wcslen(path->name) - (wcslen(pattern.text) - 1);
    result->stem = copy_text(path->name + pattern.slot, length);
    trace(path->indent + 1, TRACE_STEM, result->stem);
    for (size_t i = 0; i < rule->prerequisites.count; ++i) {
        wchar_t *name = instantiate(rule->prerequisites.items[i], result->stem);
        bool valid = valid_target(name);
        if (!valid)
            trace(path->indent + 1, TRACE_INVALID_PREREQ, name);
        if (!valid || !can_make(search, path, name, path->depth + 1)) {
            trace(path->indent, TRACE_REJECT_META, path->name, name);
            free(name);
            free_inference(result);
            return false;
        }
        push_word(&result->prerequisites, name);
    }
    result->rule = rule;
    return true;
}

struct candidate {
    const struct rule *rule;
    struct inference match;
    bool tested;
};

static bool viable(struct search *search, const struct path *path, struct candidate *candidate)
{
    if (!candidate->tested) {
        candidate->tested = true;
        try_metarule(search, path, candidate->rule, &candidate->match);
    }
    return candidate->match.rule != NULL;
}

static bool metarule(struct search *search, const struct path *path, struct inference *result)
{
    struct candidate *candidates = NULL;
    size_t count = 0, capacity = 0, length = wcslen(path->name);
    for (const struct rule *r = search->make->metarules; r; r = r->next) {
        if (!matches_target(r->target, path->name, length))
            continue;
        if (path->depth >= INFERENCE_LIMIT) {
            trace_rule(path->indent, TRACE_TRY_META, r, path->name);
            trace(path->indent + 1, TRACE_LIMIT, path->name, INFERENCE_LIMIT);
            search->limited = true;
            return false;
        }
        /* A recursive probe only needs proof of existence. The scheduler
           makes a fresh, ranked selection when it visits that prerequisite. */
        if (path->parent) {
            if (try_metarule(search, path, r, result))
                return true;
            continue;
        }
        candidates = grow_array(candidates, &capacity, count + 1, sizeof *candidates);
        candidates[count++] = (struct candidate){ .rule = r };
    }

    if (count > 1)
        trace(path->indent, TRACE_META_ORDER, count, path->name);
    /* Examine candidates newest first. A candidate is maximal only if no
       strictly more specialized pattern is itself viable. Cache each probe
       so even incomparable patterns are considered at most once. */
    for (size_t i = 0; i < count; ++i) {
        if (!viable(search, path, &candidates[i]))
            continue;
        bool superseded = false;
        for (size_t j = 0; j < count; ++j) {
            if (specializes(candidates[j].rule->target, candidates[i].rule->target) &&
                viable(search, path, &candidates[j])) {
                trace_rule(path->indent, TRACE_SUPERSEDED, candidates[i].rule, path->name);
                trace_rule(path->indent + 1, TRACE_SPECIALIZES, candidates[j].rule, path->name);
                superseded = true;
                break;
            }
        }
        if (!superseded) {
            *result = candidates[i].match;
            candidates[i].match = (struct inference){0};
            break;
        }
    }
    for (size_t i = 0; i < count; ++i)
        free_inference(&candidates[i].match);
    free(candidates);
    return result->rule != NULL;
}

static wchar_t *concatenate(const wchar_t *first, const wchar_t *second)
{
    struct buffer buffer = {0};
    append_string(&buffer, first);
    append_string(&buffer, second);
    return take_text(&buffer);
}

static wchar_t *suffix_source(const wchar_t *stem, const wchar_t *from, unsigned indent)
{
    wchar_t *source = concatenate(stem, from);
    size_t end = wcslen(source);
    if (end && source[end - 1] == L'~') {
        source[end - 1] = L'\0';
        wchar_t *history = sccs_history(source, indent);
        free(source);
        return history;
    }
    return source;
}

static bool suffix_rule(struct search *search, const struct path *path, bool defined,
                        struct inference *result)
{
    const struct make *make = search->make;
    const wchar_t *member = wcschr(path->name, L'(');
    const wchar_t *object = member ? member + 1 : path->name;
    const wchar_t *base = wcsrchr(object, L'/');
    const wchar_t *suffix = wcsrchr(base ? base + 1 : object, L'.');
    if (member && (!suffix || wcscmp(suffix, L".o)")))
        return false;
    const wchar_t *destination = member ? L".a" : suffix;
    if (destination ? !contains_word(&make->suffixes, destination) : defined)
        return false;
    size_t length = suffix ? (size_t)(suffix - object) : wcslen(object);
    wchar_t *stem = copy_text(object, length);
    /* Preserve the direct-file preference across the entire suffix list.
       Only the second pass considers a missing but buildable source. */
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < make->suffixes.count; ++i) {
            const wchar_t *from = make->suffixes.items[i];
            wchar_t *name = concatenate(from, destination ? destination : L"");
            const struct target *rule = lookup_target(make, name);
            free(name);
            if (!rule || rule->type != RULE_INFERENCE || !rule->recipe)
                continue;
            trace_rule(path->indent, pass ? TRACE_CHAIN_SUFFIX : TRACE_DIRECT_SUFFIX,
                       rule->recipe, path->name);
            if (path->depth >= INFERENCE_LIMIT) {
                trace(path->indent + 1, TRACE_LIMIT, path->name, INFERENCE_LIMIT);
                search->limited = true;
                free(stem);
                return false;
            }
            wchar_t *source = suffix_source(stem, from, path->indent + 1);
            if (!source) {
                trace(path->indent + 1, TRACE_NO_HISTORY, path->name);
                continue;
            }
            bool viable = pass ? can_make(search, path, source, path->depth + 1) :
                probe_file(source, path->indent + 1).exists &&
                !cyclic(search, path, source, lookup_target(make, source));
            if (viable) {
                result->rule = rule->recipe;
                result->stem = stem;
                push_word(&result->prerequisites, source);
                return true;
            }
            trace(path->indent + 1, TRACE_REJECT_SUFFIX, path->name, source);
            free(source);
        }
    }
    free(stem);
    return false;
}

static bool infer(struct search *search, const struct path *path,
                  const struct target *target, struct file_stamp before,
                  struct inference *result)
{
    if (metarule(search, path, result) ||
        suffix_rule(search, path, target && target->rules, result))
        return true;
    const struct target *get = lookup_target(search->make, L".SCCS_GET");
    if (!get || !get->recipe || wcschr(path->name, L'(') ||
        (before.mode & (S_IWUSR | S_IWGRP | S_IWOTH)))
        return false;
    for (const struct rule *r = target ? target->rules : NULL; r; r = r->next)
        if (r->prerequisites.count)
            return false;
    wchar_t *history = sccs_history(path->name, path->indent);
    if (!history)
        return false;
    result->rule = get->recipe;
    push_word(&result->prerequisites, history);
    return true;
}

struct inference find_inference(const struct make *make, const struct target *target,
                                unsigned depth, unsigned indent, struct file_stamp before)
{
    struct search search = { .make = make };
    struct path path = { target->name, depth, indent, NULL };
    struct inference result = {0};
    if (!infer(&search, &path, target, before, &result)) {
        trace(indent, TRACE_NO_INFERENCE, target->name);
        result.cycle = search.cycle;
        result.limited = search.limited;
    }
    return result;
}
