#ifndef POSIX_MAKE_H
#define POSIX_MAKE_H

#include "macro.h"
#include "input.h"
#include "jobs.h"
#include <stdio.h>
#include <time.h>

enum rule_type {
    RULE_TARGET, RULE_INFERENCE, RULE_DEFAULT, RULE_IGNORE, RULE_NOTPARALLEL,
    RULE_ONESHELL, RULE_PHONY, RULE_POSIX, RULE_PRECIOUS, RULE_SCCS_GET, RULE_SILENT,
    RULE_SUFFIXES, RULE_WAIT
};

enum visit { UNSEEN, VISITING, WAITING, RUNNING, FINISHED, FAILED };

struct patterns {
    struct pattern *items;
    size_t count, capacity;
};

/* Each declaration keeps its position, including separate occurrences of the
   same explicit target. The next link groups rules by target or metarules. */
struct rule {
    struct pattern target;
    enum rule_type type;
    struct patterns prerequisites;
    struct words commands;
    size_t order;
    /* Retain the header location for -d after the input stream closes. */
    char *source;
    size_t line;
    struct rule *next;
};

struct target {
    wchar_t *name;  /* Decoded name used for lookup, inference and filesystem access. */
    struct rule *rules, *last_rule, *recipe;
    enum rule_type type;
    enum visit visit;
    struct plan *plan;
    bool phony, precious, ignore, silent;
    bool simulated;
    bool listed;  /* Scratch while gathering one parent's prerequisites. */
};

struct target_table {
    struct target **slots;
    size_t count, capacity;
};

struct options {
    bool environment, ignore, keep_going, dry_run, print, question, no_builtins;
    bool silent, touch, debug;
    unsigned long jobs;
};

struct recipe {
    struct target *target;
    const struct rule *rule;
    struct automatic vars;
    size_t next;
    unsigned indent;
    bool ignore;
};

struct make {
    struct job_pool *pool;
    struct options options;
    struct macros macros;
    struct target_table targets;
    struct rule **rules;
    size_t rule_count, rule_capacity;
    struct rule *metarules;
    const struct rule *oneshell;
    struct words suffixes;
    struct target *default_goal;
    bool all_precious, serial;
    bool out_of_date, remaking_include;
    struct replay_files *replay;
    struct inclusion *includes;
    size_t include_count, include_capacity;
};

struct target *lookup_target(const struct make *make, const wchar_t *name);
struct target *get_target(struct make *make, const wchar_t *name);
enum rule_type rule_type(const struct make *make, const wchar_t *name);
bool valid_target(const wchar_t *name);
bool matches_target(struct pattern pattern, const wchar_t *name, size_t length);
const wchar_t *explicit_prerequisite(const struct rule *rule, size_t index);
bool empty_command(const struct rule *rule, size_t index);
wchar_t *rule_header(const struct rule *rule);
void free_patterns(struct patterns *patterns);
struct rule *new_rule(struct make *make, struct pattern name, const struct patterns *prerequisites,
                      const char *source, size_t line);
void free_make(struct make *make);

void load_builtins(struct make *make);
int read_named_makefile(struct make *make, const char *path, bool standard_input);
void read_makefile(struct make *make, struct contents source, const char *path);
wchar_t *sccs_history(const wchar_t *name, unsigned indent);
pid_t next_command(struct make *make, struct recipe *recipe);
bool command_succeeded(const struct recipe *recipe, int status);
bool update_goals(struct make *make, const struct words *goals);
bool update_include(struct make *make, struct target *target);
bool update_target(struct make *make, struct target *target);

#endif
