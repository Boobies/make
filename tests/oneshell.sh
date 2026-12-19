set -eu
make=$1
unset MAKEFLAGS
work=${TMPDIR:-/tmp}/make-oneshell-$$
mkdir -m 700 "$work"
trap 'rm -rf "$work"' EXIT
cd "$work"
export LC_ALL=C

# Record how often the selected interpreter runs. A shell variable and
# the working directory survive across lines, and stay local to the target.
cat > shell <<'SH'
#!/bin/sh
echo invoked >> calls
exec sh "$@"
SH
chmod +x shell
mkdir sub
cat > rules <<'MAKEFILE'
.POSIX:
.ONESHELL:
SHELL = ./shell
all: part
	@test -d sub
	test -z "$$local_value"
	printf '%s\n' '$^' > $@
part: ; @local_value=ready
	cd sub
	if test "$$local_value" = ready; then
	    printf '%s\n' \
	        "$$local_value" > ../$@
	fi
MAKEFILE
unset local_value
"$make" -r -f rules > output
test ! -s output
test "$(cat part)" = ready
test "$(cat all)" = part
printf '%s\n' invoked invoked > expected
cmp expected calls

# Prefixes on later lines are shell input, including in here-documents.
# An empty expansion before the first command does not hide its prefix.
cat > rules <<'MAKEFILE'
.ONESHELL: here
EMPTY =
QUIET = @
here: ;
	$(EMPTY)
	$(QUIET)cat > $@ <<'END'
	@text
	-first
	+last
	  indented
	# a shell comment inside the data
	END
MAKEFILE
"$make" -r -f rules > output
test ! -s output
printf '%s\n' '@text' '-first' '+last' '  indented' '# a shell comment inside the data' > expected
cmp expected here

# Tabbed here-document data survives a late .ONESHELL declaration.
# A lone semicolon only denotes an empty inference recipe at its start.
printf '%%.doc:\n\t@cat > $@ <<END\n\tbefore\n\t\n\t   \n\t;\n\tafter\n\tEND\n' > rules
printf '%s\n' '.ONESHELL: %.doc' >> rules
"$make" -r -f rules sample.doc
printf '%s\n' before '' '   ' ';' after > expected
cmp expected sample.doc

# Outside a grouped script a blank or empty expansion runs no command.
# In a dry run it must not simulate an update after a forced command.
cat > rules <<'MAKEFILE'
EMPTY =
newer: older
	@echo unexpected
older: force
	+@:
	$(EMPTY)
MAKEFILE
printf '\t   \nforce: ;\n' >> rules
touch -t 200001010000 older
touch -t 200101010000 newer
"$make" -rn -f rules > output
printf '%s\n' : > expected
cmp expected output

# Select by the expanded target name. A matching parent does not
# change its prerequisites, even when they share a rule or run in parallel.
cat > rules <<'MAKEFILE'
EXT = c
.ONESHELL: selected %.$(EXT)
all: selected plain path/src.c .c
selected: plain
selected plain path/src.c .c:
	local_value=grouped
	echo "$${local_value-separate}" > $@
MAKEFILE
mkdir path
"$make" -rs -j3 -f rules
test "$(cat selected)" = grouped
test "$(cat plain)" = separate
test "$(cat path/src.c)" = grouped
test "$(cat .c)" = separate
"$make" -rp -f rules > output
grep -Fx '.ONESHELL: selected %.c' output >/dev/null

# A pattern can select an inferred goal even if no target existed when
# make read the declaration. Match decoded names, including archive members.
cat > rules <<'MAKEFILE'
.ONESHELL: %.c lib.a(%.o)
%.c: %.in
	local_value='$*'
	printf '%s\n' "$$local_value" '$<' > $@
lib.a(%.o): %.in
	member='$%'
	printf '%s\n' "$$member" '$@' > archive
"entire.c":
	local_value=grouped
	echo "$${local_value-separate}" > $@
MAKEFILE
touch 'two names.in' entry.in
"$make" -rs -f rules 'two names.c' 'lib.a(entry.o)' 'entire.c'
printf '%s\n' 'two\ names' 'two\ names.in' > expected
cmp expected 'two names.c'
printf '%s\n' entry.o lib.a > expected
cmp expected archive
test "$(cat entire.c)" = grouped

