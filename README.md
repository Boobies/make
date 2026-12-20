# make

`make` updates files by following the rules and prerequisites in a makefile.
This implementation is under development. Its goal is conformance to
POSIX.1-2024, including the XSI option.

## Build and test

Use a C2y compiler with `<stdcountof.h>` and `<stdckdint.h>`, a POSIX system
with the XSI interfaces, and a shell. The build uses `cc -std=c2y` and
defines `_XOPEN_SOURCE=800`. The tests use standard utilities including
`ar`, `awk` and `mkfifo`.

From the source directory, use an existing `make` with support for `.PHONY`,
`$(CURDIR)` and `$^`.

```sh
make
make check
```

The result is `./make`. To select a different compiler, use a command-line
assignment such as `make CC=gcc`. To remove the build products, run
`make clean`.

If you have no suitable `make`, you can build the first executable directly
and use it to build and run the test suite.

```sh
cc -std=c2y -D_XOPEN_SOURCE=800 -Isrc -O2 -o make src/*.c
./make check
```

## Try it

Run `./make` to build the default goal in the current directory. For
example, `./make -j 4 check` selects the `check` goal in this project's
makefile and allows up to four concurrent jobs.

This example reads a makefile from standard input. The recipe starts with
a tab. The shell passes the goal as one argument, and the makefile uses
double quotes to give the target the same name.

```sh
./make -f - 'hello world' <<'MAKEFILE'
.PHONY: "hello world"
"hello world":
	@printf '<%s>\n' $@
MAKEFILE
```

The output is `<hello world>` on one line.

## Documentation

The [POSIX.1-2024 specification for `make`](https://pubs.opengroup.org/onlinepubs/9799919799/utilities/make.html)
describes the standard options and makefile language. The following guides
cover the choices specific to this implementation.

- [Implementation behavior and limits](docs/IMPLEMENTATION.md) covers include
  files, inference, macros, recursive and parallel builds, and diagnostics.
- [Extensions](docs/EXTENSIONS.md) explains
  [metarules](docs/EXTENSIONS.md#metarules),
  [quoted pathnames](docs/EXTENSIONS.md#quoted-pathnames),
  [`.ONESHELL`](docs/EXTENSIONS.md#running-a-recipe-in-one-shell),
  [`export`](docs/EXTENSIONS.md#exporting-macros) and
  [`-d` tracing](docs/EXTENSIONS.md#debugging-builds).

## License

This project is licensed under the GNU General Public License, version 3
or, at your option, any later version (`GPL-3.0-or-later`).
