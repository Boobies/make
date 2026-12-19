set -eu
make=$1
unset MAKEFLAGS
work=${TMPDIR:-/tmp}/make-metarules-$$
mkdir -m 700 "$work"
trap 'rm -rf "$work"' EXIT
cd "$work"
export LC_ALL=C

expect_error()
{
    if "$make" -r -f rules "$@" > output 2> error; then
        exit 1
    else
        test "$?" -eq 2
        test -s error
    fi
}

# One rule per target pattern. Literal targets alone determine the default.
cat > rules <<'MAKEFILE'
.POSIX:
%.foo %.bar: %baz
	@echo "first $@ $* $<" > $@
%.foo: %.qux
	@echo "second $@ $* $<" > $@
all: a.foo a.bar b.foo
MAKEFILE
touch abaz bbaz a.qux
"$make" -r -j3 -f rules
test "$(cat a.foo)" = 'second a.foo a a.qux'
test "$(cat a.bar)" = 'first a.bar a abaz'
test "$(cat b.foo)" = 'first b.foo b bbaz'

# A replacement moves to the newest position, including after explicit
# declarations. No earlier prerequisite, command or priority survives.
cat > rules <<'MAKEFILE'
EXT = out
%.$(EXT): %.in config %.in
	@touch obsolete
%.out: %.alternative
	@touch wrong
thing.out: before config
%.out: %.in config %.in
	@echo '$@|$*|$<|$+|$^|$?' > actual
thing.out: after
before config thing.in thing.alternative after:
	@echo $@ >> order
MAKEFILE
"$make" -r -f rules thing.out
test ! -e wrong
test ! -e obsolete
printf '%s\n' before config thing.in after > expected
cmp expected order
all='before config thing.in config thing.in after'
test "$(cat actual)" = "thing.out|thing|thing.in|$all|before config thing.in after|$all"

# The middle candidate is incomparable with both others. The oldest
# specializes the newest, so only the middle and oldest are maximal.
cat > rules <<'MAKEFILE'
src/%.o: %.special
	@echo "special $*" > actual
src/foo%: %.other
	@echo "other $*" > actual
%.o: %.c
	@echo "general $*" > actual
MAKEFILE
mkdir src
touch foo_z.special _z.o.other src/foo_z.c
"$make" -r -f rules src/foo_z.o
test "$(cat actual)" = 'other _z.o'
rm foo_z.special
"$make" -r -f rules src/foo_z.o
test "$(cat actual)" = 'general src/foo_z'
touch bar.special src/bar.c
"$make" -r -f rules src/bar.o
test "$(cat actual)" = 'special bar'
# The slot must match at least one character.
touch .special src/.c
"$make" -r -f rules src/.o
test "$(cat actual)" = 'general src/'

# Probing rejects a whole branch without running its makeable first child.
# .DEFAULT stays available to an actual goal, outside the inference search.
cat > rules <<'MAKEFILE'
%.result: %.ready
	@echo "fallback $<" > actual
%.result: side-effect %.broken
	@touch wrong
side-effect:
	@touch $@
%.broken: %.result
	@touch wrong
.DEFAULT:
	@echo "default $<" > actual
MAKEFILE
touch work.ready
"$make" -r -f rules work.result
test "$(cat actual)" = 'fallback work.ready'
test ! -e side-effect
test ! -e wrong
"$make" -r -f rules missing
test "$(cat actual)" = 'default missing'

# Interleave both inference kinds. A viable chain outranks an existing
# suffix source, and a later metarule can require more work than an earlier one.
cat > rules <<'MAKEFILE'
.SUFFIXES: .src .mid .out .end
.src.out:
	@touch wrong
.mid.end:
	@echo "end $< $+" >> trace
.src.mid:
	@echo "mid $< $+" >> trace; touch $@
%.out: %.src
	@touch wrong
%.out: %.mid
	@echo "out $< $+" >> trace
sample.mid: header
final.end: header
f%.mid: f%.proto
	@echo "meta $< $+" >> trace; touch $@
