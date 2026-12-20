#include "message.h"

#include <errno.h>
#include <inttypes.h>
#include <locale.h>
#include <nl_types.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static nl_catd catalog = (nl_catd)-1;
static const char *source;
static const char *trace_program;
static size_t line_number;

/* IDs are stable keys for set 1 of the make message catalog. */
static const char *const english[] = {
    [MSG_MEMORY] = "out of memory",
    [MSG_ENCODING] = "text cannot be represented in the current locale",
    [MSG_PATH_ERROR] = "%s: %s",
    [MSG_BAD_DEFINITION] = "invalid macro definition: %ls",
    [MSG_MACRO_CYCLE] = "recursive definition of macro '%ls'",
    [MSG_UNCLOSED_MACRO] = "unterminated macro expansion: %ls",
    [MSG_BAD_TARGET] = "invalid target name: %ls",
    [MSG_EXPECT_RULE] = "expected a rule or macro definition: %ls",
    [MSG_STRAY_COMMAND] = "command has no preceding rule",
    [MSG_DUPLICATE_COMMANDS] = "multiple rules supply commands for '%ls'",
    [MSG_NO_RULE] = "no rule to make '%ls'",
    [MSG_TARGET_CYCLE] = "dependency cycle at '%ls'",
    [MSG_COMMAND_STATUS] = "command for '%ls' exited with status %d",
    [MSG_COMMAND_SIGNAL] = "command for '%ls' terminated on signal %d",
    [MSG_NO_TARGET] = "no target to make",
    [MSG_BAD_OPTION] = "invalid option: %s",
    [MSG_MISSING_ARGUMENT] = "option requires an argument: %s",
    [MSG_SHELL_ERROR] = "cannot run shell: %s",
    [MSG_WRITE_ERROR] = "output error: %s",
    [MSG_SPECIAL_COMMAND] = "commands are not allowed for %ls",
    [MSG_SPECIAL_PREREQ] = "prerequisites are not allowed for %ls",
    [MSG_BAD_ARCHIVE] = "invalid archive: %s",
    [MSG_INCLUDE_PATH] = "invalid include directive: %ls",
    [MSG_NO_ACTION] = "No action taken.",
    [MSG_TOUCH] = "touch %ls",
    [MSG_BAD_JOBS] = "invalid job count: %ls",
    [MSG_REPEATED_FILE] = "repeated -f argument: %ls",
    [MSG_LATE_DEFINITION] = "macro definition follows a target: %ls",
    [MSG_INCLUDE_LOOP] = "remaking included files repeats an earlier set of inputs",
    [MSG_POOL] = "job token pool: %s",
    [MSG_SIGNAL_ERROR] = "cannot manage signals: %s",
    [MSG_REMOVED] = "removed '%ls'",
    [MSG_RESTART_LIMIT] = "included files still changing after %u restarts",
    [MSG_MISSING_RECIPE] = "inference rule '%ls' requires a recipe",
    [MSG_MIXED_TARGETS] = "cannot mix literal targets and target patterns",
    [MSG_UNCLOSED_PATH] = "unterminated quoted pathname",
    [MSG_INFERENCE_LIMIT] = "inference for '%ls' exceeds %u consecutive steps",
    [MSG_INCLUDE_DEPTH] = "including '%s' exceeds the include nesting limit of %u",
    [MSG_EXPORT_EMPTY] = "export requires at least one macro name",
    [MSG_EXPORT_NAME] = "invalid macro name in export directive: %ls",

    [TRACE_BUILTINS] = "Loading built-in rules",
    [TRACE_NO_BUILTINS] = "Skipping built-in rules (-r)",
    [TRACE_READ] = "Reading makefile '%s'",
    [TRACE_UNREADABLE] = "Cannot read makefile '%s' (%s)",
    [TRACE_INCLUDE] = "Including '%ls' from %s:%zu",
    [TRACE_OPTIONAL] = "Including optional '%ls' from %s:%zu",
    [TRACE_INCLUDE_FIELD] = "Expanded include field '%ls' at %s:%zu",
    [TRACE_MISSING_INCLUDE] = "Cannot read '%ls' yet (%s). Will check for a remake rule",
    [TRACE_REMAKE] = "Checking whether to remake '%ls'",
    [TRACE_CHANGED] = "Include '%ls' changed",
    [TRACE_UNCHANGED] = "Include '%ls' is unchanged",
    [TRACE_SKIP_INCLUDE] = "Ignoring unavailable optional include '%ls'",
    [TRACE_RESTART] = "Rereading makefiles after include changes (restart %u)",
    [TRACE_REPEATED] = "Stopping because the include state repeated",
    [TRACE_RESTART_LIMIT] = "Stopping after %u makefile restarts",
    [TRACE_REPLACE] = "Replacing rule '%ls' (%s:%zu)",
    [TRACE_REPLACEMENT] = "New rule '%ls' (%s:%zu)",
    [TRACE_DEFAULT_GOAL] = "Default goal '%ls'",
    [TRACE_GOAL] = "Requested goal '%ls'",

    [TRACE_MISSING] = "File '%ls' does not exist",
    [TRACE_STAMP] = "File '%ls' exists, modified %s.%09ldZ",
    [TRACE_EPOCH] = "File '%ls' exists, modification time %jd.%09ld seconds since the epoch",
    [TRACE_SCCS] = "Looking for SCCS history of '%ls'",

    [TRACE_CHECK_PREREQ] = "Checking whether '%ls' can be a prerequisite of '%ls'",
    [TRACE_PROBE_CYCLE] = "Rejecting '%ls' as a prerequisite of '%ls' because it would create a cycle",
    [TRACE_PROBE_KNOWN] = "Prerequisite '%ls' has already been updated",
    [TRACE_PROBE_DECLARED] = "Checking the declared prerequisites of '%ls'",
    [TRACE_PROBE_BLOCKED] = "Cannot build '%ls' because '%ls' cannot be built",
    [TRACE_PROBE_READY] = "Prerequisite '%ls' is buildable",
    [TRACE_PROBE_RULE] = "Found a possible rule '%ls' (%s:%zu) for '%ls' during prerequisite search",
    [TRACE_PROBE_MISSING] = "No applicable rule for '%ls' during prerequisite search (.DEFAULT excluded)",
    [TRACE_TRY_META] = "Considering metarule '%ls' (%s:%zu) for '%ls'",
    [TRACE_STEM] = "Stem is '%ls'",
    [TRACE_INVALID_PREREQ] = "Invalid inferred prerequisite '%ls'",
    [TRACE_REJECT_META] = "Rejecting metarule for '%ls' because '%ls' cannot be built",
    [TRACE_META_ORDER] = "Checking %zu matching metarules for '%ls', newest first, subject to specialization",
    [TRACE_SUPERSEDED] = "Discarding less specific rule '%ls' (%s:%zu) for '%ls'",
    [TRACE_SPECIALIZES] = "More specific rule '%ls' (%s:%zu) is viable for '%ls'",
    [TRACE_LIMIT] = "Cannot infer '%ls' beyond %u consecutive inference steps",
    [TRACE_DIRECT_SUFFIX] = "Trying suffix rule '%ls' (%s:%zu) for '%ls' (checking for an existing source)",
    [TRACE_CHAIN_SUFFIX] = "Trying suffix rule '%ls' (%s:%zu) for '%ls' (checking for a buildable source)",
    [TRACE_NO_HISTORY] = "Rejecting suffix rule for '%ls' because no SCCS history was found",
    [TRACE_REJECT_SUFFIX] = "Rejecting suffix rule for '%ls' with source '%ls' in this pass",
    [TRACE_NO_INFERENCE] = "No applicable inference rule for '%ls'",

    [TRACE_VISIT] = "Visiting target '%ls'",
    [TRACE_PHONY] = "Target '%ls' is phony, skipping inference",
    [TRACE_EXPLICIT] = "Selected explicit rule '%ls' (%s:%zu) for '%ls'",
    [TRACE_META] = "Selected metarule '%ls' (%s:%zu) for '%ls'",
    [TRACE_SUFFIX] = "Selected suffix rule '%ls' (%s:%zu) for '%ls'",
    [TRACE_GET] = "Selected SCCS rule '%ls' (%s:%zu) for '%ls'",
    [TRACE_FALLBACK] = "Selected default rule '%ls' (%s:%zu) for '%ls'",
    [TRACE_DECLARED] = "Using prerequisites from '%ls' (%s:%zu) for '%ls'",
    [TRACE_EXPLICIT_DEP] = "Explicit prerequisite '%ls' of '%ls'",
    [TRACE_INFERRED_DEP] = "Inferred prerequisite '%ls' of '%ls'",
    [TRACE_REUSE] = "Reusing completed target '%ls' for '%ls'",
    [TRACE_SHARED] = "Target '%ls' shares prerequisite '%ls' already in progress",
    [TRACE_WAIT_DEP] = "Target '%ls' is waiting for '%ls'",
    [TRACE_BARRIER] = "Target '%ls' is waiting at .WAIT",
    [TRACE_RESUME] = "Target '%ls' can proceed past .WAIT",
    [TRACE_JOB_LIMIT] = "Job limit reached while visiting '%ls'",
    [TRACE_WAIT_JOB] = "Target '%ls' is waiting for a job slot",
    [TRACE_SERIAL] = "Serializing recipes for .NOTPARALLEL while '%ls' runs",
    [TRACE_OLDER] = "Prerequisite '%ls' is older than '%ls'",
    [TRACE_EQUAL] = "Prerequisite '%ls' has the same modification time as '%ls'",
    [TRACE_NEWER] = "Prerequisite '%ls' is newer than '%ls'",
    [TRACE_PHONY_DEP] = "Prerequisite '%ls' is phony and makes '%ls' out of date",
    [TRACE_SIMULATED_DEP] = "Simulated update of '%ls' makes '%ls' out of date",
    [TRACE_MISSING_DEP] = "Prerequisite '%ls' is still missing after its update and makes '%ls' out of date",
    [TRACE_OUTDATED_MISSING] = "Target '%ls' needs updating because it is missing",
    [TRACE_OUTDATED_PHONY] = "Target '%ls' needs updating because it is phony",
    [TRACE_OUTDATED_NEWER] = "Target '%ls' needs updating because of its prerequisites",
    [TRACE_CURRENT] = "Target '%ls' is up to date",
    [TRACE_NO_COMMANDS] = "No recipe to run for '%ls'",
    [TRACE_DEFER] = "Deferring unavailable include '%ls' until all includes have been checked",
    [TRACE_CYCLE] = "Dependency cycle detected while visiting '%ls'",
    [TRACE_FAILED] = "Failed to update '%ls'",
    [TRACE_DONE] = "Finished updating '%ls'",
    [TRACE_SIMULATED] = "Finished simulated update of '%ls'",
    [TRACE_DEP_FAILED] = "Skipping '%ls' because prerequisite '%ls' failed",

    [TRACE_GROUP] = "Grouping %zu commands for '%ls' with .ONESHELL",
    [TRACE_RUN] = "Starting recipe command %zu for '%ls'",
    [TRACE_FORCE] = "Running command %zu for '%ls' because of the '+' prefix",
    [TRACE_RECURSE] = "Running command %zu for '%ls' under -n because it expands MAKE",
    [TRACE_REMAKE_COMMAND] = "Running command %zu for '%ls' under -n to remake an include",
    [TRACE_DRY] = "Skipping command %zu for '%ls' under -n",
    [TRACE_QUERY] = "Skipping command %zu for '%ls' under -q",
    [TRACE_SKIP_TOUCH] = "Skipping command %zu for '%ls' under -t",
    [TRACE_EMPTY] = "Empty recipe command %zu for '%ls'",
    [TRACE_IGNORED] = "Ignoring exit status %d for '%ls'",
    [TRACE_IGNORED_SIGNAL] = "Ignoring signal %d for '%ls'",
    [TRACE_IGNORED_SHELL] = "Ignoring failure to start the shell for '%ls'",
    [TRACE_EXIT_ERROR] = "Command exited with status %d for '%ls'",
    [TRACE_EXIT_SIGNAL] = "Command terminated by signal %d for '%ls'",
    [TRACE_TOUCH] = "Touching '%ls' under -t",
    [TRACE_TOUCHED] = "Touched '%ls'",
    [TRACE_SKIP_PHONY] = "Skipping touch of phony target '%ls'",
};