# Named prerequisites are built on direct request, as for .PHONY.
# Patterns are skipped both during the build and during inference probes.
cat > rules <<'MAKEFILE'
.POSIX:
.PHONY: check
.PHONY: extra
.ONESHELL: check %.c
check extra:
	local_value=grouped
	echo "$@ $${local_value-separate}"
%.verify: .ONESHELL
	echo '$<'
MAKEFILE
"$make" -rs -f rules .PHONY > output
printf '%s\n' 'check grouped' 'extra separate' > expected
cmp expected output
"$make" -rs -f rules .ONESHELL > output
printf '%s\n' 'check grouped' > expected
cmp expected output
"$make" -rs -f rules test.verify > output
printf '%s\n' 'check grouped' .ONESHELL > expected
cmp expected output

# Ordinary prerequisites containing % are still literal.
cat > rules <<'MAKEFILE'
.ONESHELL: %.tag
all: %.tag
MAKEFILE
touch %.tag
"$make" -r -f rules

# Normal error checking still uses -e. Ignoring errors applies to the
# entire script, including its final exit status.
cat > rules <<'MAKEFILE'
.ONESHELL:
.IGNORE: ignored
.SILENT: ignored
stop:
	@false
	touch unreachable
skip:
	-@false
	touch $@
	exit 3
ignored:
	false
	touch $@
	exit 4
MAKEFILE
if "$make" -rk -f rules stop skip ignored > output 2> error; then exit 1; else test "$?" -eq 2; fi
test ! -s output
grep -F "command for 'stop'" error >/dev/null
test ! -f unreachable
test -f skip
test -f ignored

# Late declarations accumulate. An empty list makes grouping global
# even when followed by a more specific declaration.
cat > rules <<'MAKEFILE'
.SUFFIXES: .in .out
.in.out:
	@value='$<'
	echo "$$value" > $@
.DEFAULT:
	@value='$@'
	echo "$$value" > $@
.ONESHELL: %.out
.ONESHELL: fallback
MAKEFILE
touch sample.in
"$make" -r -f rules sample.out fallback > output
test ! -s output
test "$(cat sample.out)" = sample.in
test "$(cat fallback)" = fallback
printf '%s\n' '.ONESHELL:' '.ONESHELL: other' >> rules
"$make" -r -f rules extra > output
test ! -s output
test "$(cat extra)" = extra

# A declaration cannot have a recipe.
printf '%s\n' '.ONESHELL: %.c ; echo bad' 'normal: ;' > rules
if "$make" -r -f rules > output 2> error; then exit 1; else test "$?" -eq 2; fi
grep -F 'commands are not allowed for .ONESHELL' error >/dev/null

# Options govern the whole script. A MAKE reference on a later line
# enables execution under -n and shares the job pool with the shell.
cat > rules <<'MAKEFILE'
.ONESHELL:
dry:
	@value=dry
	echo "$$value" > $@
forced:
	+@value=forced
	echo "$$value" > $@
recurse:
	@value=recursive
	test -n "$$_MAKE_JOB_PIPE"
	: '$(MAKE)'
	echo "$$value" > $@
MAKEFILE
"$make" -rn -f rules dry > output
printf '%s\n' 'value=dry' 'echo "$value" > dry' > expected
cmp expected output
test ! -f dry
"$make" -rn -j2 -f rules forced recurse > output
test "$(cat forced)" = forced
test "$(cat recurse)" = recursive
rm forced recurse
if "$make" -rq -f rules forced recurse; then exit 1; else test "$?" -eq 1; fi
test "$(cat forced)" = forced
test ! -f recurse
rm forced
"$make" -rt -f rules forced recurse > output
test "$(cat forced)" = forced
test -f recurse
test ! -s recurse

# Includes are rebuilt after all rules, including a late pattern, are read.
cat > rules <<'MAKEFILE'
include generated.mk
generated.mk:
	@value=generated
	echo "VALUE = $$value" > $@
.ONESHELL: %.mk
result:
	@echo '$(VALUE)' > $@
MAKEFILE
"$make" -rn -f rules result > output
test "$(cat generated.mk)" = 'VALUE = generated'
grep -Fx "echo 'generated' > result" output >/dev/null
test ! -f result