MAKEFILE
touch sample.src final.src final.proto header
"$make" -r -f rules sample.out final.end
printf '%s\n' 'mid sample.src header sample.src' 'out sample.mid sample.mid' \
    'meta final.proto final.proto' 'end final.mid header final.mid' > expected
cmp expected trace
test ! -e wrong
test -f sample.mid
test -f final.mid

# Direct suffix sources win globally. Missing ones may chain in suffix order.
cat > rules <<'MAKEFILE'
.SUFFIXES: .first .second .dst .raw
.first.dst:
	@echo first > actual
.second.dst:
	@echo second > actual
.raw.first:
	@touch $@
.raw.second:
	@touch $@
MAKEFILE
touch d.raw d.second e.raw
"$make" -r -f rules d.dst
test "$(cat actual)" = second
test ! -e d.first
"$make" -r -f rules e.dst
test "$(cat actual)" = first
test ! -e e.second

# Re-evaluate the existing intermediate and use its new time.
cat > rules <<'MAKEFILE'
%.upper: %.lower
	@cp "$<" "$@"
%.lower: %.original
	@cp "$<" "$@"
MAKEFILE
touch -t 200001010000 aged.lower aged.upper
echo refreshed > aged.original
"$make" -r -f rules aged.upper
test "$(cat aged.upper)" = refreshed
"$make" -rq -f rules aged.upper > output
test "$(cat output)" = 'No action taken.'

# A metarule with no inferred prerequisites has an empty $<. Explicit
# commands, even an empty recipe, take precedence. A phony stays explicit.
cat > rules <<'MAKEFILE'
%.new:
	@echo '$@|$*|$<|$+' > $@
one.new: header
two.new: ;
three.new: ; @echo explicit > $@
.PHONY: always.new
MAKEFILE
"$make" -r -f rules one.new two.new three.new always.new
test "$(cat one.new)" = 'one.new|one||header'
test ! -e two.new
test ! -e always.new
test "$(cat three.new)" = explicit

# Match the entire archive member name and preserve archive macro semantics.
cat > rules <<'MAKEFILE'
.SUFFIXES: .c .a
.c.a:
	@touch wrong
archive.a(%.o): %.c
	@echo '$@:$%:$*:$<:$^' > actual
MAKEFILE
touch member.c
"$make" -r -f rules 'archive.a(member.o)'
test "$(cat actual)" = 'archive.a:member.o:member:member.c:member.c'
test ! -e wrong

# Both kinds of inference split archive names before escaping the
# archive and member separately for the internal macros.
cat > rules <<'MAKEFILE'
.SUFFIXES: .c .a
.c.a:
	@printf '%s\n' '$@' '$%' '$*' '$<' '$^' > actual
"my lib".a(%.o): %.c
	@printf '%s\n' '$@' '$%' '$*' '$<' '$^' > actual
MAKEFILE
touch 'part one.c'
"$make" -r -f rules 'my lib.a(part one.o)'
printf '%s\n' 'my\ lib.a' 'part\ one.o' 'part\ one' 'part\ one.c' 'part\ one.c' > expected
cmp expected actual
"$make" -r -f rules 'other lib.a(part one.o)'
printf '%s\n' 'other\ lib.a' 'part\ one.o' 'part\ one' 'part\ one.c' 'part\ one.c' > expected
cmp expected actual
touch 'part one.o'
ar -rc 'my lib.a' 'part one.o'
"$make" -rq -f /dev/null 'my lib.a(part one.o)' > output
expect_error '"archive.a(member.o)"'
for name in '"archive.a(member.o)"' 'archive.a"(member".o)' 'archive.a("member.o)"' \
            'archive.a(member.o)""' '""(member.o)' 'archive.a("")'; do
    printf '%s: ;\n' "$name" > rules
    expect_error
    grep -F 'invalid target name' error >/dev/null
done

