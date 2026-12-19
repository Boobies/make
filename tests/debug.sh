set -eu
make=$1
unset MAKEFLAGS PROJECTDIR
work=${TMPDIR:-/tmp}/make-debug-$$
mkdir -m 700 "$work"
trap 'rm -rf "$work"' EXIT
cd "$work"
export LC_ALL=C TZ=UTC0
ln -s "$make" traced-make
make=$PWD/traced-make

has_trace()
{
    grep -F -e "$1" log >/dev/null || {
        printf 'missing trace: %s\n' "$1" >&2
        cat log >&2
        exit 1
    }
}

# Exit codes are part of the interface, even under -q or on failure.
run_trace()
{
    expected_status=$1
    shift
    status=0
    "$make" -d "$@" >output 2>log || status=$?
    test "$status" -eq "$expected_status"
}

# Trace lines use the invoked basename. All trace output stays off stdout,
# and the command hidden by @ is never copied into the trace.
cat > Makefile <<'MAKEFILE'
.POSIX:
all: "one file" two
	@printf '%s\n' $^
"one file" two: ; @: hidden-text
MAKEFILE
"$make" -r >expected 2>errors
test ! -s errors
run_trace 0 -rdd
cmp expected output
if grep -Ev '^traced-make\[[0-9]+\]: ' log; then exit 1; fi
if grep -F hidden-text log; then exit 1; fi
has_trace "Reading makefile 'Makefile'"
has_trace "Default goal 'all'"
has_trace "Selected explicit rule 'all: \"one file\" two' (Makefile:2)"
has_trace "Explicit prerequisite 'one file' of 'all'"
has_trace "]:   Visiting target 'one file'"
has_trace "]:     Starting recipe command 1 for 'one file'"
has_trace "]:   Finished updating 'one file'"
test "$(grep -c "Visiting target 'all'" log)" -eq 1

# Test compact and conventional MAKEFLAGS. The child receives -d without
# an explicit option and uses its own PID. Capturing stdout still works.
cat > parent <<'MAKEFILE'
outer:
	@$(MAKE) -f child > captured
MAKEFILE
cat > child <<'MAKEFILE'
inner:
	@printf 'child\n'
MAKEFILE
run_trace 0 -rs -f parent
test ! -s output
test "$(cat captured)" = child
has_trace "Visiting target 'outer'"
has_trace "Visiting target 'inner'"
test "$(sed -n 's/^traced-make\[\([0-9]*\)\]: .*/\1/p' log | sort -u | wc -l)" -eq 2
for flags in drs '-ds -r'; do
    MAKEFLAGS=$flags "$make" -f child >output 2>log
    cmp captured output
    has_trace "Visiting target 'inner'"
done
run_trace 0 -rn -f parent
has_trace "under -n because it expands MAKE"
run_trace 0 -rp -f child
grep -Fx 'inner:' output >/dev/null
has_trace "Selected explicit rule 'inner:' (child:1)"

