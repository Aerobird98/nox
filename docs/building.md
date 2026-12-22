# Building

For whoever builds Nox from its source: the make targets, the build options, the one-file library, CMake and the releases.
Running what is built is in [The nox command](cli.md), and the checks of Nox itself are in [Inside Nox](internals.md).

Nox needs a C99 compiler and `make`; the tests and benchmarks also need Python 3.
On Windows `make.bat` drives the same makefile with MinGW, with or without a Unix shell on the `PATH`.

## Make targets

| Command | Does |
| --- | --- |
| `make` | Builds `./nox` and `build/libnox.a` with optimizations. |
| `make GG=1` | Makes a debug build: no optimizations, debug symbols, `DEBUG` defined and the internal checks on. |
| `make test` | Builds and runs the test suite (needs Python 3). |
| `make cxx` | Builds everything as C++98 and runs the tests; `CXX=clang++` picks the compiler. |
| `make example` | Builds the embedding example, `examples/embed.c`. |
| `make amalgamation` | Joins the library into one C file (see [One file](#one-file)). |
| `make DIST=name dist` | Gathers the files of a release into `build/dist/name`. |
| `make clean` | Removes the built files. |

A `DEBUG` build prints the bytecode of every function, the stack and each instruction as it runs, and every allocation.
CI runs `make cxx` with both `g++` and `clang++`, and builds with Visual C++ as well.
It also builds for Android with the NDK and runs the tests in Termux.

## Build options

A build option is a `-D` flag given in `NOX_FLAGS`:

```sh
make NOX_FLAGS="-DNOX_STACK_MAX=4096 -DNOX_FRAMES_MAX=256"
```

### Limits and starting sizes

These are for a host with little memory, or one that wants more room.
A value the VM cannot work with is refused when compiling.
The test suite expects the defaults.

| Option | Default | What it is |
| --- | --- | --- |
| `NOX_STACK_INITIAL` | 256 | Values the stack starts with (at least 64). |
| `NOX_STACK_MAX` | 1 << 20 | Values the stack may grow to; past it is a "Stack overflow". |
| `NOX_FRAMES_INITIAL` | 16 | Nested calls there is room for at first (a power of two). |
| `NOX_FRAMES_MAX` | 1 << 16 | Nested calls allowed (a power of two); past it is "Too many nested calls". |
| `NOX_MAX_NATIVE_DEPTH` | 200 | How deeply C functions and scripts may call each other. |
| `NOX_MAX_TRY` | 65536 | `try` blocks and `defer`s open at once. |
| `NOX_MAX_STRING` | 1 << 30 | Bytes in a string (no more than the default). |
| `NOX_MAX_PRINT_DEPTH` | 64 | Nested collections printed before `[...]`. |
| `NOX_MEMORY_RESERVE` | 64 KB | The block kept back for running out of memory (at least 16 KB). |
| `NOX_GC_MIN_HEAP` | 1 MB | The heap size under which the collector does not start. |
| `NOX_GC_PAUSE` | 200 | Where `nox_gc_tune`'s pause starts, in percent. |
| `NOX_GC_STEP_MULTIPLIER` | 400 | Where `nox_gc_tune`'s step multiplier starts, in percent. |

### Other options

| Option | Default | What it is |
| --- | --- | --- |
| `NOX_NAN_BOXING` | 1 | Values are NaN-boxed (8 bytes); 0 builds a tagged union instead. |
| `NOX_COMPUTED_GOTO` | 1 on GCC and Clang | The interpreter dispatches with computed gotos; 0 builds a plain `switch`. |
| `NOX_POOL` | 1 | Small allocations come from pools; 0 sends every allocation to the host's allocator. |
| `NOX_GC_TRACE` | off | `nox` reports on exit how the collector did. |
| `NOX_REPL_COLORS` | 1 | 0 builds the REPL without colors. |
| `NOX_REPL_HISTORY` | 1000 | How many inputs the history of the REPL keeps. |
| `NOX_REPL_INDENT` | 4 | How many spaces the REPL indents by. |

`NOX_NAN_BOXING=0` with `NOX_COMPUTED_GOTO=0` is the portable configuration, for platforms where pointers don't fit in 48 bits.
On 64-bit Android the C library tags the top byte of heap pointers.
There `nox_new` turns those tags off for the process (`mallopt(M_BIONIC_SET_HEAP_TAGGING_LEVEL, M_HEAP_TAGGING_LEVEL_NONE)`).
An embedder that wants to keep them builds with `NOX_NAN_BOXING=0`.

The pools serve allocations of up to 256 bytes, cut out of 16 KB blocks of the host's allocator.
A block goes back to it when nothing in it is used.
A memory checker such as Valgrind needs `NOX_POOL=0` to see each allocation.
Builds with the address sanitizer do this by themselves.

With `NOX_GC_TRACE` the report has the number of cycles and steps, the longest step, the total time and the peak heap.
The longest step is the longest the script was held up.
The programs in `bench/gc/` are made for it.

## One file

`make amalgamation` joins the library into one C file, `build/single/nox.c`, and puts a copy of `nox.h` beside it.
An application that would rather not link against a library adds the two to its own sources, whatever it is built with:

```sh
cc -O2 game.c nox.c -lm -o game
```

The build options above work on it the same way (`-DNOX_STACK_MAX=4096`), and it compiles as C99 or as C++98.
It is the same code in another shape, not a faster one.
Against the library the benchmarks move a few percent in both directions, as the compiler arranges one big file differently.
`tools/amalgamate.py` makes it and takes the directory to write to as its argument; the file is not kept in the repository.
`make single` builds the interpreter and the API tests from it and runs the whole test suite, and CI does so on every change.

## CMake

The makefile is what Nox is developed with.
For an application built with CMake there is a `CMakeLists.txt` that gives the same library:

```cmake
add_subdirectory(nox)
target_link_libraries(game PRIVATE nox::nox)
```

Built on its own it also makes the interpreter and registers the tests:

```sh
cmake -B build/cmake
cmake --build build/cmake
ctest --test-dir build/cmake --output-on-failure
cmake --install build/cmake --prefix ~/.local
```

An installed Nox is found with `find_package(nox)`, which gives the same `nox::nox` target.

| Option | Default | What it does |
| --- | --- | --- |
| `BUILD_SHARED_LIBS` | `OFF` | Builds a shared library (`libnox.so`, `nox.dll`) in place of the static one. |
| `NOX_BUILD_CLI` | `ON` alone, `OFF` inside another project | Builds the `nox` command. |
| `NOX_BUILD_TESTS` | `ON` alone, `OFF` inside another project | Builds the API tests and registers them and the script tests with CTest. |
| `NOX_INSTALL` | `ON` alone, `OFF` inside another project | Adds the install rules. |
| `NOX_FLAGS` | empty | Build options of the library, like the makefile's: `-DNOX_FLAGS="-DNOX_STACK_MAX=4096"`. |

## Releases

The [releases](https://github.com/Aerobird98/nox/releases) are built by `.github/workflows/release.yml`.
Every push to `master` replaces the files of the `latest` prerelease.
A tag `vX.Y.Z`, which must be the version of `include/nox.h`, makes a release of its own, which is kept.
It carries that version's part of the changelog.

| File | What it holds |
|---|---|
| `nox-windows-x64.zip` | `nox.exe`, built with MinGW; it needs no DLL of the compiler. |
| `nox-linux-x64.tar.gz`, `nox-linux-arm64.tar.gz` | `nox`, linked statically, so that it runs whatever C library the system has. |
| `nox-macos-arm64.tar.gz` | `nox` for a Mac with Apple silicon. |
| `nox-android-arm64.tar.gz` | `nox` for Termux on a phone, built with the Android NDK. |
| `nox-single.zip` | The library as one file, `nox.c`, and `nox.h` (see [One file](#one-file)). |

Each of the first four kinds also has the library `libnox.a`, its header `nox.h`, the licence and these documents: `cc game.c libnox.a -lm` links a program against it.
`make DIST=name dist` gathers the same files into `build/dist/name`.

## Editors

`editors/` has syntax highlighting for Visual Studio Code, Vim and Neovim, and nano.
[editors/README.md](../editors/README.md) says how to install each.