# Independent substitutions, slash-containing stems, literal percent signs
# before and after the placeholder, and quoted literal targets.
cat > rules <<'MAKEFILE'
obj/%.o: src/%.c include/%.h %_%.c "%"%.txt config
	@echo '$*|$<|$+' > actual
%%.p: ; @echo "first $*" > actual
"%"%.p: ; @echo "second $*" > actual
"%.literal": ; @echo $@ > actual
literal: "%.literal"
MAKEFILE
mkdir src/lib include include/lib lib
touch src/lib/a%b.c include/lib/a%b.h 'lib/a%b_%.c' config
mkdir %lib
touch '%lib/a%b.txt'
"$make" -r -f rules obj/lib/a%b.o
test "$(cat actual)" = 'lib/a%b|src/lib/a%b.c|src/lib/a%b.c include/lib/a%b.h lib/a%b_%.c %lib/a%b.txt config'
"$make" -r -f rules 'x%.p'
test "$(cat actual)" = 'first x'
"$make" -r -f rules '%x.p'
test "$(cat actual)" = 'second x'
"$make" -r -f rules literal
test "$(cat actual)" = '%.literal'

# Inference uses decoded names. D/F and suffix substitution see the
# same underlying components regardless of the quotation in the header.
cat > rules <<'MAKEFILE'
.POSIX:
DIR = my source files
"result files"/%.o: "$(DIR)"/%.c "foo # bar" plain "foo\"bar" "#name" "a#b" plain # "
	@printf '%s\n' $@ $* $< $(@D) $(<F) > single
	@printf '%s\n' $^ > unique
	@printf '%s\n' $+ > plus
	@printf '%s\n' $? > newer
	@printf '%s\n' $(^D) > dirs
	@printf '%s\n' $(+F) > files
	@printf '%s\n' '$@' '$*' '$<' '$(@D)' '$(<F)' '$(<:%.c=%.o)' > spelled
MAKEFILE
mkdir 'my source files'
touch 'my source files/a b.c' 'foo # bar' plain 'foo"bar' '#name' 'a#b'
"$make" -r -f rules 'result files/a b.o'
printf '%s\n' 'result files/a b.o' 'a b' 'my source files/a b.c' \
    'result files' 'a b.c' > expected
cmp expected single
printf '%s\n' 'result\ files/a\ b.o' 'a\ b' 'my\ source\ files/a\ b.c' \
    'result\ files' 'a\ b.c' 'my\ source\ files/a\ b.o' > expected
cmp expected spelled
printf '%s\n' 'my source files/a b.c' 'foo # bar' plain 'foo"bar' '#name' 'a#b' > expected
cmp expected unique
printf '%s\n' plain >> expected
cmp expected plus
cmp expected newer
printf '%s\n' 'my source files' . . . . . > expected
cmp expected dirs
printf '%s\n' 'a b.c' 'foo # bar' plain 'foo"bar' '#name' 'a#b' plain > expected
cmp expected files
"$make" -rn -f rules 'result files/a b.o' > output
grep -F 'my\ source\ files/a\ b.c foo\ \#\ bar plain foo\"bar \#name a\#b > unique' output >/dev/null

# A quote spanning the final slash cannot leave unmatched quotes in D/F.
cat > rules <<'MAKEFILE'
"my dir/file".o: "source dir/file".c "plain"
	@printf '%s\n' '$(@D)' '$(@F)' '$(<D)' '$(<F)' '$(^D)' '$(^F)' > pieces
"source dir/file".c: ;
MAKEFILE
"$make" -r -f rules
printf '%s\n' 'my\ dir' 'file.o' 'source\ dir' 'file.c' 'source\ dir .' 'file.c plain' > expected
cmp expected pieces

# Quotation delimiters concatenate parts, including empty parts. A literal
# quote is escaped inside quotes. Physical line folding still comes first.
cat > rules <<'MAKEFILE'
"quoted # target": "foo\"bar" "\"" "foo\
     # bar" "100%" foo""bar "foo""bar" # "comment
	@printf '%s\n' $@ $+ > actual
