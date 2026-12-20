# Extensions to make

These extensions are available even when `.POSIX:` is the first line of
a makefile. The [POSIX rationale](https://pubs.opengroup.org/onlinepubs/9799919799/utilities/make.html#tag_20_76_18)
and [Future Directions](https://pubs.opengroup.org/onlinepubs/9799919799/utilities/make.html#tag_20_76_19)
discuss these features. The details below are specific to this implementation.

- [Metarules](#metarules) describe families of targets with `%`.
- [Quoted pathnames](#quoted-pathnames) let a name contain blanks, `#`,
  a literal `%` or a double quote.
- [`.ONESHELL`](#running-a-recipe-in-one-shell) runs a recipe as one script.
- [`export`](#exporting-macros) passes selected macros to child processes.
- [`-d`](#debugging-builds) explains how `make` chooses rules and decides
  what to rebuild.

Examples use `make` as the command name. When working from the source
directory, run `./make` to use the local executable. Recipe lines start
with a tab. For examples that use `$(CC)` and `$(CFLAGS)`, try
`make CC=cc CFLAGS=-O2` if the default `c17` compiler is unavailable.

## Metarules

A metarule describes how to build a family of targets.
With `obj/` already present, this example builds `obj/main.o` from
`src/main.c` and `include/main.h`.

```makefile
all: obj/main.o

obj/%.o: src/%.c include/%.h
	$(CC) $(CFLAGS) -c $< -o $@
```

The `%` matches a nonempty **stem** in the full target name. For
`obj/lib/main.o` the stem is `lib/main`. Each prerequisite pattern
receives that stem. A metarule may have zero or more prerequisites,
including literal names. It works independently of `.SUFFIXES` and
remains available under `-r`.

### Writing patterns

The first unquoted `%` in each target or prerequisite pattern is the
placeholder. All other percent signs are literal. A percent sign in the
substituted stem keeps its literal meaning. A stem must contain at least
one character, so `%.o` matches `x.o` but does not match `.o`.

| Metarule | Requested name | Inferred prerequisites |
| --- | --- | --- |
| `%.o: src/%.c config.h` | `lib/a.o` | `src/lib/a.c` and `config.h` |
| `%.o: %_%.c %.h` | `a.o` | `a_%.c` and `a.h` |
| `%%.o: %.c` | `a%.o` | `a.c` |
| `"%".foo%: %.c` | `%.foobar` | `bar.c` |
| `%.o: %.c` | `my file.o` | `my file.c` |
| `lib.a(%.o): %.c` | `lib.a(a.o)` | `a.c` |

Each target in `%.foo %.bar: %baz` defines an independent metarule,
in left-to-right order. Requesting both outputs runs the recipe separately
for each one. Mixing literal targets and patterns on the same line is an
error. In an ordinary rule such as `all: %.o`, the prerequisite is the
literal name `%.o`. [`.ONESHELL`](#running-a-recipe-in-one-shell) accepts
patterns in its prerequisite list.

A metarule needs a recipe. A semicolon after the prerequisites or alone
on a tabbed command line supplies an empty recipe. For example,
`%.stamp: %.in ;` still participates in inference. Omitting the recipe
is an error even if a later declaration would replace the rule.

A declaration replaces an earlier one when the target pattern and the
entire ordered prerequisite list agree after macro expansion and quote
removal, including the positions of the placeholders. The new declaration
takes effect at its new position. Different prerequisite lists give
`make` alternatives to try.

### Selecting a recipe

An explicit recipe, including an empty one, wins. When the target permits
inference, `make` chooses among matching metarules as follows.

1. A rule is **viable** if all its inferred prerequisites exist or can be
   built. This search runs no recipes. A `.DEFAULT` recipe cannot establish
   viability.
2. Eliminate a viable rule if another viable rule has a strictly more
   specific target pattern. Pattern A is more specific than B if A's
   prefix begins with B's prefix, A's suffix ends with B's suffix, and
   at least one of those two literal parts is longer.
3. Choose the most recently declared remaining rule. Chain length and
   prerequisite count do not break ties.
4. If no metarule is viable, continue with
   [suffix rules and other fallbacks](IMPLEMENTATION.md#inference).

For example, consider these three rules with explicitly empty recipes.

```makefile
%.o: %.c ;
src/%.o: src/%.cpp ;
%_generated.o: %_generated.s ;
```

For `src/x_generated.o` the last two patterns both specialize `%.o`.
Neither specializes the other. The available inputs decide which rules
are viable.

| Available sources, assuming no others can be built | Chosen pattern |
| --- | --- |
| `src/x_generated.c`, `src/x_generated.cpp` and `src/x_generated.s` | `%_generated.o` |
| `src/x_generated.c` and `src/x_generated.cpp` | `src/%.o` |
| Only `src/x_generated.c` | `%.o` |

Finding a possible way to build a prerequisite is enough during the
search. `make` selects that prerequisite's actual recipe when it visits
the prerequisite. A command failure does not reopen the search.

### Rationale

Specificity lets a general rule coexist with an exception for a directory
or a filename suffix, even if the general rule appears later. A rule for
a directory and one for a suffix can both apply without either covering
the other's set of names. In those cases, giving the later declaration
priority follows the convention for replacing a suffix rule.

### Prerequisite order

Explicit declarations and the selected metarule contribute prerequisites
in makefile order. A suffix rule appends its inferred source after all
explicit prerequisites.

```makefile
app.o: config.h
%.o: %.c %.h config.h
	$(CC) $(CFLAGS) -c $< -o $@
app.o: version.h
```

When this metarule supplies the recipe for `app.o`, the internal macros
have the following values.

| Macro | Value |
| --- | --- |
| `$@` | `app.o` |
| `$*` | `app` |
| `$<` | `app.c`, the first inferred prerequisite |
| `$+` | `config.h app.c app.h config.h version.h` |
| `$^` | `config.h app.c app.h version.h` |
| `$?` | The entries of `$+` newer than the target, in order, including duplicates. For a missing target this is the whole list. |

An earlier explicit prerequisite does not displace the inferred source
in `$<`. A metarule with no inferred prerequisites has an empty `$<`.
The lists omit [`.WAIT` barriers](IMPLEMENTATION.md#parallel-builds).

## Quoted pathnames

Double quotes in a rule header keep blanks within a single name and
protect `#` and `%`. Macros still expand inside quotes.

```makefile
DIR = my source files
all: "build files/my file.o"

"build files"/%.o: "$(DIR)"/%.c "config #1.h"
	$(CC) $(CFLAGS) -c $< -o $@
```

The stem is `my file`. With the output directory already present, the
recipe compiles `my source files/my file.c` to `build files/my file.o`.
The header also records `config #1.h` as a prerequisite.

### Names and identity

`make` reads quotation in the expanded target and prerequisite lists.
It removes the delimiters and uses the resulting name for target lookup,
inference and filesystem access. Quotes can cover any part of a name.
For example, `"my file".o`, `"my file.o"` and `my" "file.o` all name one
target. Its prerequisites accumulate and a second recipe is an error.
Paths keep their spelling in other respects. `foo.o` and `./foo.o` are
distinct targets.

- `"%.o"` names a literal file. In `"my files"/%.o` the placeholder
  remains active.
- Inside double quotes, `\"` denotes a literal double quote and `\\`
  decodes to one backslash. Every other backslash stays literal, including
  in `\x` and `\n`. A backslash followed by a physical newline still
  follows the [continuation rules](IMPLEMENTATION.md#comments-and-continuations).
- Adjacent quoted parts concatenate. Both `"foo""bar"` and `foo""bar`
  name `foobar`. A name consisting only of `""` is empty and invalid.
- Quotes must balance separately on the two sides of the rule's colon.
  An unmatched quote in a name causes a diagnostic and exit status 2.
  A macro definition may contain an unmatched quote.
- After decoding, rule names and command-line goals may contain portable
  filename characters (`A-Z`, `a-z`, `0-9`, `.`, `_` and `-`), slash, space,
  tab, `#`, `%` and literal `"`. Quoting does not bypass validation.
  For example, `"cost$$5"` expands to `cost$5` and fails validation.
  Backslashes, newlines, `:`, `=` and `;` are also rejected.

### Archive names

Keep archive parentheses outside quotes. For `"my lib".a("my file".o)`
the recipe receives `my\ lib.a` in `$@` and `my\ file.o` in `$%`.
Quoting the entire expression as `"lib.a(file.o)"` is an error.
A metarule matches the complete expression, so `lib.a(%.o): %.c`
can build `lib.a(item.o)` from `item.c` with `item` as the stem.

### Command-line goals

Pass the actual filename to `make` as one shell argument.

```sh
make 'build files/my file.o'
```

The shell removes the single quotes. Any double quote that reaches
`make` in an argument is part of the filename. A recursive invocation
can pass `$@` directly.

```makefile
"my file".o:
	$(MAKE) -f other.mk $@
```

The shell reads `my\ file.o` and passes `my file.o` to the child.
Options and macro definitions in [`MAKEFLAGS`](IMPLEMENTATION.md#recursive-make-and-makeflags)
have their own quoting rules.

### Quotation in include directives

For `include` and `-include`, a double quote written in the directive
before expansion enables pathname quotation. Quotes in a comment do not
count. The following directives read a single file containing `#` in
its name and all matching files in a directory containing a space.

```makefile
DIR = generated files
include "$(DIR)/defs #1.mk"
-include "$(DIR)"/*.inc
```

A wildcard inside quotes is literal. With `include $(FILES)` there is
no double quote in the directive itself. In that case, blanks split the
expanded text into fields and double quotes supplied by `FILES` are
literal filename characters.

Each resulting pathname is used directly for
[delayed remaking](IMPLEMENTATION.md#include-files). For example,
`"generated files"/"defs #1".mk:` can supply a rule for the first include
above. A quote in a filename found by wildcard expansion stays literal.

### Internal macros in recipes

Use `$@`, `$<` and the other internal macros directly in ordinary shell
argument positions. `make` escapes each decoded name separately, leaving
the spaces between list entries unescaped.

```makefile
FILE ::= "my file".o
"output file": $(FILE) "my file.o" $(FILE)
	cat $^ > $@
```

All three prerequisites name the same target. Here `$<` and `$^` both
expand to `my\ file.o`. The value of `$+` is
`my\ file.o my\ file.o my\ file.o`. The shell receives the following
command.

```sh
cat my\ file.o > output\ file
```

Adding double quotes around `$@` would give the shell `"output\ file"`.
Inside double quotes a POSIX shell keeps the backslash before the space,
changing the filename.

The `D` and `F` forms split the decoded name before escaping each part.
For `"my dir/file name".o`, `$(@D)` is `my\ dir` and `$(@F)` is
`file\ name.o`.

The escapes cover spaces, tabs, `#`, literal double quotes and other
characters listed in [POSIX shell quoting](https://pubs.opengroup.org/onlinepubs/9799919799/utilities/V3_chap02.html#tag_19_02),
except `%` and `-`. The same convention applies for every value of `SHELL`.
For example, the recipe below expands to `cat hello\ \"\ world`. A POSIX
shell passes one argument containing a literal double quote.

```makefile
show: "hello \" world"
	cat $<
```

### Substitution and word boundaries

Ordinary macros retain the quotes in their values. In a makefile assignment
a literal `#` still [starts a comment](IMPLEMENTATION.md#comments-and-continuations),
even inside quotes.

```makefile
FILES ::= "hello world.txt" foo.txt bar.txt
combined.txt: $(FILES)
```

The rule has three prerequisites. A macro substitution, however, operates
on the text of `FILES`. Suffix substitutions split at blanks and newlines.
Pattern substitutions split at all whitespace. Both preserve the original
separators and treat quote and backslash characters as ordinary text.

`make` expands the expression after the colon and splits it at the first
`=`. In a pattern substitution the first `%` on the left matches zero or
more characters. The first `%` on the right receives that text. Further
percent signs are literal. A suffix substitution treats every `%` in the
replacement literally.

| Definition | Expression | Expansion |
| --- | --- | --- |
| `FILES` as above | `$(FILES:.txt=.o)` | `"hello world.txt" foo.o bar.o` |
| `TEXT ::= "one.c two.c"` | `$(TEXT:.c=.o)` | `"one.o two.c"` |
| `TEXT ::= "one.c two.c"` | `$(TEXT:%.c=obj/%.o)` | `obj/"one.o two.c"` |
| `FILE ::= "my file".o` | `$(FILE:.o=.c)` | `"my file".c` |

The final quote in `world.txt"` prevents a suffix match. Placing the suffix
outside the quotes, as in the last row, allows that particular replacement.

For an internal macro the input to substitution already contains shell
escapes. In `all: "one.c two.c"`, `$^` supplies `one.c\ two.c`.
The expression `$(^:%.c=obj/%.o)` produces `one.c\ obj/two.o`. Only the
second word matches, so the new prefix lands in the middle of the name.

### Rationale

Expanding macros inside quotes lets a makefile use a directory supplied
by `CURDIR` or the command line even when it contains blanks. Removing
the delimiters gives every spelling of a quoted name the same identity.

A list of decoded names separated by spaces would lose the boundaries
between arguments. Escaping each entry keeps recipes such as `cat $^`
usable with a POSIX shell. Ordinary macros can hold arbitrary text,
including shell fragments. Applying the same textual substitution rules
to every macro avoids guessing which strings represent filenames.

## Running a recipe in one shell

By default, each recipe command runs in its own shell. Use `.ONESHELL:`
with no prerequisites to run each target's recipe in a single invocation
of `SHELL`. To select particular targets, list their names or patterns.

```makefile
.ONESHELL: report
.ONESHELL: %.c

report:
	@output=$@
	for item in one two; do
	    printf '%s\n' "$$item"
	done > "$$output"
```

The assignment to `output` and the loop share a shell. The file `report`
contains `one` and `two` on separate lines.

Repeated declarations accumulate. An empty list anywhere makes the
setting global. Each target's prerequisites keep their own settings.

`.ONESHELL` cannot have a recipe and never becomes the default goal.
If requested as a target, it builds the named prerequisites and skips
patterns. With the declarations above, `make .ONESHELL` builds `report`.

### Scope of target patterns

**`.ONESHELL` matches the name being built.** The same
[matching rules](#writing-patterns) apply whether an explicit rule, a
metarule or a suffix rule supplies the recipe. Before using a broad
pattern, check that every recipe for a matching target works as a single
script. In particular, [prefixes on later lines](#prefixes-and-execution)
become literal shell input.

For example, `.ONESHELL: %.o` groups the recipe for `item.o` whether
`make` [selects](#selecting-a-recipe) `%.o: %.c` or `%.o: %.s`. It also
groups the recipe for `build/item.o` when the more specific metarule
`build/%.o: src/%.c` wins.

To limit grouping to object files under `build/`, replace `.ONESHELL: %.o`
with `.ONESHELL: build/%.o`. Adding the narrower declaration leaves the
broader one in effect. The narrower pattern still covers `build/item.o`
if `make` uses the general rule `%.o: %.c` to build it from `build/item.c`.

### Prefixes and execution

`make` expands each command separately, handles escaped newlines as
usual and joins the results with newlines. The prefix of the first
nonempty expanded command controls the entire script.

| Prefix | Effect on the script |
| --- | --- |
| `@` | Suppresses the normal command echo. The usual `-n` exception applies. |
| `-` | Omits the shell's `-e` option and ignores the final exit status. |
| `+` | Runs the entire script even under `-n`, `-q` or `-t` and enables recursive job sharing. |

The shell normally runs with `-e` unless errors are ignored. Later
prefix characters are literal shell input. After the recipe starts,
tabbed empty and whitespace-only lines are preserved. For example, the
following recipe writes two lines beginning with `@` and `+`.

```makefile
.ONESHELL: message
message:
	@cat > $@ <<'END'
	@home
	+extra
	END
```

The script counts as one command for echoing, execution and
[recursive job sharing](IMPLEMENTATION.md#parallel-builds). **Under
`-n`, expanding `MAKE` anywhere in the recipe or remaking an include
runs the entire script**, including ordinary commands in it.

### Rationale

Once several lines form a single shell program, an individual line can
be part of a loop, a quoted string or a here-document. Stripping prefixes
from later lines could change the data. A single set of prefixes also
lets the shell evaluate the complete program under one error policy.

## Exporting macros

Use `export` followed by one or more macro names to put their values in
the environment of recipe commands and subsequent `!=` assignments.

```makefile
MODE = debug
OUT = build/$(MODE)
export MODE OUT

show:
	@printf '%s\n' "$$MODE" "$$OUT"
```

Running `make show` prints `debug` and `build/debug`. The doubled dollar
signs pass the variable references to the shell. If you add `MODE = release`
at the end of the makefile, the same recipe prints `release` and
`build/release`.

### Names and values

Like [`include`](IMPLEMENTATION.md#include-files), `export` must appear
literally in column one followed by a blank. `make` recognizes the
directive before looking for a rule or assignment. A tabbed `export`
in a recipe is a command for the shell.

`make` expands the list when it reads the directive, splits it at blanks
and validates each field as a macro name. For example, `export $(NAMES) CC`
takes the names in `NAMES` at that point and adds `CC`. An empty list is
an error. Comments and continued lines work as in macro definitions.
Repeated directives combine and duplicate names have no further effect.

| Input | Meaning |
| --- | --- |
| `export:` | A rule for the target `export`. |
| `export=value` | A definition of the macro `export`. |
| `export other:` or `export :` | The names `other:` and `:` contain a colon, which this implementation currently disallows in macro names. |
| `export = value` or `export MODE=debug` | The names `=` and `MODE=debug` contain a forbidden equal sign. |

Write assignments on separate lines from `export` directives. If a recipe
refers to a variable by name, choose a name the shell accepts.

`make` expands each exported value when it runs a command. An export
can precede a definition and leaves `?=` free to supply a default.
An undefined name stays absent from the environment. A defined macro
with an empty value supplies an empty variable. Delayed values can
use internal macros such as `$@` in recipes.

### Special macros and recursive make

- `export SHELL` passes the current `SHELL` macro to commands. Without
  this directive, assigning `SHELL` leaves the inherited environment
  value unchanged. A `!=` assignment still runs through the system shell.
- `export MAKEFLAGS` passes the current value, even when it is empty.
  The directive leaves the option list and its encoding unchanged.
- A recursive `make` receives ordinary exports through the environment.
  Its own makefile can override them unless `-e` applies. The normal
  [rules for `MAKEFLAGS`](IMPLEMENTATION.md#recursive-make-and-makeflags)
  still apply to command-line definitions.

### Rationale

Recording the names separately from their definitions keeps assignment
precedence intact. Adding the definitions to `MAKEFLAGS` would give
them precedence over a child makefile's own settings. The environment
lets the child use them as defaults.

## Debugging builds

Use `make -d goal 2>build.log` to see how `make` selects rules and
decides what to update. The trace goes to standard error alongside
diagnostics. Normal output, command echoing and exit status follow the
usual rules. Tracing remains active with `-s`, `.SILENT`, `@` and `-q`.

For example, save these rules in `rules.mk`.

```makefile
%.o: %.c
	cc -c $< -o $@
%.o: %.cpp
	c++ -c $< -o $@
```

Suppose `main.c` exists and both `main.cpp` and `main.o` are missing.
Disable built-in rules and request a dry run.

```sh
make -rdn -f rules.mk main.o 2>build.log
```

Standard output contains `cc -c main.c -o main.o`. Selected lines from
`build.log` show why `make` skipped the later rule. The process ID varies.

```text
make[123]:   Considering metarule '%.o: %.cpp' (rules.mk:3) for 'main.o'
make[123]:   Rejecting metarule for 'main.o' because 'main.cpp' cannot be built
make[123]:   Considering metarule '%.o: %.c' (rules.mk:1) for 'main.o'
make[123]:   Selected metarule '%.o: %.c' (rules.mk:1) for 'main.o'
```

### Reading the trace

- **Input.** Look for makefile discovery, expanded include paths, updates,
  restarts, rule replacements and the requested or default goals.
- **Inference.** The trace shows matching rules tested, stems, file checks,
  rejected prerequisites, specialization and declaration order. A possible
  rule found during a prerequisite search establishes viability. A selected
  rule supplies the recipe for an actual visit.
- **Timestamps.** File times appear in UTC with nine fractional digits,
  falling back to seconds and nanoseconds since the epoch if calendar
  conversion fails. The trace explains comparisons, missing files, phony
  targets and simulated updates.
- **Execution.** Look for shared prerequisites, `.WAIT` barriers, job
  limits, serialization, skipped commands, ignored errors and failures.
  With `-dn`, the trace explains which
  [commands still run](IMPLEMENTATION.md#commands-that-still-run).

Each line starts with the program basename and process ID. The fallback
basename is `make`. Nested includes, prerequisites and rule searches add
two spaces of indentation per level. Each process starts at level zero.
Concurrent jobs can produce lines in different orders.

Rule headers use the expanded spelling shown by `-p`, along with the
source file and first line of the declaration. Target visits use decoded
names. Trace messages omit command text, macro values and environment
dumps. Expanded names and ordinary recipe output can still contain
information supplied by macros.

There is one trace level. Repeating `-d` has no further effect. Both
forms of [`MAKEFLAGS`](IMPLEMENTATION.md#recursive-make-and-makeflags)
accept `-d`, and recursive invocations inherit it.

### Rationale

Writing the trace to standard error lets a caller capture the ordinary
output of a build separately. Process IDs distinguish messages from
recursive invocations even when several builds share the same log.

[Project overview](../README.md) · [Implementation behavior and limits](IMPLEMENTATION.md)