# The same rule can be a possible route in a nested probe and later be
# chosen for a real visit. No probe runs the commands of a rejected rule.
cat > rules <<'MAKEFILE'
unrelated/%.o: %.txt ; @touch wrong
src/%.o: %.special ; @echo specialized
%.o: %.s ; @touch wrong
%.o: %.c ; @echo C
%.o: %.s ; @echo assembly
%.o: %.cpp ; @echo CPP
%.cpp: %.seed ; @cp $< $@
.DEFAULT: ; @echo default
MAKEFILE
mkdir src
touch x.c x.s src/item.s item.special y.seed
run_trace 0 -r -f rules x.o
test "$(cat output)" = assembly
has_trace "Replacing rule '%.o: %.s' (rules:3)"
has_trace "New rule '%.o: %.s' (rules:5)"
has_trace "Checking 3 matching metarules for 'x.o', newest first"
has_trace "Considering metarule '%.o: %.cpp' (rules:6)"
has_trace "]:       Considering metarule '%.cpp: %.seed' (rules:7)"
has_trace "Stem is 'x'"
has_trace "No applicable rule for 'x.seed' during prerequisite search"
has_trace "Rejecting metarule for 'x.o' because 'x.cpp' cannot be built"
has_trace "Selected metarule '%.o: %.s' (rules:5)"
has_trace "Inferred prerequisite 'x.s' of 'x.o'"
if grep -E "unrelated|Visiting target 'x.cpp'|Considering metarule '%.o: %.c'" log; then exit 1; fi
test ! -e wrong
test ! -e x.cpp
# Compare the observable results with tracing disabled.
"$make" -r -f rules x.o >expected 2>errors
cmp expected output
test ! -s errors
run_trace 0 -r -f rules y.o
test "$(cat output)" = CPP
test -e y.cpp
has_trace "Found a possible rule '%.cpp: %.seed' (rules:7) for 'y.cpp'"
has_trace "Selected metarule '%.cpp: %.seed' (rules:7) for 'y.cpp'"
run_trace 0 -r -f rules src/item.o
test "$(cat output)" = specialized
has_trace "Discarding less specific rule '%.o: %.s'"
has_trace "More specific rule 'src/%.o: %.special'"
has_trace "Selected metarule 'src/%.o: %.special'"
run_trace 0 -r -f rules other
test "$(cat output)" = default
has_trace "Selected default rule '.DEFAULT:'"

# Suffix searches prefer existing sources and can then chain. Include
# the applicable rule's origin, including for built-ins and SCCS.
cat > suffix <<'MAKEFILE'
.SUFFIXES: .src .gen .out
.gen.out: ; @cp $< $@
.src.gen: ; @cp $< $@
.SCCS_GET: ; @cp $< $@
MAKEFILE
mkdir SCCS
echo source > chain.src
echo history > SCCS/s.tracked
touch direct.gen
run_trace 0 -r -f suffix direct.out chain.out tracked
cmp direct.gen direct.out
cmp chain.src chain.out
cmp SCCS/s.tracked tracked
has_trace "Trying suffix rule '.gen.out:' (suffix:2) for 'direct.out'"
has_trace "Trying suffix rule '.gen.out:' (suffix:2) for 'chain.out' (checking for a buildable source)"
has_trace "Selected suffix rule '.src.gen:' (suffix:3) for 'chain.gen'"
has_trace "Looking for SCCS history of 'tracked'"
has_trace "File 's.tracked' does not exist"
has_trace "File 'SCCS/s.tracked' exists"
has_trace "Selected SCCS rule '.SCCS_GET:' (suffix:4)"
run_trace 0 -n -f /dev/null x.o
has_trace "Loading built-in rules"
has_trace "Selected suffix rule '.c.o:' (<built-in>:"

# Makefile discovery, glob expansion, optional includes, a successful
# remake under -n and a single restart. The input file stays identifiable.
mkdir parts
cat > parts/one.mk <<'MAKEFILE'
"show me":
	@echo $(VALUE)