"cli\"name": ; @echo $@ > actual
MAKEFILE
touch '"' '100%' foobar
"$make" -r -f rules 'quoted # target'
printf '%s\n' 'quoted # target' 'foo"bar' '"' 'foo # bar' '100%' foobar foobar > expected
cmp expected actual
"$make" -r -f rules 'cli"name'
test "$(cat actual)" = 'cli"name'

# A double quote in the argument vector is literal. In a makefile,
# an escaped quote leaves # and % inside the surrounding quotes.
cat > rules <<'MAKEFILE'
QUOTE = \"
.PHONY: "hello \" world"
"hello $(QUOTE) world": ; @cat $@ > actual
"say \" # %": "hello \" world" ; @printf '%s\n' $@ $< > args
MAKEFILE
printf '%s\n' contents > 'hello " world'
"$make" -rn -f rules 'hello " world' > output
test "$(cat output)" = 'cat hello\ \"\ world > actual'
"$make" -r -f rules 'say " # %'
cmp 'hello " world' actual
printf '%s\n' 'say " # %' 'hello " world' > expected
cmp expected args

# Equivalent names share one build, regardless of quotation. Duplicate
# occurrences stay in $+ and $? but only the first one contributes to $^.
cat > rules <<'MAKEFILE'
FILE ::= "my file".o
"the target": $(FILE) .WAIT "plain"
the" "target: "my file.o" plain $(FILE)
	@printf '%s\n' '$@' '$<' '$^' '$+' '$?' > spelling
	@printf '%s\n' '$(FILE:.o=.c)' '$(<:.o=.c)' '$(^:.o=.c)' > converted
	@printf '%s\n' $+ > args
"my "file.o: ; @echo visit >> visits
MAKEFILE
touch 'the target'
"$make" -r -j2 -f rules 'the target'
printf '%s\n' visit > expected
cmp expected visits
unique='my\ file.o plain'
all='my\ file.o plain my\ file.o plain my\ file.o'
newer='my\ file.o my\ file.o my\ file.o'
printf '%s\n' 'the\ target' 'my\ file.o' "$unique" "$all" "$newer" > expected
cmp expected spelling
printf '%s\n' '"my file".c' 'my\ file.c' 'my\ file.c plain' > expected
cmp expected converted
printf '%s\n' 'my file.o' plain 'my file.o' plain 'my file.o' > expected
cmp expected args
"$make" -rnp -f rules 'the target' > output
grep -Fx '"the target": "my file".o .WAIT "plain"' output >/dev/null
grep -Fx 'the" "target: "my file.o" plain "my file".o' output >/dev/null

cat > rules <<'MAKEFILE'
"my file".o: ; @echo first
my" "file.o: ; @echo second
MAKEFILE
expect_error 'my file.o'
grep -F "multiple rules supply commands for 'my file.o'" error >/dev/null

# A quoted suffix participates in inference. The inferred prerequisite
# can use a different placement of quotes in its own rule.
cat > rules <<'MAKEFILE'
all: "new file.o"
%.o: %.c
	@printf '%s\n' '$@' '$<' '$*' '$^' '$(^:%.c=%.o)' > spelled
	@cp $< $@
new" "file.c: ; @printf source > $@
MAKEFILE
"$make" -r -f rules
printf '%s\n' 'new\ file.o' 'new\ file.c' 'new\ file' 'new\ file.c' 'new\ file.o' > expected
cmp expected spelled
test "$(cat 'new file.o')" = source
"$make" -rq -f rules 'new file.o' > output

# Quotes can surround both literal parts of a metarule. A replacement
# with the same decoded pattern, slot and prerequisites supersedes it.
cat > rules <<'MAKEFILE'
"src dir/"%".foo bar": %.src ; @touch wrong
"src dir"/%.foo" "bar: %".src"
	@printf '%s\n' $@ $* $< > actual
"main file".src: ;
MAKEFILE
"$make" -r -f rules 'src dir/main file.foo bar'
test ! -e wrong
printf '%s\n' 'src dir/main file.foo bar' 'main file' 'main file.src' > expected
cmp expected actual

