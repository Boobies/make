set -eu
make=$1
unset MAKEFLAGS
work=${TMPDIR:-/tmp}/make-export-$$
mkdir -m 700 "$work"
trap 'rm -rf "$work"' EXIT
cd "$work"
export LC_ALL=C

# A tabbed export in a recipe belongs to the shell.
cat > rules <<'MAKEFILE'
all:
	export MARK=ordinary; printf '%s\n' "$$MARK"
MAKEFILE
test "$("$make" -rs -f rules)" = ordinary

# Column one and a following blank distinguish the directive from an
# assignment or target. A tab is a blank, too.
unset EX_ONE EX_TWO EX_PRIVATE
cat > rules <<'MAKEFILE'
export=ordinary
EX_ONE = one
export	EX_ONE
export:
	@printf '%s\n' '$(export)' "$$EX_ONE"
MAKEFILE
"$make" -r -f rules export > output
printf '%s\n' ordinary one > expected
cmp expected output

# With leading space, the usual assignment and rule syntax applies.
cat > rules <<'MAKEFILE'
 export = defined
 export other:
	@printf '%s/%s\n' '$@' '$(export)'
MAKEFILE
test "$("$make" -r -f rules other)" = other/defined

# A recursive make imports exports from the environment. It can override
# them in its own makefile unless -e gives the environment precedence.
cat > rules <<'MAKEFILE'
EX_ONE = one two
EX_TWO = parent
EX_PRIVATE = local
export EX_ONE EX_TWO
all:
	@$(MAKE) -f child
MAKEFILE
cat > child <<'MAKEFILE'
EX_TWO = child
all:
	@printf '%s\n' '$(EX_ONE)' '$(EX_TWO)' "$$EX_TWO" "$${EX_PRIVATE-absent}" "$$MAKEFLAGS"
MAKEFILE
"$make" -r -f rules > output
printf '%s\n' 'one two' child child absent -r > expected
cmp expected output
"$make" -er -f rules > output
printf '%s\n' 'one two' parent parent absent -er > expected
cmp expected output

# Explicit export follows ordinary macro precedence.
cat > rules <<'MAKEFILE'
EX_ONE = local
export EX_ONE
all: ; @printf '%s\n' "$$EX_ONE"
MAKEFILE
test "$(EX_ONE=initial "$make" -r -f rules)" = local
test "$(EX_ONE=initial "$make" -er -f rules)" = initial
test "$(EX_ONE=initial "$make" -er -f rules EX_ONE=argument)" = argument
test "$(MAKEFLAGS='EX_ONE=flags' "$make" -r -f rules)" = flags

# Regenerating an include drops its original export on the next pass.
cat > generated.mk <<'MAKEFILE'
EX_ONE = first
export EX_ONE
REBUILD = force
MAKEFILE
cat > rules <<'MAKEFILE'
include generated.mk
all: ; @printf '%s\n' "$${EX_ONE-absent}"
generated.mk: $(REBUILD)
	@test "$$EX_ONE" = first
	@printf '%s\n' 'EX_ONE = second' > $@
.PHONY: force
MAKEFILE
test "$("$make" -r -f rules)" = absent

# Names expand when the directive is read. A declaration does not define
# a macro or freeze its value. Only later commands see it.
unset EX_EMPTY EX_MISSING EX_FIXED
cat > rules <<'MAKEFILE'
.POSIX:
EX_NAMES = ONE TWO
BASE = before
EX_ONE = $(BASE)
EX_FIXED ::= $(BASE)
BEFORE != printf '%s' "$${EX_ONE-absent}"
export $(EX_NAMES:%=EX_%) \
	EX_FIXED EX_EMPTY EX_MISSING # skip $(unclosed
export EX_TWO EX_ONE
EX_NAMES = PRIVATE
EX_PRIVATE = local
DURING != printf '%s/%s' "$$EX_ONE" "$${EX_TWO-absent}"
EX_TWO ?= first
EX_TWO += second
EX_EMPTY =
BASE = after
all:
	@printf '%s\n' '$(BEFORE)' '$(DURING)' "$$EX_ONE" "$$EX_TWO" "$$EX_FIXED" \
	    "<$${EX_EMPTY-absent}>" "$${EX_MISSING-absent}" "$${EX_PRIVATE-absent}"
MAKEFILE
"$make" -r -f rules > output
printf '%s\n' absent before/absent after 'first second' before '<>' absent absent > expected
cmp expected output

