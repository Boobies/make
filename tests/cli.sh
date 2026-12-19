set -eu
make=$1
unset MAKEFLAGS
work=${TMPDIR:-/tmp}/make-check-$$
mkdir -m 700 "$work"
trap 'rm -rf "$work"' EXIT
cd "$work"
export LC_ALL=C

cat > Makefile <<'MAKEFILE'
.POSIX:
include generated.mk
-include missing.mk
all: result
result: source
	@printf '%s\n' '$(MESSAGE):$^:$@' > $@
# A comment can separate commands in a recipe.
	@printf '%s\n' done >> $@
generated.mk:
	@printf '%s\n' 'MESSAGE = from-include' > $@
MAKEFILE
printf '%s\n' data > source
"$make" -r
printf '%s\n' 'from-include:source:result' done > expected
cmp expected result
"$make" -r result > output
printf '%s\n' 'No action taken.' > expected
cmp expected output
touch -r result source
"$make" -r result > output
cmp expected output

# Preserve backslash-newline in a recipe but fold it in a definition.
cat > continuations <<'MAKEFILE'
.POSIX:
VARIABLE = WORDS.txt
$(VARIABLE:.txt=)\
    ::= first\
          second
all: ; @printf '%s\n' '$(WORDS)' 'one\
	two' > actual
	@printf '%s\n' 'three\
	four' >> actual
MAKEFILE
"$make" -r -f continuations
printf '%s\n' 'first second' 'one\' 'two' 'three\' 'four' > expected
cmp expected actual

# In all six makefile assignments the first # ends the value, even
# inside quotes. The shell still sees quotes in commands and recipes.
cat > comments <<'MAKEFILE'
.POSIX:
DELAYED = "one# ignored"
IMMEDIATE ::= "two# $(unclosed
ESCAPED :::= "three# $(unclosed
CONDITIONAL ?= "four# ignored"
APPENDED = before
APPENDED += "five# ignored"
CAPTURED != printf '%s' '"'# $(unclosed
HASH != printf '\043'
EXPANDED ::= "six$(HASH)seven"
all:
	@printf '%s\n' '$(DELAYED)' '$(IMMEDIATE)' '$(ESCAPED)' '$(CONDITIONAL)' > actual
	@printf '%s\n' '$(APPENDED)' '$(CAPTURED)' '$(EXPANDED)' '$(ARG)' "a # b" >> actual
MAKEFILE
"$make" -r -f comments 'ARG="eight#nine"'
printf '%s\n' '"one' '"two' '"three' '"four' 'before "five' '"' '"six#seven"' '"eight#nine"' 'a # b' > expected
cmp expected actual

# Re-read a piped primary makefile after creating its include.
cat <<'MAKEFILE' | "$make" -r -f - from-stdin
.POSIX:
include piped.mk
from-stdin:
	@printf '%s\n' '$(PIPED)' > actual
piped.mk:
	@printf '%s\n' 'PIPED = replayed' > $@
MAKEFILE
printf '%s\n' replayed > expected
cmp expected actual