# Suffix inference and special-target properties use decoded names.
cat > rules <<'MAKEFILE'
.SUFFIXES: .c .o
.c.o:
	@printf '%s\n' '$*' '$<' '$@' > actual
"stem".c: ;
.PHONY: "plain"
plain: ; @echo visited > phony
all: "stem.o" plain
MAKEFILE
"$make" -r -f rules all
printf '%s\n' stem stem.c stem.o > expected
cmp expected actual
test "$(cat phony)" = visited

# Passing a bare $@ through a shell recovers one literal argument for
# the child. Even a literal quote already in that argument survives.
cat > rules <<'MAKEFILE'
"recursive file".o "say \" hi":
	@$(MAKE) -f nested.mk $@
MAKEFILE
cat > nested.mk <<'MAKEFILE'
"recursive file.o" "say \" hi": ; @printf '%s\n' $@ >> nested-log
.DEFAULT: ; @touch wrong
MAKEFILE
"$make" -r -f rules 'recursive file.o' 'say " hi'
printf '%s\n' 'recursive file.o' 'say " hi' > expected
cmp expected nested-log
test ! -e wrong

# Debug output preserves quoted literals, placeholders, declaration order,
# independent redefinitions and explicit empty recipes.
cat > rules <<'MAKEFILE'
"x %"%.o: %.c ; @echo obsolete-command
literal: "100%"
"x %"%.o: %.c ;
literal: "foo # bar"
MAKEFILE
"$make" -rp -f rules literal > output
test "$(grep -c '^"x %"%.o: %.c ;$' output)" = 1
if grep -F obsolete-command output >/dev/null; then exit 1; fi
grep -E '^(literal:|"x %")' output > printed
printf '%s\n' 'literal: "100%"' '"x %"%.o: %.c ;' 'literal: "foo # bar"' > expected
cmp expected printed

# A literal quote before # and a literal percent before a placeholder
# survive printing, parsing and selecting the metarule again.
cat > rules <<'MAKEFILE'
"q\" # %"%.out: "s\" # %"%.in ; @echo $* > roundtrip
"l\" # %": ;
HASH != printf '\043'
hidden$(HASH)tag: "l\" # %" ;
MAKEFILE
touch 's" # %test.in'
"$make" -rp -f rules 'l" # %' > output
sed -n '/^"q/,$p' output > printed
grep -Fx '"q\" # %"%.out: "s\" # %"%.in' printed >/dev/null
grep -Fx '"l\" # %": ;' printed >/dev/null
grep -Fx 'hidden"#"tag: "l\" # %" ;' printed >/dev/null
"$make" -r -f printed 'q" # %test.out' 'hidden#tag'
test "$(cat roundtrip)" = test

# The included file is inferred from a rule read later. On restart, its
# metarule comes before the second explicit prerequisite declaration.
cat > rules <<'MAKEFILE'
target.data: before
include generated.mk
target.data: after
%.mk: %.recipe
	@cp "$<" "$@"
MAKEFILE
cat > generated.recipe <<'MAKEFILE'
%.data: %.source
	@echo '$<|$+' > actual
MAKEFILE
touch before after target.source
"$make" -r -f rules target.data
test "$(cat actual)" = 'target.source|before target.source after'

# .WAIT is local to the selected declaration and omitted from macro lists.
cat > rules <<'MAKEFILE'
%.bundle: %.left .WAIT %.right
	@echo '$<|$+|$^|$?' > actual
part.left:
	@touch $@
part.right:
	@test -f part.left; touch $@
MAKEFILE
"$make" -r -j2 -f rules part.bundle
test "$(cat actual)" = 'part.left|part.left part.right|part.left part.right|part.left part.right'

