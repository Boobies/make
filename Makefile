.POSIX:

CC = cc
CSTD = -std=c2y
CPPFLAGS = -D_XOPEN_SOURCE=800 -Isrc
CFLAGS = -O2

SOURCES = src/main.c src/arguments.c src/assignment.c src/macro.c src/text.c \
          src/message.c src/target.c src/read.c src/input.c src/builtins.c \
          src/build.c src/inference.c src/file.c src/recipe.c src/sccs.c src/jobs.c
OBJECTS = $(SOURCES:.c=.o)
HEADERS = src/arguments.h src/assignment.h src/macro.h src/text.h src/message.h \
          src/make.h src/inference.h src/input.h src/file.h src/jobs.h

make: $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS)

$(OBJECTS): $(HEADERS)

.c.o:
	$(CC) $(CSTD) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

check: make tests/macros
	./tests/macros
	sh tests/cli.sh "$(CURDIR)/make"
	sh tests/metarules.sh "$(CURDIR)/make"
	sh tests/oneshell.sh "$(CURDIR)/make"
	sh tests/export.sh "$(CURDIR)/make"
	sh tests/debug.sh "$(CURDIR)/make"

tests/macros: tests/macros.c src/macro.o src/assignment.o src/text.o src/message.o
	$(CC) $(CSTD) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

clean:
	rm -f make $(OBJECTS) tests/macros

.PHONY: check clean