mkdir parts
printf '%s\n' 'PARTS += a' > parts/a.mk
printf '%s\n' 'PARTS += b' > parts/b.mk
cat > wild <<'MAKEFILE'
.POSIX:
include parts/*.mk
out:
	@printf '%s\n' '$(PARTS)' > actual
MAKEFILE
"$make" -r -f wild
printf '%s\n' 'a b' > expected
cmp expected actual

cat > inference <<'MAKEFILE'
.POSIX:
.SUFFIXES: .in .out
.in.out:
	@printf '%s\n' '$<:$*:$@:$^' > $@
MAKEFILE
touch sample.in
"$make" -r -f inference sample.out
printf '%s\n' 'sample.in:sample:sample.out:sample.in' > expected
cmp expected sample.out

cat > modes <<'MAKEFILE'
.POSIX:
bad:
	@false; printf 'unreachable\n' > wrong
good:
	@printf 'ran\n' > $@
MAKEFILE
if "$make" -r -k -f modes bad good 2>error; then exit 1; fi
test -s error
test ! -e wrong
test -f good
rm good
"$make" -r -n -f modes good > output
test -s output
test ! -e good
if "$make" -r -q -f modes good; then exit 1; else test "$?" -eq 1; fi
"$make" -r -t -f modes good > output
test -f good
test ! -s good

# A redefinition updates the exported value using the recipe's expansion time.
cat > environment <<'MAKEFILE'
.POSIX:
INHERITED = $(OTHER)
OTHER = changed
LOCAL_ONLY = local
all:
	@printf '%s\n' '$(INHERITED)' "$$INHERITED" "$${LOCAL_ONLY-unset}" > actual
MAKEFILE
unset LOCAL_ONLY
INHERITED=initial "$make" -r -f environment
printf '%s\n' changed changed unset > expected
cmp expected actual
INHERITED=initial "$make" -er -f environment
printf '%s\n' initial initial unset > expected
cmp expected actual
INHERITED=initial "$make" -er -f environment INHERITED=argument
printf '%s\n' argument argument unset > expected
cmp expected actual

# The command interpreter follows the macro even when SHELL was inherited.
cat > interpreter <<'SH'
#!/bin/sh
printf '%s\n' "$SHELL" > shell-env
exec sh "$@"
SH
chmod +x interpreter
cat > use-shell <<'MAKEFILE'
.POSIX:
SHELL = ./interpreter
all:
	@printf '%s\n' '$(SHELL)' > shell-macro
MAKEFILE
SHELL=from-environment "$make" -r -f use-shell
test "$(cat shell-env)" = from-environment
test "$(cat shell-macro)" = ./interpreter

# Capture the command argument before a shell interprets it. The target
# and prerequisite contain # supplied by expansion. Both recipe forms
# pass the full command to the selected interpreter.
cat > record-shell <<'SH'
#!/bin/sh
for arg do command=$arg; done
printf '%s\n' "$command" >> shell-input
SH
chmod +x record-shell
printf '%s\n' '#' > hashtag.txt
cat > hashes <<'MAKEFILE'
.POSIX:
SHELL = ./record-shell
HASHTAG != cat hashtag.txt
var = item
$(HASHTAG): $(var:%=%$(HASHTAG)foo) ; @echo $(var:%=%#foo)
	@echo hello $(HASHTAG) world
	@echo '$@' '$<' # literal
item$(HASHTAG)foo: ;
MAKEFILE
"$make" -r -f hashes
printf '%s\n' 'echo item#foo' 'echo hello # world' "echo '\#' 'item\#foo' # literal" > expected
cmp expected shell-input

# Internal macros escape decoded names independently of SHELL. Ordinary
# macro text retains its quotation, including in substitutions.
cat > spellings <<'MAKEFILE'
SHELL = ./record-shell
FILE ::= "a \" name".c
"say \" # 100%-ready": $(FILE) main.c
	@run $@ $< $^
	@run $(FILE:.c=.o) $(^:.c=.o)
$(FILE) main.c: ;
MAKEFILE
: > shell-input
"$make" -r -f spellings
cat > expected <<'COMMANDS'
run say\ \"\ \#\ 100%-ready a\ \"\ name.c a\ \"\ name.c main.c
run "a \" name".o a\ \"\ name.o main.o
COMMANDS
cmp expected shell-input

# The child recovers the original immediate value even after a redefinition.
cat > parent <<'MAKEFILE'
.POSIX:
all:
	@$(MAKE) -f child all
MAKEFILE
cat > child <<'MAKEFILE'
.POSIX:
all:
	@printf '%s\n' "$(CAPTURED)" '$(SOURCE)' > actual
MAKEFILE
"$make" -r -f parent 'SOURCE=one two' 'CAPTURED::=$(SOURCE)' 'SOURCE=three'
printf '%s\n' 'one two' three > expected
cmp expected actual

# Re-read just the printed definitions. Preserve leading blanks and
# dollars in immediate values while keeping delayed references live.
cat > print-values <<'MAKEFILE'
SNAPSHOT ::= $()  total$$5 $$(LATER)
REFERENCE = $(LATER)
LATER = initial
print-values-only: ;
MAKEFILE
"$make" -rp -f print-values > output
grep -E '^(SNAPSHOT|REFERENCE) ' output > reread
cat >> reread <<'MAKEFILE'
LATER = changed
all:
	@printf '<%s>\n' '$(SNAPSHOT)' '$(REFERENCE)' > actual
MAKEFILE
"$make" -r -f reread
printf '%s\n' '<  total$5 $(LATER)>' '<changed>' > expected
cmp expected actual

# Under -q and -t a MAKE reference alone must not force execution.
cat > forced <<'MAKEFILE'
.POSIX:
.PHONY: one
one:
	@printf '%s\n' '$(MAKE)' > forbidden
	+@printf '%s\n' forced > allowed
MAKEFILE
if "$make" -r -q -f forced; then exit 1; else test "$?" -eq 1; fi
test -s allowed
test ! -e forbidden
rm allowed
"$make" -r -t -f forced
test -s allowed
test ! -e forbidden
test ! -e one

# Resolve CURDIR like pwd -L, including the inherited variable and -e.
mkdir 'physical$dir'
ln -s 'physical$dir' logical
cat > 'physical$dir/Makefile' <<'MAKEFILE'
.POSIX:
all:
	@printf '%s\n' '$(CURDIR)' "$$CURDIR" > actual
MAKEFILE
(
    cd -L logical
    CURDIR=ignored "$make" -r
    printf '%s\n' "$PWD" "$PWD" > expected
    cmp expected actual
    CURDIR=override "$make" -er
    printf '%s\n' override override > expected
    cmp expected actual
    PWD="$PWD/." CURDIR=ignored "$make" -r
    physical=$(pwd -P)
    printf '%s\n' "$physical" "$physical" > expected
    cmp expected actual
)

# A directory supplied by make can contain blanks and a literal percent.
# Both the target and its prerequisite expand CURDIR inside quotation.
mkdir '100% ready'
cat > '100% ready/Makefile' <<'MAKEFILE'
.POSIX:
"$(CURDIR)/result": "$(CURDIR)/source"
	@cp $< $@
MAKEFILE
(
    cd '100% ready'
    printf '%s\n' source > source
    "$make" -r
    cmp source result
)

# Rules for archive members receive the archive and member separately.
cat > library <<'MAKEFILE'
.POSIX:
.SUFFIXES: .c .a
.c.a:
	@printf '%s\n' '$@:$%:$*:$<:$^' > actual
MAKEFILE
touch member.c
"$make" -r -f library 'lib.a(member.o)'
printf '%s\n' 'lib.a:member.o:member:member.c:member.c' > expected
cmp expected actual

# Check the host archive's long member names without extracting the members.
long_name=long-name-for-an-archive-member.o
printf '%s\n' member > "$long_name"
ar -rc archive.a "$long_name"
rm "$long_name"
"$make" -rq -f /dev/null "archive.a($long_name)" > output
test ! -e "$long_name"

# Test SCCS lookup independently of the installed SCCS utilities.
mkdir SCCS
cat > sccs-rules <<'MAKEFILE'
.POSIX:
.SCCS_GET:
	@printf 'retrieved\n' > $@
MAKEFILE
touch SCCS/s.tracked
PROJECTDIR= "$make" -r -f sccs-rules tracked
test "$(cat tracked)" = retrieved
printf '%s\n' writable > tracked
touch -t 200001010000 tracked
PROJECTDIR= "$make" -r -f sccs-rules tracked > output
test "$(cat tracked)" = writable

# SCCS names are escaped only when supplied to recipes.
touch 'SCCS/s.history file.c'
cat > quoted-sccs <<'MAKEFILE'
.SCCS_GET:
	@printf '%s\n' '$@' '$<' '$^' > actual
	@printf 'retrieved\n' > $@
MAKEFILE
PROJECTDIR= "$make" -r -f quoted-sccs 'history file.c'
printf '%s\n' 'history\ file.c' 'SCCS/s.history\ file.c' 'SCCS/s.history\ file.c' > expected
cmp expected actual
test "$(cat 'history file.c')" = retrieved

# Preserve the target's directory in SCCS searches. Capture the three
# arguments after the shell has consumed the escapes.
cat > history <<'MAKEFILE'
.POSIX:
.SCCS_GET:
	@printf '%s\n' $@ $< $^ > history-names
	@cat $< > history-content
.SUFFIXES: .c~ .o
.c~.o:
	@printf '%s\n' $@ $< $^ > history-names
	@cat $< > history-content
unrelated:
MAKEFILE
mkdir -p dir/SCCS project/dir/SCCS project/SCCS
echo adjacent > dir/s.file
echo local > dir/SCCS/s.file
echo flat > project/SCCS/s.file
echo nested > project/dir/SCCS/s.file
echo suffix > 'project/dir/SCCS/s.some file.c'
check_history()
{
    PROJECTDIR=$1 "$make" -r -f history "$2"
    printf '%s\n' "$2" "$3" "$3" > expected
    cmp expected history-names
    test "$(cat history-content)" = "$4"
}
check_history ./project dir/file dir/s.file adjacent
rm dir/s.file
check_history '' dir/file dir/SCCS/s.file local
check_history ./project dir/file ./project/dir/SCCS/s.file nested
check_history "$PWD/project/" dir/file "$PWD/project/dir/SCCS/s.file" nested
check_history ./project 'dir/some file.o' './project/dir/SCCS/s.some file.c' suffix
for spelling in '"dir/file"' '"dir"/"file"' '"dir/f"ile' 'd"ir/fi"le'; do
    printf 'goal: %s\n' "$spelling" > request
    PROJECTDIR=./project "$make" -r -f history -f request goal
    printf '%s\n' dir/file ./project/dir/SCCS/s.file ./project/dir/SCCS/s.file > expected
    cmp expected history-names
    test "$(cat history-content)" = nested
done

# Explicit prerequisite dates can make an inferred target stale.
cat > dates <<'MAKEFILE'
.POSIX:
.SUFFIXES: .c .o
.c.o:
	@printf '%s\n' '$<:$?:$+' > actual
thing.o: header
MAKEFILE
touch -t 200001010000 thing.c
touch -t 200101010000 thing.o
touch -t 200201010000 header
"$make" -r -f dates thing.o
printf '%s\n' 'thing.c:header:header thing.c' > expected
cmp expected actual

expect_error()
{
    if "$make" "$@" > output 2> error; then
        exit 1
    else
        test "$?" -gt 1
        test -s error
    fi
}
expect_error -f modes good VALUE=late
expect_error -f modes -f modes
expect_error -f modes -j 0
expect_error -f modes -j -3
expect_error -f modes '@=invalid'

# Quotes and dollars from PROJECTDIR must reach the shell as filename data.
for project in './pro"jec"t' './pro"ject' "./joe's files" './cost$5-$$'; do
    mkdir -p "$project/dir/SCCS"
    echo literal > "$project/dir/SCCS/s.file"
    check_history "$project" dir/file "$project/dir/SCCS/s.file" literal
    PROJECTDIR=$project "$make" -r -f history unrelated
done
echo adjacent > dir/s.file
check_history './pro"jec"t' dir/file dir/s.file adjacent

# A literal quote in the directive enables quotation. Keep expansion
# active inside quotes and use the decoded path for delayed remaking.
mkdir 'generated files'
cat > quoted-include <<'MAKEFILE'
.POSIX:
DIR = generated files
include "$(DIR)/defs #1.mk" # "discarded
-include "$(DIR)/missing file.mk"
all:
	@printf '%s\n' '$(RESULT)' > actual
"generated files"/"defs #1".mk:
	@printf '%s\n' 'RESULT = generated' > $@
MAKEFILE
"$make" -r -f quoted-include
test "$(cat actual)" = generated
test -f 'generated files/defs #1.mk'

# With no quote before expansion, every blank separates fields. The
# double quotes in the expansion are part of the two filenames.
printf '%s\n' 'NAMES = first' > '"left'
printf '%s\n' 'NAMES += second' > 'right"'
cat > include-fields <<'MAKEFILE'
FILES = "left right"
include $(FILES) # "only in the comment"
all: ; @echo '$(NAMES)' > actual
MAKEFILE
"$make" -r -f include-fields
test "$(cat actual)" = 'first second'

# Preserve quoted wildcard characters, expand the unquoted ones and
# treat glob results (even an unmatched double quote) as literal names.
mkdir 'fragments [1]' fragments1
printf '%s\n' 'PARTS = wrong' > fragments1/wrong.mk
printf '%s\n' 'PARTS = one' > 'fragments [1]/a b.mk'
printf '%s\n' 'PARTS += two' > 'fragments [1]/c"d.mk'
printf '%s\n' 'PARTS += three' > 'fragments [1]/*.inc'
printf '%s\n' 'PARTS += wrong' > 'fragments [1]/other.inc'
cat > include-globs <<'MAKEFILE'
include "fragments [1]"/*.mk "fragments [1]/*.inc"
all: ; @echo '$(PARTS)' > actual
MAKEFILE
"$make" -r -f include-globs
test "$(cat actual)" = 'one two three'

# A wildcard match containing a double quote can have a remake rule.
mkdir fragments
touch 'fragments/one"two.mk'
cat > wildcard-quotes <<'MAKEFILE'
include fragments/*.mk
all: ; @echo '$(RESULT)' > actual
"fragments/one\"two.mk": source-newer
	@printf '%s\n' 'RESULT = remade' > $@
MAKEFILE
touch -t 200001010000 'fragments/one"two.mk'
touch source-newer
"$make" -r -f wildcard-quotes
test "$(cat actual)" = remade

# Recheck an always-outdated include after a restart. Stop on stable content.
cat > converge <<'MAKEFILE'
.POSIX:
include steps.mk
.PHONY: steps.mk
all:
	@printf '%s\n' '$(STEP)' > actual
steps.mk:
	@printf '%s\n' checked >> steps.log
	@case '$(STEP)' in '') echo 'STEP = first' ;; *) echo 'STEP = second' ;; esac > $@
MAKEFILE
"$make" -r -f converge
test "$(cat actual)" = second
test "$(wc -l < steps.log)" -eq 3

# Alternating changes must terminate before any goal is run.
cat > cycle <<'MAKEFILE'
.POSIX:
include toggle.mk
.PHONY: toggle.mk
all:
	@touch premature
toggle.mk:
	@case '$(TOGGLE)' in first) echo 'TOGGLE = second' ;; *) echo 'TOGGLE = first' ;; esac > $@
MAKEFILE
expect_error -r -f cycle
test ! -e premature

# Reusing a FIFO after remaking its include must use the original bytes.
mkfifo primary
cat > primary <<'MAKEFILE' &
.POSIX:
include fifo.mk
all:
	@printf '%s\n' '$(REPLAY)' > actual
fifo.mk:
	@printf '%s\n' 'REPLAY = fifo' > $@
MAKEFILE
writer=$!
"$make" -r -f primary
wait "$writer"
test "$(cat actual)" = fifo

# Test inherited flags in both formats, and the override order of -k and -S.
rm good
if MAKEFLAGS=rk "$make" -S -f modes bad good 2> error; then exit 1; fi
test ! -e good
if MAKEFLAGS="-r -S" "$make" -k -f modes bad good 2> error; then exit 1; fi
test -s good
cat > quoted <<'MAKEFILE'
.POSIX:
all:
	@printf '%s\n' '$(WORDS)' '$(PATHS)' > actual
MAKEFILE
MAKEFLAGS="-r WORDS='a b' PATHS=\"c d\"" "$make" -f quoted
printf '%s\n' 'a b' 'c d' > expected
cmp expected actual

# Grow the target index several times. Revisit names declared before
# growth and share them between parents without sharing $^ membership.
cat > many <<'MAKEFILE'
all: group "two names" .WAIT
group: t17 two" "names t17
	@printf '%s\n' '$^' '$+' > group-lists
"two names": ;
MAKEFILE
awk 'BEGIN {
    for (i = 1; i <= 512; i++) {
        print "all: t" i
        print "t" i ": ;"
    }
}' >> many
cat >> many <<'MAKEFILE'
all: t1 two" "names t512
	@printf '%s\n' '$^' '$+' > all-lists
MAKEFILE
"$make" -r -j3 -f many
printf '%s\n' 't17 two\ names' 't17 two\ names t17' > expected
cmp expected group-lists
list=$(awk 'BEGIN { for (i = 1; i <= 512; i++) printf " t%d", i }')
printf '%s\n' 'group two\ names'"$list" 'group two\ names'"$list"' t1 two\ names t512' > expected
cmp expected all-lists

# Both branches depend on the same target. They must overlap before the
# barrier and finish before the right side is allowed to start.
cat > parallel <<'MAKEFILE'
.POSIX:
.SUFFIXES: .out
all.out: left right .WAIT last left
	@printf '%s\n' '$<:$*:$^:$+' > actual
left right: shared
	@touch $@.started
	@i=0; until test -f left.started && test -f right.started; do i=$$((i+1)); test "$$i" -le 5; sleep 1; done
	@touch $@.finished
shared:
	@echo ran >> log
last:
	@test -f left.finished && test -f right.finished
MAKEFILE
"$make" -r -j2 -f parallel
test "$(cat log)" = ran
printf '%s\n' 'left:all:left right last:left right last left' > expected
cmp expected actual

# An interrupted recipe may leave a partially written regular file.
cat > interrupted <<'MAKEFILE'
.POSIX:
damaged: trigger
	@printf changed > $@; kill -TERM $$PPID
preserved: trigger
	@kill -TERM $$PPID
.PRECIOUS: protected
protected: trigger
	@printf changed > $@; kill -TERM $$PPID
trigger:
MAKEFILE
touch -t 200001010000 damaged preserved protected
for file in damaged preserved protected; do
    if { "$make" -r -f interrupted "$file" 2> error; } 2> signal-status; then exit 1; fi
    if test "$file" = damaged; then
        test ! -e "$file"
        grep -F "removed 'damaged'" error > /dev/null
    else
        test -f "$file"
    fi
done

# Stat, -t, and interrupted-target cleanup all use decoded pathnames.
cat > quoted-actions <<'MAKEFILE'
"has \" quote".out: ; @touch wrong-action
"broken file": ; @printf changed > $@; kill -TERM $$PPID
MAKEFILE
"$make" -rt -f quoted-actions 'has " quote.out' > output
test -f 'has " quote.out'
test ! -f '"has \" quote".out'
test ! -e wrong-action
"$make" -rq -f quoted-actions 'has " quote.out' > output
if { "$make" -r -f quoted-actions 'broken file' 2> error; } 2> signal-status; then exit 1; fi
test ! -e 'broken file'
grep -F "removed 'broken file'" error > /dev/null

# Relative includes use the process working directory, including names
# beginning with '='. An include directive takes precedence over an assignment.
mkdir nested
printf '%s\n' 'V = nested' > nested/=value
printf '%s\n' 'V = current' > =value
cat > nested/source <<'MAKEFILE'
.POSIX:
include =value
all:
	@echo $(V) > actual
MAKEFILE
"$make" -r -f nested/source
test "$(cat actual)" = current

printf '%s\n' '.POSIX:' '-include "missing' 'out:' > malformed
expect_error -r -f malformed
printf '%s\n' '.POSIX:' 'include ""' 'out:' > malformed
expect_error -r -f malformed
printf '%s\n' '.POSIX:' 'EMPTY =' 'include $(EMPTY)' 'out:' > malformed
expect_error -r -f malformed
printf '%s\n' '.POSIX:' '-include foo\' 'bar' 'out:' > malformed
expect_error -r -f malformed
printf '%s\n' '.POSIX:' 'PREV = a\' 'include =value' 'out:' > malformed
expect_error -r -f malformed
printf '%s\n' '.POSIX:' 'include dangling.mk' 'out:' > malformed
printf '%s\n' 'END = a\' > dangling.mk
expect_error -r -f malformed

# The primary makefile is at depth zero. Sibling files at the limit
# each have depth 16, including an optional include that exists.
i=0
while test "$i" -lt 15; do
    next=$((i + 1))
    printf 'include depth%d\n' "$next" > "depth$i"
    i=$next
done
printf '%s\n' 'include depth16' '-include sibling16' > depth15
printf '%s\n' '-include absent-at-limit' 'deep:;@echo $(SIBLING) > actual' > depth16
printf '%s\n' 'SIBLING = reached' > sibling16
"$make" -r -f depth0
test "$(cat actual)" = reached

# An existing seventeenth file exceeds the limit even when it is empty.
: > depth17
for directive in include -include; do
    printf '%s depth17\n' "$directive" > depth16
    expect_error -r -f depth0
    grep -F 'depth16:1:' error >/dev/null
    grep -F 'depth17' error >/dev/null
    grep -F 'include nesting limit of 16' error >/dev/null
done

# An active file can re-enter itself by name or by a hard link. The
# updated macros in each invocation eventually select a different file.
cat > recursive-main <<'MAKEFILE'
.POSIX:
VISITS ::=
NEXT_x = recursive.mk
NEXT_xx = alias.mk
NEXT_xxx = leaf.mk
include recursive.mk
all: ; @echo "$(VISITS) $(LEAF)" > actual
MAKEFILE
cat > recursive.mk <<'MAKEFILE'
VISITS ::= $(VISITS)x
include $(NEXT_$(VISITS))
MAKEFILE
ln recursive.mk alias.mk
printf '%s\n' 'LEAF = done' > leaf.mk
"$make" -r -f recursive-main
test "$(cat actual)" = 'xxx done'

# Unbounded recursion fails only after the primary and 16 nested parses.
cat > self.mk <<'MAKEFILE'
MARK != echo visit >> visits
include self.mk
MAKEFILE
expect_error -r -f self.mk
test "$(wc -l < visits)" -eq 17
grep -F 'self.mk:2:' error >/dev/null
grep -F 'include nesting limit of 16' error >/dev/null

# A portable macro name may begin with a hyphen after the option delimiter.
cat > child <<'MAKEFILE'
.POSIX:
all:
	@echo '$(-VALUE)' > actual
MAKEFILE
"$make" -r -f parent -- '-VALUE=passed to child'
test "$(cat actual)" = 'passed to child'

# Updating MAKEFLAGS affects subsequent environments without changing the
# options of the running make. The child alone observes the new dry run.
cat > flag-parent <<'MAKEFILE'
.POSIX:
MAKEFLAGS = $(NEXT)
NEXT = -rn
OBSERVED != printf '%s' "$$MAKEFLAGS"
all:
	@echo '$(MAKEFLAGS) $(OBSERVED)' "$$MAKEFLAGS" > actual
	@$(MAKE) -f flag-child
MAKEFILE
cat > flag-child <<'MAKEFILE'
.POSIX:
out:
	@touch suppressed
MAKEFILE
"$make" -f flag-parent > output
test "$(cat actual)" = '-rn -rn -rn'
test "$(cat output)" = 'touch suppressed'
test ! -e suppressed
MAKEFLAGS='@=invalid' expect_error -f flag-parent

# Interruption while adding one member must preserve all other members.
cat > interrupted-archive <<'MAKEFILE'
.POSIX:
archive.a(new.o):
	@ar -r $@ $%; kill -TERM $$PPID
MAKEFILE
printf '%s\n' new > new.o
if { "$make" -r -f interrupted-archive 2> error; } 2> signal-status; then exit 1; fi
grep -F "removed 'archive.a(new.o)'" error > /dev/null
test "$(ar -t archive.a)" = "$long_name"

# Exactly sixteen restarts may converge. A seventeenth is a diagnostic.
cat > limit <<'MAKEFILE'
.POSIX:
include counter.mk
.PHONY: counter.mk
all:
	@echo $(COUNT) > count-result
counter.mk:
	@if test "$(COUNT)" -lt "$(LIMIT)"; then echo "COUNT = $$(( $(COUNT) + 1 ))" > $@; fi
MAKEFILE
printf '%s\n' 'COUNT = 0' > counter.mk
"$make" -r -f limit LIMIT=16
test "$(cat count-result)" = 16
rm count-result
printf '%s\n' 'COUNT = 0' > counter.mk
expect_error -r -f limit LIMIT=17
grep -F '16 restarts' error > /dev/null
test ! -e count-result

# A very large requested limit used to fill the pipe and prevent token returns.
# A recursive make must still see the original limit.
cat > large-limit <<'MAKEFILE'
.POSIX:
all: first second
first:
	@$(MAKE) -f nested-limit
second:
	@:
MAKEFILE
cat > nested-limit <<'MAKEFILE'
.POSIX:
all:
	@echo "$$MAKEFLAGS" > inherited-limit
MAKEFILE
"$make" -r -j1000000 -f large-limit
grep -F -e '-j 1000000' inherited-limit > /dev/null

# Touch a missing empty rule, but skip a grouping rule and a phony target.
cat > touches <<'MAKEFILE'
.POSIX:
.PHONY: always
group: empty-rule always
empty-rule:
always:
	@echo should-be-skipped
MAKEFILE
"$make" -r -t -f touches group > output
test -f empty-rule
test ! -e always
test ! -e group
test "$(cat output)" = 'touch empty-rule'

# Replacing MAKEFLAGS on the command line changes the base for children.
# The current make still sees its inherited -i. Command-line definitions win.
cat > replace-parent <<'MAKEFILE'
.POSIX:
all:
	@false
	@printf '%s\n' '$(MAKEFLAGS)' > macro-flags
	@printf '%s\n' "$$MAKEFLAGS" > env-flags
	@$(MAKE) -f replace-child all
MAKEFILE
cat > replace-child <<'MAKEFILE'
.POSIX:
all:
	printf '%s\n' '$(CHILD_BASE)' '$(WINNER)' '$(OLD_FLAG_ONLY)' > actual
MAKEFILE
unset OLD_FLAG_ONLY
MAKEFLAGS='-i OLD_FLAG_ONLY=discard' "$make" -rS -f replace-parent \
    'MAKEFLAGS=-sk CHILD_BASE=assigned WINNER=base' WINNER=argument > output
cmp macro-flags env-flags
test ! -s output
printf '%s\n' assigned argument '' > expected
cmp expected actual
grep -F -e '-Srs' env-flags > /dev/null