# Missing recipes are syntax errors at the original declaration, even if a
# later definition would have replaced one. A semicolon is an empty recipe.
for line in '%.o: %.c' '.c.o:'; do
    printf '%s\n' '.SUFFIXES: .c .o' "$line" '# comment' "$line ;" 'all: ;' > rules
    expect_error all
    grep -F 'rules:2:' error >/dev/null
    printf '%s\n' '.SUFFIXES: .c .o' 'all: ;' "$line" > rules
    expect_error all
    grep -F 'rules:3:' error >/dev/null
done
cat > rules <<'MAKEFILE'
.SUFFIXES: .in .result
.in.result:
	;
%.empty:
	;
MAKEFILE
touch zero.in
"$make" -r -f rules zero.empty zero.result
test ! -e zero.result
test ! -e zero.empty

# Check the expanded lists separately. A quote in the prerequisites
# cannot close a quote in the targets, even on an unused rule.
for line in '"bad: ;' 'bad: "foo # bar' '$(Q)bad: input$(Q)' 'bad: $(Q)missing' \
    '"a\": ;' 'bad: "a\"' 'bad: "a\\\"' 'bad: "a\" # still inside'; do
    printf '%s\n' '.POSIX:' 'Q = "' "$line" 'all: ;' > rules
    expect_error all
    grep -F 'rules:3: unterminated quoted pathname' error >/dev/null
done

# Even inside quotes, $$ becomes one dollar before pathname validation.
printf '%s\n' '"cost$$5": ;' > rules
expect_error
grep -Fx 'make: rules:1: invalid target name: cost$5' error >/dev/null

# Only \" and \\ consume a backslash inside quotes. Validation still
# rejects a decoded backslash. Check the actual name in the diagnostic.
for name in 'a\b' 'a\\b' 'a\x' 'a\n' 'a\#b' 'a\%b' 'a\ b' 'a\\'; do
    printf 'bad: "%s"\n' "$name" > rules
    expect_error bad
    case $name in
        'a\\b') name='a\b' ;;
        'a\\') name='a\' ;;
    esac
    grep -Fx "make: rules:1: invalid target name: $name" error >/dev/null
done

for line in 'literal %.o: ;' '"%.c" %.o: ;' '"": ;' 'bad: ""' \
    'bad: a\%b' 'bad: "a\b"' 'bad: "a:b"' 'bad: "a=b"' 'bad: "a;b"'; do
    printf '%s\n' "$line" 'all: ;' > rules
    expect_error all
done
printf '%s\n' '%.a: ;' > rules
expect_error
expect_error 'a\b'
expect_error 'bad:name'

# A cyclic branch is skipped even if it is newer. A pure cycle is diagnosed.
cat > rules <<'MAKEFILE'
%.a: %.b
	@echo 'a $<' >> log
%.b: %.seed
	@echo 'b $<' >> log
%.b: %.a
	@touch wrong
MAKEFILE
touch loop.seed
"$make" -r -f rules loop.a
printf '%s\n' 'b loop.seed' 'a loop.b' > expected
cmp expected log
test ! -e wrong
rm loop.seed
expect_error loop.a
grep -F cycle error >/dev/null

# Sixteen consecutive inferences succeed. The next step is rejected before
# any recipe runs, unless an alternative is viable. Explicit edges reset depth.
: > rules
i=0
while test "$i" -lt 16; do
    next=$((i + 1))
    printf '%%.n%d: %%.n%d ; @echo $@ >> depth\n' "$i" "$next" >> rules
    i=$next
done
touch ok.n16
"$make" -r -f rules ok.n0
test "$(wc -l < depth)" -eq 16
echo '%.n16: %.n17 ; @echo $@ >> depth' >> rules
touch far.n17
expect_error far.n0
grep -F 16 error >/dev/null
test "$(wc -l < depth)" -eq 16
printf '%s\n' '%.n0: %.seed ; @echo fallback > actual' > fallback
touch far.seed
"$make" -r -f fallback -f rules far.n0
test "$(cat actual)" = fallback
echo 'split.n8: second.n0 ;' >> rules
touch second.n16
"$make" -r -f rules split.n0
test "$(wc -l < depth)" -eq 40
printf '%s\n' '%: %.tmp ; @touch wrong' > rules
expect_error infinite
grep -F 16 error >/dev/null
test ! -e wrong