# Exporting a defined or undefined name leaves the -p listing unchanged.
printf '%s\n' 'EX_ONE = value' 'all: ; @:' > rules
"$make" -rp -f rules > expected
printf '%s\n' 'export EX_ONE EX_MISSING' >> rules
"$make" -rp -f rules > actual
cmp expected actual

# Each job gets its own expansion. Literal dollars in an immediate
# value reach the environment without another round of expansion.
cat > rules <<'MAKEFILE'
EX_ONE = $@/$<
EX_TWO ::= a $$dollar
export EX_ONE EX_TWO
all: a b
a: x
b: y
a b:
	@printf '%s\n' "$$EX_ONE" "$$EX_TWO" > $@
x y: ;
MAKEFILE
"$make" -rj2 -f rules
printf '%s\n' a/x 'a $dollar' > expected
cmp expected a
printf '%s\n' b/y 'a $dollar' > expected
cmp expected b

# An export for a command must not redirect make's own SCCS search.
unset PROJECTDIR
mkdir SCCS
touch SCCS/s.tracked
cat > rules <<'MAKEFILE'
PROJECTDIR = elsewhere
export PROJECTDIR
CHECK != printf '%s' "$$PROJECTDIR"
.SCCS_GET:
	@printf '%s/%s\n' '$(CHECK)' "$$PROJECTDIR"
MAKEFILE
test "$("$make" -r -f rules tracked)" = elsewhere/elsewhere

# An explicit request passes SHELL and MAKEFLAGS, including an empty
# MAKEFLAGS. Assigning SHELL alone keeps the inherited variable intact.
# Only recipes use the selected interpreter, including after export.
cat > interpreter <<'SH'
#!/bin/sh
printf '%s\n' "$SHELL" >> calls
exec sh "$@"
SH
chmod +x interpreter
cat > rules <<'MAKEFILE'
SHELL = ./interpreter
BEFORE != printf '%s/%s' "$$SHELL" "$${MAKEFLAGS-absent}"
export SHELL MAKEFLAGS
AFTER != printf '%s/%s' "$$SHELL" "$${MAKEFLAGS-absent}"
all:
	@printf '%s\n' '$(BEFORE)' '$(AFTER)' "$$SHELL/$${MAKEFLAGS-absent}" '$(SHELL)/$(MAKEFLAGS)'
MAKEFILE
SHELL=original "$make" -f rules > output
printf '%s\n' original/absent ./interpreter/ ./interpreter/ ./interpreter/ > expected
cmp expected output
SHELL=original "$make" -r -f rules > output
printf '%s\n' original/-r ./interpreter/-r ./interpreter/-r ./interpreter/-r > expected
cmp expected output
printf '%s\n' ./interpreter ./interpreter > expected
cmp expected calls

# A replacement MAKEFLAGS is passed verbatim. It cannot change this
# make's options or suppress the next command.
cat > rules <<'MAKEFILE'
export MAKEFLAGS
MAKEFLAGS = -n EX_ONE=child
all: ; @printf '%s\n' "$$MAKEFLAGS"
MAKEFILE
test "$("$make" -r -f rules)" = '-n EX_ONE=child'

# A directive takes precedence over rule and assignment syntax. Check
# that the complete field reaches macro name validation after expansion.
invalid_export()
{
    printf '%s\n' "$1" 'all: ;' > rules
    if "$make" -r -f rules EX_BAD=other: EX_ASSIGN=EX_ONE=value > output 2> error; then exit 1; fi
    grep -Fq "rules:1: invalid macro name in export directive: $2" error
}
invalid_export 'export other:' 'other:'
invalid_export 'export :' ':'
invalid_export 'export $(EX_BAD)' 'other:'
invalid_export 'export = value' '='
invalid_export 'export EX_ONE=value' 'EX_ONE=value'
invalid_export 'export $(EX_ASSIGN)' 'EX_ONE=value'
invalid_export 'export OK bad/name' 'bad/name'
invalid_export 'export @' '@'

# The keyword must be literal and the expanded list must be nonempty.
for line in 'export' 'export # empty' 'export $(EX_MISSING)' \
            ' export EX_ONE' '$(EX_WORD) EX_ONE'; do
    printf '%s\n' "$line" 'all: ;' > rules
    if "$make" -r -f rules EX_WORD=export > output 2> error; then exit 1; fi
    grep -q 'rules:1:' error
done
