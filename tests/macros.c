#include "macro.h"
#include "message.h"

#include <stdio.h>
#include <stdlib.h>

static void check(struct macros *macros, const wchar_t *input, const wchar_t *expected)
{
    struct expansion context = {0};
    wchar_t *result = expand(macros, input, &context);
    if (wcscmp(result, expected)) {
        fprintf(stderr, "%ls expanded to <%ls>, expected <%ls>\n", input, result, expected);
        exit(1);
    }
    free(result);
}

int main(void)
{
    init_messages();
    struct macros t = {0};
    define_macro(&t, L"A", L"one", ASSIGN_DELAYED, ORIGIN_MAKEFILE);
    define_macro(&t, L"I", L"$(A)", ASSIGN_IMMEDIATE, ORIGIN_MAKEFILE);
    define_macro(&t, L"D", L"$(A)", ASSIGN_DELAYED, ORIGIN_MAKEFILE);
    define_macro(&t, L"E", L"$$A", ASSIGN_IMMEDIATE_ESCAPED, ORIGIN_MAKEFILE);
    define_macro(&t, L"A", L"two", ASSIGN_DELAYED, ORIGIN_MAKEFILE);
    define_macro(&t, L"I", L"$A", ASSIGN_APPEND, ORIGIN_MAKEFILE);
    define_macro(&t, L"D", L"$A", ASSIGN_APPEND, ORIGIN_MAKEFILE);
    define_macro(&t, L"A", L"three", ASSIGN_DELAYED, ORIGIN_MAKEFILE);
    define_macro(&t, L"A", L"skip", ASSIGN_CONDITIONAL, ORIGIN_MAKEFILE);
    define_macro(&t, L"CURDIR", L"/build/$A", ASSIGN_LITERAL, ORIGIN_BUILTIN);
    check(&t, L"$(CURDIR)", L"/build/$A");
    check(&t, L"$I|$D|$E", L"one two|three three|$A");

    define_macro(&t, L"C", L"printf '  x\\ny\\n\\n'; exit 3", ASSIGN_SHELL, ORIGIN_MAKEFILE);
    check(&t, L"$C", L"x y ");
    define_macro(&t, L"N", L"D", ASSIGN_DELAYED, ORIGIN_MAKEFILE);
    check(&t, L"$($(N):thr%e=%-%)", L"e-% e-%");
    check(&t, L"${${N}:ree=}", L"th th");
    check(&t, L"$(missing:%=anything)", L"");

    /* Exercise -p independently of target validation. Both dollars must
       survive another expansion, including the one inside quotes. */
    struct pattern price = { .text = L"cost$5$A", .slot = SIZE_MAX, .spelling = L"\"cost$5\"$A" };
    struct buffer printed = {0};
    append_pattern(&printed, price);
    check(&t, printed.data, price.spelling);
    free(printed.data);

    /* A macro value retains its quotes until parsed as pathname syntax. */
    define_macro(&t, L"FILES", L"\"hello world.txt\" foo.txt bar.txt",
                 ASSIGN_IMMEDIATE, ORIGIN_MAKEFILE);
    check(&t, L"$(FILES:.txt=.o)", L"\"hello world.txt\" foo.o bar.o");
    check(&t, L"$(FILES:%.txt=obj/%.o)", L"\"hello world.txt\" obj/foo.o obj/bar.o");
    define_macro(&t, L"TEXT", L"\"one.c two.c\"", ASSIGN_LITERAL, ORIGIN_MAKEFILE);
    check(&t, L"$(TEXT:.c=.o)", L"\"one.o two.c\"");
    check(&t, L"$(TEXT:%.c=obj/%.o)", L"obj/\"one.o two.c\"");
    check(&t, L"$(TEXT:.c\"=.o\")", L"\"one.c two.o\"");
    check(&t, L"$(TEXT:\"one.c two.c\"=joined)", L"\"one.c two.c\"");

    /* Suffix words end at blanks and newlines. Pattern words end at
       any whitespace. Both forms preserve the original separators. */
    define_macro(&t, L"WS", L"  \"a.c\tb.c\"\n\nc.c\vd.c \t", ASSIGN_LITERAL, ORIGIN_MAKEFILE);
    check(&t, L"$(WS:.c=.o)", L"  \"a.o\tb.c\"\n\nc.c\vd.o \t");
    check(&t, L"$(WS:%.c=%.o)", L"  \"a.o\tb.c\"\n\nc.o\vd.o \t");
    check(&t, L"$(WS:%.c=)", L"  \tb.c\"\n\n\v \t");

    define_macro(&t, L"Q", L"\"item\" foo\"\"bar.c \"open.c", ASSIGN_LITERAL, ORIGIN_MAKEFILE);
    check(&t, L"$(Q:.c=.o)", L"\"item\" foo\"\"bar.o \"open.o");
    check(&t, L"$(Q:\"%\"=pre-%-%)", L"pre-item-% foo\"\"bar.c \"open.c");
    check(&t, L"$(Q:foo\"\"%.c=\"%.o\")", L"\"item\" \"bar.o\" \"open.c");
    check(&t, L"$(Q:\"%.c=%.o)", L"\"item\" foo\"\"bar.c open.o");

    define_macro(&t, L"S", L"a.c .c", ASSIGN_LITERAL, ORIGIN_MAKEFILE);
    check(&t, L"$(S:%.c=\"%.o\"-%)", L"\"a.o\"-% \".o\"-%");
    check(&t, L"$(S:.c=%.o)", L"a%.o %.o");
    check(&t, L"$(S:%.c=new dir/%.o)", L"new dir/a.o new dir/.o");
    check(&t, L"$(S:%.c=\"new dir/\"%.o)", L"\"new dir/\"a.o \"new dir/\".o");
    check(&t, L"$(S:.c= test.o)", L"a test.o  test.o");
    check(&t, L"$(S:%.c=  )", L"     ");
    check(&t, L"$(S:%.c=)", L" ");
    define_macro(&t, L"SPEC", L"%.c=\"%=x", ASSIGN_LITERAL, ORIGIN_MAKEFILE);
    check(&t, L"$(S:$(SPEC))", L"\"a=x \"=x");
    define_macro(&t, L"P", L"abc%.c %.c abc.c", ASSIGN_LITERAL, ORIGIN_MAKEFILE);
    check(&t, L"$(P:%%.c=<%>)", L"<abc> <> abc.c");

    for (int i = 0; i < 120; ++i) {
        wchar_t name[16], value[16];
        swprintf(name, 16, L"chain%d", i);
        swprintf(value, 16, L"$(chain%d)", i + 1);
        define_macro(&t, name, value, ASSIGN_DELAYED, ORIGIN_MAKEFILE);
    }
    define_macro(&t, L"chain120", L"end", ASSIGN_DELAYED, ORIGIN_MAKEFILE);
    check(&t, L"$(chain0)", L"end");
    free_macros(&t);
}