# Header macros can supply the quote delimiters. Comments stay unexpanded
# and an inline recipe still expands with its target's automatic macros.
cat > rules <<'MAKEFILE'
Q = "
$(Q)target # name$(Q): $(Q)foo # bar$(Q) ; @echo $@:$< > actual
another: "foo # bar" # $(unclosed
MAKEFILE
"$make" -r -f rules 'target # name'
test "$(cat actual)" = 'target # name:foo # bar'

# A literal # ends the header even inside a substitution. Discard
# everything after it before looking for a closing parenthesis or brace.
for line in 'all: $(var:%=%#foo)' '${var:%=%#foo}: ;' \
            'all: $(var:$(var:%=%#foo)=bar)' 'all: "foo # bar" $(var:x=#$(bad'; do
    printf '%s\n' 'var = item' "$line" > rules
    expect_error all
    grep -F 'rules:2: unterminated macro expansion' error >/dev/null
    if grep -F '#' error >/dev/null; then exit 1; fi
done

# A missing explicit prerequisite of a candidate must itself be buildable.
# A .DEFAULT recipe cannot rescue it during inference.
cat > rules <<'MAKEFILE'
%.choose: %.good ; @echo good > actual
%.choose: %.bad ; @touch wrong
choice.bad: unavailable ; @touch wrong
.DEFAULT: ; @touch wrong
MAKEFILE
touch choice.good
"$make" -r -f rules choice.choose
test "$(cat actual)" = good
test ! -e wrong

# SCCS availability counts during probing. Retrieval happens only after
# selection. No external SCCS installation is required.
cat > rules <<'MAKEFILE'
.SCCS_GET: ; @echo retrieved > "$@"
%.copy: %.tracked ; @cp "$<" "$@"
MAKEFILE
mkdir SCCS
touch SCCS/s.history.tracked
PROJECTDIR= "$make" -r -f rules history.copy
test "$(cat history.copy)" = retrieved

# Ordinary expansion preserves the quotes. Rule headers decode them
# after expansion, so the first prerequisite remains a single pathname.
cat > rules <<'MAKEFILE'
.POSIX:
FILES ::= "hello world.txt" foo.txt bar.txt
combined.txt: $(FILES)
	@printf '<%s>\n' $+ > dependencies
	@printf '%s\n' '$(FILES)' '$(FILES:.txt=.o)' > text
converted: $(FILES:.txt=.o)
	@printf '<%s>\n' $+ > converted-list
$(FILES) foo.o bar.o: ;
MAKEFILE
"$make" -r -f rules combined.txt converted
printf '<%s>\n' 'hello world.txt' foo.txt bar.txt > expected
cmp expected dependencies
printf '<%s>\n' 'hello world.txt' foo.o bar.o > expected
cmp expected converted-list
printf '%s\n' '"hello world.txt" foo.txt bar.txt' '"hello world.txt" foo.o bar.o' > expected
cmp expected text

