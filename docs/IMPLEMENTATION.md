# Implementation behavior and limits

This guide supplements the [POSIX.1-2024 specification for `make`](https://pubs.opengroup.org/onlinepubs/9799919799/utilities/make.html),
including XSI. It describes choices the standard leaves to implementations,
diagnostics for nonportable input, and limits of this implementation.
The [extensions guide](EXTENSIONS.md) describes the additional syntax and
the `-d` option.

## Limits

| Operation | Limit | How it is counted |
| --- | --- | --- |
| [Nested includes](#include-files) | 16 | Each primary makefile is at depth zero. Sibling includes share a depth. |
| [Makefile restarts](#include-files) | 16 | Counting starts after the initial read. A repeated input state can stop the build sooner. |
| [Chained inference](#inference) | 16 | Each consecutive suffix rule or metarule counts as one step. An explicit prerequisite starts a new count. |
| [Parallel jobs](#parallel-builds) | At most `N` with `-j N` | The capacity of the shared token pool can reduce actual concurrency. |

These limits are independent. In particular, reading a generated include
again after a restart does not add a level of nesting.

## Invoking make

The same rules apply with or without a leading `.POSIX:`. The
[extensions](EXTENSIONS.md) are available in both cases. A leading
`.POSIX:` alone does not establish that a makefile is portable.

Each goal argument names one target. The invoking shell handles any quoting
needed to pass the argument. See [command-line goals](EXTENSIONS.md#command-line-goals).

`make` reports an error for any of the following inputs.

- A macro definition following a goal on the command line.
- A repeated `-f` argument with the same pathname, including a second `-f -`.
- A zero, negative or invalid job count for `-j`.
- An attempt to define an internal macro, for example `@=value` on the command line
  or in the inherited `MAKEFLAGS`.
- A goal, `-f` or `-p` in the inherited `MAKEFLAGS`.

With `-r`, the initial suffix list is empty and the built-in rules are
disabled. The predefined macros remain available. A makefile can still
declare suffixes, suffix rules and metarules.

## Comments and continuations

Blank lines and comments between commands leave the rule open. The meaning
of a literal `#` depends on where it appears.

| Context | Treatment |
| --- | --- |
| Macro definition, including `!=` | Starts a comment, even inside single or double quotes. |
| Rule header | Starts a comment unless protected by [pathname quotation](EXTENSIONS.md#quoted-pathnames). A macro reference alone offers no protection. |
| Recipe, including a command following `;` | The interpreter receives the character and the rest of the command. |

For example, `all: $(X:%.c=%.o#tag)` leaves an incomplete macro reference
and produces a diagnostic. In `all: "main.o#tag"` the name contains a literal
`#`. A `#` supplied by expansion is data. The shell can still interpret it
when executing a recipe.

In definitions and rule headers, a backslash followed by a newline and
leading whitespace on the next line folds to one space. In a recipe,
after macro expansion, `make` keeps the backslash and newline and removes
one initial tab from the next line if present.

### Rationale

A definition can hold arbitrary text, including a shell fragment. Giving
quotes special meaning there would change where a comment begins even for
makefiles that never use quoted pathnames. The `CFLAGS` example in
[POSIX Application Usage](https://pubs.opengroup.org/onlinepubs/9799919799/utilities/make.html#tag_20_76_16)
illustrates this restriction. In a recipe, the selected shell interprets
the command after expansion.

## Include files

`make` resolves relative paths in [include directives](https://pubs.opengroup.org/onlinepubs/9799919799/utilities/make.html#tag_20_76_13_02)
from the working directory, even when the including file is in another
directory. `include =file` includes the file named `=file`.

`make` expands unquoted filename wildcards. When a pattern has no matches,
the pathname itself remains a candidate for remaking. See
[quotation in include directives](EXTENSIONS.md#quotation-in-include-directives)
for the distinction between quotes in the directive and quotes supplied
by a macro.

An empty pathname list is an error. So is an escaped newline in an include
directive, immediately before one, or at the end of an included file.
Both `include` and `-include` can read a file that is already being read,
even under a different pathname. Each occurrence sees the macros in effect
at that point. An attempt to enter a seventeenth nested file fails at the
directive that includes it.

### Delayed remaking

1. `make` reads the primary makefiles and the available contents of each
   include. An unavailable include initially contributes no text.
2. After reading all the rules, `make` tries to update the includes in
   order. A rule can appear after the directive that needs it.
3. Once all updates finish, `make` checks the availability and contents
   of the included files again. A change causes a fresh read of the
   makefiles and another check of the includes.
4. When the input stabilizes, `make` reports any required file it still
   cannot open. An unavailable `-include` file is ignored. Successful
   processing continues with the requested goals.

For example, on the first run in an empty directory, the following
makefile creates `config.mk` and then prints `release`.

```makefile
include config.mk
.PHONY: show
show:
	@printf '%s\n' '$(MODE)'
config.mk:
	@printf '%s\n' 'MODE = release' > $@
```

An update that changes only a timestamp does not cause a restart. On a
restart, `make` reuses input captured from standard input or a FIFO.
If an earlier sequence of include paths, availability and contents
recurs and would trigger another restart, `make` diagnoses a loop.
Continually changing input that never repeats reaches the
[restart limit](#limits) instead.

### Rationale

Delayed remaking lets a makefile generate its own configuration using
rules declared anywhere in the input. Checking all files after the updates
also handles a recipe that produces more than one include. Comparing
contents avoids restarting indefinitely when a recipe rewrites identical
text. The nesting limit bounds recursion within a pass. The restart
limit bounds changes between passes.

## Inference

An explicit recipe takes precedence, even if it is empty.
A phony target skips inference. Otherwise `make` tries
[metarules](EXTENSIONS.md#selecting-a-recipe) before
[suffix rules](https://pubs.opengroup.org/onlinepubs/9799919799/utilities/make.html#tag_20_76_13_06).
Both kinds of inference rule require a recipe. A lone `;` can supply an
empty one. Neither kind becomes the default goal.

Suffix search makes two passes in `.SUFFIXES` order. The first looks for
an existing source. The second allows a source that can be built. For
example, with `.SUFFIXES: .c .s .o` and both `.c.o` and `.s.o` rules, an
existing `x.s` wins over a missing but buildable `x.c` for `x.o`.

A chain may mix metarules and suffix rules. Search discards cyclic and
overlong branches and tries alternatives. If no route resolves a missing
target, `make` reports the failure. It checks existing intermediate files
for updates and keeps generated intermediates.

Where applicable, SCCS retrieval and `.DEFAULT` remain available as
fallbacks. A `.DEFAULT` recipe cannot establish that an inferred
prerequisite is buildable.

### Rationale

Trying all existing sources before following chains preserves the
suffix-list preference among direct sources. Adding a rule for generating
`x.c` in the example therefore leaves the choice of `x.s` intact.

## SCCS and archives

For `dir/file`, `make` first looks for `dir/s.file`, then
`dir/SCCS/s.file`. With `PROJECTDIR=/project` the second location becomes
`/project/dir/SCCS/s.file`. The first stays the same.

An absolute `PROJECTDIR` supplies the project directory directly. For a
relative value, `make` first tries it as a login name and looks in that
user's home directory for `src`, then `source`. If neither is available,
the value is a relative directory name. Quotes in the environment value
are literal filename characters. See the [XSI environment variables](https://pubs.opengroup.org/onlinepubs/9799919799/utilities/make.html#tag_20_76_08).

Archive targets use `library(member.o)`. The member must end in `.o`.
The archive lookup uses the member's basename and the timestamp stored in
the archive. The reader handles ordinary `ar` archives, including System V
long-name tables and BSD extended names. Thin archives are unsupported.
See [archive names and quotation](EXTENSIONS.md#archive-names) for the
spelling of `$@` and `$%`.

## Macros and the environment

- `+=` inserts one space between the previous value and the appended
  text when the macro already exists.
- In an ordinary explicit recipe, `$<` names the first prerequisite.
  `$*` removes a suffix found in the current suffix list. If no suffix
  matches, `$*` is empty. See [prerequisite order](EXTENSIONS.md#prerequisite-order)
  for recipes supplied by inference.
- Suffix and pattern substitutions operate on text. When the replacement
  in a pattern substitution contains several `%` characters, only the
  first receives the stem. See
  [substitution and word boundaries](EXTENSIONS.md#substitution-and-word-boundaries).
- `CURDIR` follows `pwd -L`. An absolute `PWD` with no `.` or `..`
  components is used if it names the current directory. Otherwise `make`
  obtains the physical path. Assigning `CURDIR` leaves the process in
  its original directory.
- The `SHELL` macro selects the recipe interpreter. Its default comes
  from the system search path for `sh`. The inherited `SHELL` environment
  variable never selects the interpreter. Assigning the macro leaves
  that variable unchanged unless the makefile explicitly exports `SHELL`.
  A `!=` assignment uses the system shell.
- When a makefile or `MAKEFLAGS` changes a macro inherited from the
  environment, subsequent commands receive its updated value. A new,
  ordinary makefile macro stays local to `make` unless the makefile
  [exports it](EXTENSIONS.md#exporting-macros). The special rules for
  `SHELL`, `CURDIR` and `MAKEFLAGS` take precedence.

### Recursive make and MAKEFLAGS

`MAKEFLAGS` accepts compact option letters such as `rk` or a sequence
such as `-r -k MODE='two words'`. The latter form accepts backslash escapes
and shell-style single and double quotes. Parsing the arguments performs
no shell expansions. The resulting macro definitions follow the usual
make expansion rules.

When writing `MAKEFLAGS`, `make` escapes blanks, backslashes and both
kinds of quote with a backslash. It inserts `--` before a definition
whose name begins with a hyphen. It forwards effective definitions so
that a child recovers the value of an immediate assignment even if a
later assignment changed one of its inputs.

For example, with the following command, a recursive `$(MAKE)` receives
`SAVED` with the value `one two` and `SOURCE` with the value `three`.

```sh
make 'SOURCE=one two' 'SAVED::=$(SOURCE)' 'SOURCE=three'
```

An assignment to `MAKEFLAGS` on the command line replaces the inherited
base for children. Actual command-line options and definitions take
precedence over that base. A makefile assignment changes the macro and
the environment of subsequent commands. Neither kind of assignment
causes the current `make` to parse its options again.

### Rationale

The invoking shell has already removed its own quoting by the time
`make` receives the arguments. Encoding each definition in `MAKEFLAGS`
keeps a value containing blanks together when a child reads it. Passing
the evaluated value of `SAVED` also prevents the child from evaluating
the original expression against the final value of `SOURCE`.

## Parallel builds

With `-j N`, the running `make` has one job slot. Each additional concurrent
target needs a token from a shared pipe. The pipe holds at most `N - 1`
tokens, capped at the pipe's atomic write size (`_PC_PIPE_BUF`) minus one.
If that size is unavailable, the calculation uses `_POSIX_PIPE_BUF`.
Recursive invocations receive the original requested `-j` value.

When a pool exists, a command with a `+` prefix or an expansion of `MAKE`
inherits its pipe descriptors. The private `_MAKE_JOB_PIPE` environment
variable identifies those descriptors and the job limit. A child using
the same inherited limit shares the pool. Specifying `-j` explicitly
starts a fresh pool even if the value is unchanged. Ordinary commands
receive no descriptors from this pool.

A `.WAIT` barrier applies only within its own declaration. In this example
`report` must wait for `unit` and `integration`. The second rule allows
`lint` to proceed independently.

```makefile
all: unit integration .WAIT report
all: lint
```

`.WAIT` is omitted from `$^`, `$+` and `$?`. A `.NOTPARALLEL` declaration
serializes the current build while preserving the job limit for children.

### Rationale

A shared pool lets recursive builds respect one job limit. Capping the
number of tokens leaves room to return a token on systems where reading
one byte from a full pipe does not immediately make it writable.

## Execution and output

`make` compares modification times to nanosecond precision. Equal times
alone do not trigger a rebuild. When all requested targets are current
and no other updates were needed, `make` prints `No action taken.` once.

### Commands that still run

| Option | Recipe commands that execute |
| --- | --- |
| `-n` | Commands prefixed with `+`, commands that expand `MAKE` and commands needed to create or update an include |
| `-q` | Only commands prefixed with `+` |
| `-t` | Only commands prefixed with `+` |

These rules apply to [a grouped recipe](EXTENSIONS.md#running-a-recipe-in-one-shell)
as a single command. A dry run can therefore change files. A `!=`
assignment also runs its shell command while the makefile is being read.

Command echoes have no extra leading tab. A touch is reported as
`touch filename` unless silenced. With `-t` a missing target with no
commands or prerequisites can be created. A grouping target with
prerequisites and no commands is skipped, as are phony targets.

### Inspecting a build

`-p` prints macro definitions followed by rules in makefile syntax on
standard output. Exported macros appear with their usual definitions.
The listing omits [`export` directives](EXTENSIONS.md#exporting-macros).
Execution continues unless another option suppresses it.

As in `MAKEFLAGS`, `$()` protects leading blanks and `$$` preserves literal
dollar signs in immediate values. Rule headers retain their spelling
after expansion. An exposed `#` introduced by expansion is printed as
`"#"` to preserve the name and any pattern placeholder when read back.

The listing can include values inherited from the environment. Review
it before sharing. For an explanation of rule selection and timestamp
comparisons, use [`-d`](EXTENSIONS.md#debugging-builds).

Diagnostics go to standard error. Messages use the current locale and
the `make` message catalog, with English defaults. Normal completion
returns zero. With `-q`, status 1 reports an out-of-date build. Errors
return status 2.

### Interruptions

When [interruption cleanup](https://pubs.opengroup.org/onlinepubs/9799919799/utilities/make.html#tag_20_76_09)
applies, `make` removes a target only if the recipe created it or changed
its modification time. Directories, phony targets and precious targets
are protected. For an archive member, `make` uses `ar -d` to remove just
that member. It reports each removal on standard error as
`make: removed 'name'` and re-raises the signal.

[Project overview](../README.md) · [Extensions](EXTENSIONS.md)