void init_messages(void)
{
    setlocale(LC_ALL, "");
    catalog = catopen("make", NL_CAT_LOCALE);
}

void message_location(const char *path, size_t line)
{
    source = path;
    line_number = line;
}

static const char *message_text(enum message id)
{
    if (catalog == (nl_catd)-1)
        return english[id];
    return catgets(catalog, 1, id, english[id]);
}

void enable_trace(const char *program)
{
    const char *slash = strrchr(program, '/');
    const char *name = slash ? slash + 1 : program;
    trace_program = *name ? name : "make";
}

bool tracing(void)
{
    return trace_program != NULL;
}

/* Format a complete line before sharing stderr with recipes and sub-makes.
   Debug output is best effort and must not disturb a pending diagnostic. */
void trace(unsigned indent, enum message id, ...)
{
    if (!trace_program)
        return;
    int saved = errno;
    char *line = NULL;
    size_t length = 0;
    FILE *stream = open_memstream(&line, &length);
    if (stream) {
        fprintf(stream, "%s[%jd]: ", trace_program, (intmax_t)getpid());
        for (unsigned i = 0; i < indent; ++i)
            fputs("  ", stream);
        va_list args;
        va_start(args, id);
        int n = vfprintf(stream, message_text(id), args);
        va_end(args);
        fputc('\n', stream);
        if (!fclose(stream) && n >= 0 && length) {
            /* Makefile paths can contain line breaks. */
            for (size_t i = 0; i + 1 < length; ++i)
                if (line[i] == '\n' || line[i] == '\r')
                    line[i] = ' ';
            fwrite(line, 1, length, stderr);
            fflush(stderr);
        }
        free(line);
    }
    errno = saved;
}

static void report(enum message id, va_list args)
{
    fputs("make: ", stderr);
    if (source)
        fprintf(stderr, "%s:%zu: ", source, line_number);
    vfprintf(stderr, message_text(id), args);
    fputc('\n', stderr);
}

void inform(enum message id, ...)
{
    va_list args;
    va_start(args, id);
    vprintf(message_text(id), args);
    va_end(args);
    putchar('\n');
}

void diagnose(enum message id, ...)
{
    va_list args;
    va_start(args, id);
    report(id, args);
    va_end(args);
}

void fatal(enum message id, ...)
{
    va_list args;
    va_start(args, id);
    report(id, args);
    va_end(args);
    exit(2);
}