# Unbalanced quotes are ordinary macro text until read as pathnames.
cat > rules <<'MAKEFILE'
TEXT = "not closed.c
OLD ::= $(TEXT:".c=.o)
NEW ::= $(TEXT:%.c="dir/%.o)
all: ; @printf '%s\n' '$(OLD)' '$(NEW)' '$(TEXT:.c=.o)' > actual
MAKEFILE
"$make" -r -f rules
printf '%s\n' '"not closed.c' '"not "dir/closed.o' '"not closed.o' > expected
cmp expected actual
printf '%s\n' 'bad: $(TEXT:.c=.o)' >> rules
expect_error bad
grep -F 'unterminated quoted pathname' error >/dev/null

# The first % in a substitution remains active inside double quotes.
# After expansion the rule parser decides which % denotes a metarule.
cat > rules <<'MAKEFILE'
SOURCE = %.c
NAMED = literal.c
$(SOURCE:.c=.o): %.c ; @echo "pattern $*" > actual
$(SOURCE:%.c="%.o"): ; @echo "literal $@" > actual
$(NAMED:%.c="%.o"): ; @echo "named $@" > actual
sample.c: ;
MAKEFILE
"$make" -r -f rules
test "$(cat actual)" = 'literal %.o'
"$make" -r -f rules sample.o
test "$(cat actual)" = 'pattern sample'
"$make" -r -f rules literal.o
test "$(cat actual)" = 'named literal.o'

# Both substitutions use text. The ordinary macro retains the makefile
# quotes. The internal list has escaped blanks, which still delimit words.
cat > rules <<'MAKEFILE'
FILES ::= "two files.c" main.c
all: $(FILES)
	@printf '%s\n' $(^:%.c=new dir/%.o) > split
	@printf '%s\n' $(+:.c= test.o) > suffix
	@printf '%s\n' $(^:%.c="%.o") > quoted
	@printf '%s\n' $(^:"two "%.c=other) > unchanged
	@printf '%s\n' '$(FILES:%.c="%.o")' '$(^:%.c="%.o")' > text
$(FILES): ;
MAKEFILE
"$make" -r -f rules
printf '%s\n' 'two new' dir/files.o new dir/main.o > expected
cmp expected split
printf '%s\n' 'two files' test.o main test.o > expected
cmp expected suffix
printf '%s\n' 'two files.o' main.o > expected
cmp expected quoted
printf '%s\n' 'two files.c' main.c > expected
cmp expected unchanged
printf '%s\n' '"two files.c" "main.o"' 'two\ "files.o" "main.o"' > expected
cmp expected text

cat > rules <<'MAKEFILE'
FILES ::= "hello.o world.o" main.o
all: $(FILES)
	@printf '%s\n' '$(FILES:.o=.c)' '$(^:.o=.c)' '$(+:.o=.c)' '$(?:.o=.c)' > suffix
	@printf '%s\n' '$(FILES:%.o=obj/%.c)' '$(^:%.o=obj/%.c)' > pattern
$(FILES): ;
MAKEFILE
"$make" -r -f rules
value='"hello.c world.o" main.c'
internal='hello.o\ world.c main.c'
printf '%s\n' "$value" "$internal" "$internal" "$internal" > expected
cmp expected suffix
printf '%s\n' 'obj/"hello.c world.o" obj/main.c' 'hello.o\ obj/world.c obj/main.c' > expected
cmp expected pattern

# A backslash before a blank does not alter make's word boundaries.
cat > rules <<'MAKEFILE'
"hello.c world.c":
	@printf '%s\n' '$(@:.c=.o)' '$(@:%.c=%.o)' '$(@:%.c=obj/%.o)' > text
	@printf '%s\n' $(@:%.c=%.o) > actual
MAKEFILE
"$make" -r -f rules
printf '%s\n' 'hello.c\ world.o' 'hello.c\ world.o' 'hello.c\ obj/world.o' > expected
cmp expected text
test "$(cat actual)" = 'hello.c world.o'

# A quoted tab stays in the name and is escaped for the shell. The
# unescaped space between list entries still separates the arguments.
cat > rules <<'MAKEFILE'
all: "one	two" "three four"
	@printf '<%s>\n' $^ > actual
"one	two" "three four": ;
MAKEFILE
"$make" -r -f rules
printf '<%s>\n' 'one	two' 'three four' > expected
cmp expected actual

# A newline from a command-line operand cannot be a target character.
printf '%s\n' '"$(NAME)": ;' > rules
expect_error 'NAME=two
lines'
grep -F 'invalid target name' error >/dev/null
expect_error 'two
lines'

# An empty stem beside a replacement separator adds no shell argument.
cat > rules <<'MAKEFILE'
all: .c main.c
	@printf '<%s>\n' $(^:%.c=pre %) $(^:%.c=% post) > actual
.c main.c: ;
MAKEFILE
"$make" -r -f rules
printf '<%s>\n' pre pre main post main post > expected
cmp expected actual