MAKEFILE
cat > includes <<'MAKEFILE'
PARTS = parts
include "$(PARTS)"/*.mk
include generated.mk
-include missing.mk
generated.mk:
	@echo 'VALUE = reread' > $@
MAKEFILE
run_trace 0 -rn -f includes 'show me'
has_trace "Expanded include field 'parts/*.mk' at includes:2"
has_trace "Including 'parts/one.mk' from includes:2"
has_trace "Checking whether to remake 'generated.mk'"
has_trace "under -n to remake an include"
has_trace "Include 'generated.mk' changed"
has_trace "Rereading makefiles after include changes (restart 1)"
has_trace "Include 'generated.mk' is unchanged"
has_trace "Ignoring unavailable optional include 'missing.mk'"
has_trace "Selected explicit rule '\"show me\":' (parts/one.mk:1)"
test "$(grep -c "Reading makefile 'includes'" log)" -eq 2
grep -Fx 'echo reread' output >/dev/null

# Check comparisons, reusing a target, UTC independent of the local
# timezone, and the difference between query, dry run and touch.
cat > dates <<'MAKEFILE'
result: older equal older
	@echo performed > $@
MAKEFILE
touch -t 200001010000.00 older
touch -t 200001020000.00 equal result
TZ=EST5 run_trace 0 -rq -f dates
test "$(cat output)" = 'No action taken.'
has_trace "File 'older' exists, modified 2000-01-01T00:00:00.000000000Z"
has_trace "Prerequisite 'older' is older than 'result'"
has_trace "Prerequisite 'equal' has the same modification time as 'result'"
has_trace "Reusing completed target 'older' for 'result'"
has_trace "Target 'result' is up to date"
touch -t 200001030000.00 equal
run_trace 1 -rq -f dates
has_trace "Prerequisite 'equal' is newer than 'result'"
has_trace "Skipping command 1 for 'result' under -q"
test ! -s output
run_trace 0 -rn -f dates
has_trace "Skipping command 1 for 'result' under -n"
grep -Fx 'echo performed > result' output >/dev/null
run_trace 0 -rst -f dates
has_trace "Touching 'result' under -t"
has_trace "Touched 'result'"
test ! -s result
test ! -s output

# Preserve .SILENT and .ONESHELL. Explain errors and forced commands
# without exposing the command text or falling back to another rule.
cat > actions <<'MAKEFILE'
.SILENT: grouped
.ONESHELL: grouped
grouped:
	v=private-text
	test -n "$$v"
forced: ; +@echo forced
ignored: ; -@exit 6
.PHONY: blocked
blocked: x.out ; @touch wrong
%.out: %.s ; @touch wrong
%.out: %.c ; @exit 7
MAKEFILE
run_trace 0 -r -f actions grouped ignored
test ! -s output
has_trace "Grouping 2 commands for 'grouped' with .ONESHELL"
if grep -F 'private-text' log; then exit 1; fi
has_trace "Ignoring exit status 6 for 'ignored'"
run_trace 1 -rq -f actions forced
test "$(cat output)" = forced
has_trace "Running command 1 for 'forced' because of the '+' prefix"
run_trace 2 -r -f actions blocked
has_trace "Target 'blocked' is phony, skipping inference"
has_trace "Skipping 'blocked' because prerequisite 'x.out' failed"
has_trace "Command exited with status 7 for 'x.out'"
has_trace "Failed to update 'x.out'"
grep -Fx "make: command for 'x.out' exited with status 7" log >/dev/null
test ! -e wrong

# Failed probes explain the cycle or limit without adding more probes.
printf '%s\n' '%.a: %.b ;' '%.b: %.a ;' > cycle
run_trace 2 -r -f cycle loop.a
has_trace "Rejecting 'loop.a' as a prerequisite of 'loop.b' because it would create a cycle"
printf '%s\n' '%: %.tmp ;' > depth
run_trace 2 -r -f depth infinitely
has_trace "beyond 16 consecutive inference steps"
test "$(grep -c 'Checking whether' log)" -eq 16

# Wait transitions are emitted once, independently of job completion order.
cat > parallel <<'MAKEFILE'
all: left right .WAIT last
left right: shared
	@:
shared: ; @:
last: ; @:
busy: job1 job2 job3
job1 job2 job3: ; @:
MAKEFILE
run_trace 0 -rj2 -f parallel all busy
has_trace "Target 'right' shares prerequisite 'shared' already in progress"
test "$(grep -c "Visiting target 'shared'" log)" -eq 1
test "$(grep -c "Target 'all' is waiting at .WAIT" log)" -eq 1
test "$(grep -c "Target 'all' can proceed past .WAIT" log)" -eq 1
has_trace "Job limit reached"
printf '%s\n' '.NOTPARALLEL:' >> parallel
run_trace 0 -rj2 -f parallel
has_trace "Serializing recipes for .NOTPARALLEL"
