#include "make.h"

/* POSIX.1-2024 make, Default Rules, including the XSI rules. */
static char rules[] =
    ".SCCS_GET:\n"
    "\tsccs $(SCCSFLAGS) get $(SCCSGETFLAGS) $@\n"
    ".SUFFIXES: .o .c .y .l .a .sh .c~ .y~ .l~ .sh~\n"
    ".c:\n"
    "\t$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $<\n"
    ".sh:\n"
    "\tcp $< $@\n"
    "\tchmod a+x $@\n"
    ".c~:\n"
    "\t$(GET) $(GFLAGS) -p $< > $*.c\n"
    "\t$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $*.c\n"
    ".sh~:\n"
    "\t$(GET) $(GFLAGS) -p $< > $*.sh\n"
    "\tcp $*.sh $@\n"
    "\tchmod a+x $@\n"
    ".c.o:\n"
    "\t$(CC) $(CFLAGS) -c $<\n"
    ".y.o:\n"
    "\t$(YACC) $(YFLAGS) $<\n"
    "\t$(CC) $(CFLAGS) -c y.tab.c\n"
    "\trm -f y.tab.c\n"
    "\tmv y.tab.o $@\n"
    ".l.o:\n"
    "\t$(LEX) $(LFLAGS) $<\n"
    "\t$(CC) $(CFLAGS) -c lex.yy.c\n"
    "\trm -f lex.yy.c\n"
    "\tmv lex.yy.o $@\n"
    ".y.c:\n"
    "\t$(YACC) $(YFLAGS) $<\n"
    "\tmv y.tab.c $@\n"
    ".l.c:\n"
    "\t$(LEX) $(LFLAGS) $<\n"
    "\tmv lex.yy.c $@\n"
    ".c~.o:\n"
    "\t$(GET) $(GFLAGS) -p $< > $*.c\n"
    "\t$(CC) $(CFLAGS) -c $*.c\n"
    ".y~.o:\n"
    "\t$(GET) $(GFLAGS) -p $< > $*.y\n"
    "\t$(YACC) $(YFLAGS) $*.y\n"
    "\t$(CC) $(CFLAGS) -c y.tab.c\n"
    "\trm -f y.tab.c\n"
    "\tmv y.tab.o $@\n"
    ".l~.o:\n"
    "\t$(GET) $(GFLAGS) -p $< > $*.l\n"
    "\t$(LEX) $(LFLAGS) $*.l\n"
    "\t$(CC) $(CFLAGS) -c lex.yy.c\n"
    "\trm -f lex.yy.c\n"
    "\tmv lex.yy.o $@\n"
    ".y~.c:\n"
    "\t$(GET) $(GFLAGS) -p $< > $*.y\n"
    "\t$(YACC) $(YFLAGS) $*.y\n"
    "\tmv y.tab.c $@\n"
    ".l~.c:\n"
    "\t$(GET) $(GFLAGS) -p $< > $*.l\n"
    "\t$(LEX) $(LFLAGS) $*.l\n"
    "\tmv lex.yy.c $@\n"
    ".c.a:\n"
    "\t$(CC) -c $(CFLAGS) $<\n"
    "\t$(AR) $(ARFLAGS) $@ $*.o\n"
    "\trm -f $*.o\n";

void load_builtins(struct make *make)
{
    static const struct {
        const wchar_t *name;
        const wchar_t *value;
    } defaults[] = {
        { L"AR", L"ar" }, { L"ARFLAGS", L"-rv" },
        { L"YACC", L"yacc" }, { L"YFLAGS", L"" },
        { L"LEX", L"lex" }, { L"LFLAGS", L"" },
        { L"LDFLAGS", L"" }, { L"CC", L"c17" }, { L"CFLAGS", L"-O 1" },
        { L"GET", L"get" }, { L"GFLAGS", L"" },
        { L"SCCSFLAGS", L"" }, { L"SCCSGETFLAGS", L"-s" }
    };
    for (size_t i = 0; i < sizeof defaults / sizeof defaults[0]; ++i)
        define_macro(&make->macros, defaults[i].name, defaults[i].value,
                     ASSIGN_DELAYED, ORIGIN_BUILTIN);
    if (make->options.no_builtins)
        return;
    read_makefile(make, (struct contents){ rules, sizeof rules - 1 }, "<built-in>");
}
