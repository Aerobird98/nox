# Building and running

Nox needs a C99 compiler and `make`; the tests and benchmarks also need Python 3. On Windows `make.bat` drives the same makefile with MinGW, with or without a Unix shell on the `PATH`.

- Run `make` to build with optimizations.
- Run `make GG=1` for a debug build: no optimizations, debug symbols, and `DEBUG` defined, which prints the bytecode of every function, the stack and each instruction as it runs, and every allocation. It also turns on the internal checks (`NOX_ASSERTS`, see below).
- Run `make clean` to clean built files.
- Run `make test` to build and run the test suite (needs Python 3).
- Run `make cxx` to build everything as C++98 (`CXX=clang++` picks the compiler) and run the tests. CI does this with both `g++` and `clang++`, and builds with Visual C++ as well. It also builds for Android with the NDK and runs the tests in Termux.
- Run `make sanitize` to build with AddressSanitizer and UndefinedBehaviorSanitizer and run the tests.
- Run `make stress` to run the tests with the sanitizers and the garbage collector at its most disruptive: first a full collection on every allocation, then a sliver of an incremental cycle on every allocation with the collector’s invariant checked at the end of every cycle. At the end of a cycle it also checks the whole heap: every reference held by an object, a root or the set of interned strings must be to an object that is still there (a big heap is checked every few cycles). Changes to the VM, the compiler or the collector must pass it.
- Run `make threads` to run eight VMs at once, each in a thread of its own (POSIX threads, `tests/threads/`), with scripts that use dates, number text, JSON and the collector: each must print what the same script prints alone. `make tsan` runs it under ThreadSanitizer, which reports any memory two threads touch without an order between them; `tests/threads/tsan.supp` lists what is the C library's own business. CI runs both, and the API tests run scripts under a locale with a decimal comma, which must not change how numbers are read and written.
- `-DNOX_ASSERTS` turns on the internal checks, which `make sanitize`, `make stress`, `make msan`, the fuzzers and `make GG=1` all use: every function the compiler makes is followed path by path to check that each instruction finds its values on the stack and that the stack stays within the room the VM makes for the function; every push, pop and peek of the VM stays within the stack and the running frame; every cast of a value checks its type; and a few more invariants of `NOX_ASSERT` in `src/`. A failed check prints where it was and aborts.
- Run `make fuzz` to run 100,000 scripts made by damaging the ones in `tests/`, `examples/` and `fuzz/corpus/` at random, with the sanitizers on: whatever a script contains, Nox must not crash, read memory it should not, or hang. The damage includes pieces of the language from `fuzz/nox.dict`. `FUZZ_COUNT` and `FUZZ_SEED` change how many and which; a script that breaks something is left in `fuzz-last.nox`. `make libfuzzer` does the same with Clang's libFuzzer for `FUZZ_TIME` seconds, with the same dictionary, and keeps the scripts that reached new code in `build/corpus` (`FUZZ_DIR`); `make fuzz-merge` shrinks that folder to the fewest scripts that reach as much. CI runs both and keeps the folder in its cache between runs, and a daily job (`.github/workflows/fuzz.yml`) fuzzes for 50 minutes to grow it. A script found this way goes into `tests/fuzz/` with the fix.
- Run `make grammar` to make 3,000 scripts (`GRAMMAR_COUNT`) from the rules of [grammar.md](grammar.md) and compile and run each with the sanitizers on. A script may still be refused for what the grammar does not say (a name declared twice, `break` outside a loop, too many of something); any other syntax error means that the grammar allows what the compiler does not, and the script is left in `grammar-fail.nox`. A script that breaks Nox is left in `grammar-last.nox`. CI runs it with a different `FUZZ_SEED` every time.
- Run `make api-fuzz` to drive the C API with 3,000 random sequences of calls (`API_FUZZ_COUNT`, `fuzz/api.c`): pushes, pops, lists and maps, handles, scripts that call back into C functions that make calls of their own, collections at any moment. A model of the stack window is checked after every call: how many values it holds, their types and the value of each nil, boolean, number and string, and a few laws (appending makes a list one longer, a map gives back what was stored, `nox_next` visits as many entries as `nox_len` counts, every userdata is finalized). A tenth as many sequences run again with a slice of collection at every allocation. The failing sequence is left in `api-last.bin`; `NOX_API_TRACE=1 build/api-fuzz api-last.bin` lists its calls.
- Run `make property` to check laws of the built-in functions on random values (`fuzz/properties.nox`): a sort orders and keeps its items and is stable, `join` undoes `split`, `json.decode` undoes `json.encode`, `utf8` puts back what it takes apart, list and map operations agree with a model, and `\` and `%` agree. A failure names the property, the seed and the values.
- Run `make metamorphic` to make 2,000 scripts (`METAMORPHIC_COUNT`) the same way and run each twice: plain, and with changes that must not change what it does (`gc.collect();` before every statement, a block around every expression or assignment statement, both on the same line, so that every error keeps its line). What the two write, their errors and what they leave in the names of the prelude must be the same, up to where a limit (steps, memory, nesting) stopped one of them. A pair that differs is left in `grammar-fail.nox`.
- Run `make differential` to build Nox four ways and compare what each prints for the test scripts, the fuzz seeds and 2,000 scripts made from the grammar (`DIFF_COUNT`): the default build, the portable one (`NOX_NAN_BOXING=0`, `NOX_COMPUTED_GOTO=0`), one without the compiler's optimizations (`NOX_NO_OPTIMIZE=1`: no constant folding and no fused instructions) and, with `DIFF_M32=1`, a 32-bit one (`-m32`, which needs `gcc-multilib`). `tools/differential.py` compares them with the first build and prints the first lines that differ. A run that a limit stopped is compared up to the limit, and where an error says what a value was read from, only its type is compared, since the optimizations change what the VM can tell. CI runs it with the 32-bit build.
- Run `make analyze` to have Clang's static analyzer and cppcheck look at every file of `src/` and `cli/` without running it. Any finding fails, in CI too; a wrong one is silenced where it is (`// cppcheck-suppress id`) with a comment that says why. It needs cppcheck.
- Run `make valgrind` to run the tests under Valgrind's memcheck, on a build that sends every allocation to the host's allocator (`NOX_POOL=0`): a read of memory that was never written or was freed, and a leak, fail. It takes several minutes, so CI runs it weekly (`.github/workflows/weekly.yml`), together with `make big-endian`, which runs the tests on IBM Z (s390x) under QEMU (it needs `gcc-s390x-linux-gnu` and `qemu-user`). Nox is tested on 32-bit systems (`make differential DIFF_M32=1`) but makes no promise about big-endian ones; the weekly run says whether they work.
- Run `make mutation` to see what the tests would miss: `tools/mutate.py` makes 200 mutants of `src/*.c` (`MUTATION_COUNT`, picked by `FUZZ_SEED`), each one small change such as `<` to `<=`, `+` to `-` or `true` to `false`, builds each in a copy under `build/mutation/` and runs the tests. A mutant that no test notices survives; `build/mutation/report.md` lists the survivors with their place and change. A survivor needs a test, or is a change that does not matter (an equivalent mutant). The tool only reports and never fails on the score. CI runs 300 mutants weekly and shows the report in the run's summary. `python3 tools/mutate.py src/table.c` mutates only the files given.
- Run `make msan` to build with MemorySanitizer (Clang only), which reports a read of memory that was never written, and run the tests.
- Run `make coverage` to see which lines of `src/` the tests reach (Clang's source-based coverage): `build/coverage/summary.txt` has a line per file, `build/coverage/html/index.html` shows each line. CI keeps the report as an artifact of each run.
- `make NOX_FLAGS=-DNOX_GC_TRACE` builds a `nox` that reports on exit how the collector did: the number of cycles and steps, the longest step (the longest the script was held up), the total time and the peak heap. The programs in `bench/gc/` are made for it.
- The limits and starting sizes of the VM are build options too, for a host with little memory or one that wants more room: `make NOX_FLAGS="-DNOX_STACK_MAX=4096 -DNOX_FRAMES_MAX=256"`. A value the VM cannot work with is refused when compiling. The test suite expects the defaults.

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

- The REPL has three build options of its own: `-DNOX_REPL_COLORS=0` builds it without colors, `-DNOX_REPL_HISTORY=N` sets how many inputs its history keeps (1000) and `-DNOX_REPL_INDENT=N` how many spaces it indents by (4).
- Values are NaN-boxed (8 bytes) and the interpreter dispatches with computed gotos on GCC and Clang. `make NOX_FLAGS="-DNOX_NAN_BOXING=0 -DNOX_COMPUTED_GOTO=0"` builds the portable configuration (a tagged union and a plain `switch`), for platforms where pointers don't fit in 48 bits. On 64-bit Android, whose C library tags the top byte of heap pointers, `nox_new` turns those tags off for the process (`mallopt(M_BIONIC_SET_HEAP_TAGGING_LEVEL, M_HEAP_TAGGING_LEVEL_NONE)`); an embedder that wants to keep them builds with `NOX_NAN_BOXING=0`.
- Small allocations (up to 256 bytes) come from pools the VM cuts out of 16 KB blocks of the host's allocator; a block goes back to it when nothing in it is used. `make NOX_FLAGS="-DNOX_POOL=0"` sends every allocation to the host's allocator instead, which is what a memory checker such as Valgrind needs to see each of them; builds with the address sanitizer do this by themselves.
- Run `make bench` to time the benchmarks in `bench/`. `python3 tools/bench.py --save before.json` and later `--compare before.json` show the speedup of a change, and `--lua` / `--wren` / `--python` time idiomatic versions of the same programs in Lua, Wren and Python as reference points (`--lua-bin` and `--wren-bin` name the interpreters; Wren's is `wren_cli`). `--count` counts the instructions each runs under valgrind's callgrind instead, which tells a change of 1% apart; with `--compare`, `--fail 3` fails when one runs more than 3% more (CI checks every pull request against its base so).

## The source tree

The source is split into a small library and a command line interpreter:

- `include/nox.h` – the public C API, the only header an embedding application needs.
- `src/` – the library (`build/libnox.a`): lexer, compiler, VM, objects, tables, memory and the base library (`lib_base.c`: `print`, `read`, `error`, `range`), the functions every script has (`lib_std.c`, with `clone` in `lib_clone.c`) and one file per built-in module (`lib_math.c`, with its functions in `fmath.c`, `lib_string.c`, `lib_list.c`, `lib_map.c`, `lib_gc.c`, `lib_time.c`, `lib_utf8.c`, `lib_json.c`, `lib_serial.c`, `lib_io.c`, `lib_os.c`; modules use the public header wherever that costs no speed, see CONTRIBUTING.md). Internal names are prefixed with `nox`, public ones with `nox_`.
- `cli/` – the `nox` executable, built only on top of `nox.h`: `main.c` runs scripts and the REPL, `line.c` is the REPL's line editor.
- `examples/embed.c` – an embedding example (`make example`).
- `examples/patterns/` – programs written in Nox after the patterns of Robert Nystrom's *Game Programming Patterns*: Command (with undo and redo), Flyweight, Observer, Prototype, State, Double Buffer, Game Loop, Update Method, Bytecode, Subclass Sandbox, Type Object, Component, Event Queue, Service Locator, Dirty Flag, Object Pool and Spatial Partition; and `turn_loop.nox`, the energy-based turn loop of Bob Nystrom's roguelike Hauberk. Each prints what its comments expect and `make test` runs them all.
- `tests/api/api_test.c` – tests for the C API, run by `make test`.
- `tests/unit/unit_test.c` – tests of the inside of the library (the tokens of the lexer, the bytecode the compiler emits, values, strings, the string table, maps, the collector and the state a run leaves the VM in), built against the headers of `src/` and run by `make test`.

## Running scripts and the REPL

Once you’ve got it built and running without *argument*s, it drops you into a **REPL** — an interactive session. You can type in chunks of code and it will evaluate them immediately. An _expression_ typed without its semicolon is evaluated and its _value_ printed. Input that isn’t finished yet, like a function whose block is still open, continues on the next line; an empty line gives up on it:

```
x> 1 + 2
3
x> fun double(n) {
..   return n * 2;
.. }
x> double(21)
42
```

On a terminal the REPL has a line editor of its own (no library is needed for it, and it works in the Windows console from Windows 10 on):

- **Editing** – the arrow keys, `Home` and `End`, `Ctrl`+arrows to move by words, `Backspace` and `Delete`, and the usual shortcuts: `Ctrl+A` and `Ctrl+E` (start and end of the line), `Ctrl+U` and `Ctrl+K` (delete to the start and to the end of the line), `Ctrl+W` (delete the word before the cursor), `Ctrl+L` (clear the screen).
- **Several lines** – input that isn’t finished continues on a new, indented line, and all of its lines stay editable: the up and down arrows move between them. Pasted text keeps its line breaks.
- **History** – the up and down arrows on the first and last line bring back earlier inputs, each as a whole however many lines it has. The history is kept in `.nox_history` in your home directory.
- **Completion** – `Tab` completes keywords, the names of globals, the modules after `import`, and after a `.` or `->` the members of the value in front: `math.fl` becomes `math.floor`. When several names fit, it completes as far as they agree and then lists them.
- **Colors** – the input is colored as you type, values and errors as they are printed. Setting the `NO_COLOR` environment variable turns the colors off.
- **Ctrl+C** abandons the input, or stops the script that is running and returns to the prompt. **Ctrl+D** on an empty prompt leaves the REPL.

When its input or output is not a terminal (a pipe, a file), the REPL reads plain lines and uses no colors.

Given the path of a script, it runs the script. Scripts are usually stored in plain text files with a `.nox` file extension, though any file that holds valid source code will do. Whatever follows the script on the command line is for the script, which finds it as a list of strings in `os.args`:

```
nox greet.nox Ada "Grace Hopper"     # os.args is ["Ada", "Grace Hopper"]
```

The command has these options:

| Option | Does |
| --- | --- |
| `-e code`, `--eval code` | Runs the code given instead of a file: `nox -e "print(1 + 2);"`. Arguments after it go to `os.args` too. |
| `-c script`, `--check script` | Looks for mistakes in the script and every module it imports without running any of them (see below). |
| `-p script`, `--profile script` | Runs the script, and when it ends tells where its time went (see below). Arguments after it go to `os.args`. |
| `-C script`, `--coverage script` | Runs the script and writes which of its lines ran into `lcov.info` (see below). Arguments after it go to `os.args`. |
| `-r script`, `--report script` | Runs the script and, if an error ends it, writes the error and the variables of every function running into `nox-report.json` (see below). Arguments after it go to `os.args`. |
| `-R script`, `--reduce script` | If the script fails, writes the smallest script that fails the same way beside it, as `script.reduced.nox` (see below). Arguments after it go to `os.args`. |
| `-d script`, `--debug script` | Runs the script in the debugger (see below). Arguments after it go to `os.args`. |
| `--dap` | Debugs for an editor: the debug adapter protocol on standard input and output, which runs a script in the debugger with breakpoints, stepping and the variables shown (see [editor support](../editors/README.md#debugging)). |
| `--lsp` | Serves an editor: the language server protocol on standard input and output, which marks errors as you type, helps with names and completion, goes to where a name is declared, finds its uses and renames it, colours names by what they are and shows parameter names (see [editor support](../editors/README.md#visual-studio-code)). |
| `-v`, `--version` | Prints the version, as `nox 0.58.0`. |
| `-h`, `--help` | Prints a summary of all this. |
| `--` | Says that the next argument is the script, even if its name starts with a dash. |

When the script ends, the command ends with a code other programs can read: the number the script returned from its top level (`return 3;`, from 0 to 255; a number outside of that is 1), or 0 if it returned none. A syntax error ends it with 65, an error while running with 70, a file that cannot be read with 74 and a wrong option with 64.

### Checking a program without running it

`nox -c main.nox` compiles the script and every module it imports, runs none of them, and reports what would only fail, or do nothing, once it ran:

```
line 9 in 'main': Module 'shapes' has no 'aera'.
line 12 in 'main': Undefined variable 'scroe'.
line 4 in 'main': Circle has no field or method 'radus'.
line 6 in 'main': Expect 2 arguments to 'area' but got 3.
line 2 in 'main': Cannot find module 'shape'.
line 1 in 'b': Cyclic import of module 'a'.
line 5 in 'shapes': 'spare' is never used.
line 7 in 'main': Unreachable code after 'return'.
```

- A name read from a module that does not have it: for a module of the program, a key missing from the map it returns; for a built-in module, a name it does not hold. A module gives out what it has with one map written out at its end (`return [area = area, sides = 4];`), and one that does not is reported, as is an assignment to a module's name (modules are closed).
- A global variable that nothing declares, the built-in names and the globals of the host aside.
- `self.name` or `self->name()` in a method of a class (self being its first parameter) where neither the class nor what it inherits from declares `name`. What a class inherits from is always a class of the same script or `module.Name`, so the check knows them all; one that names no class is reported. A function inside the method, which reaches self from outside, is not looked at.
- A call with another number of arguments than the function takes: a function of the script declared with `fun` and never assigned to, one a module gives out by its name (`area = area`), a function of the class called as `self->name()`, and the built-in ones.
- A module that cannot be found, and modules that import each other, at their top level, in a circle.
- A local variable, function, class or import that nothing uses. A parameter, a loop variable and a name that starts with an underscore (`_unused`) are never reported. The top level of the main script is global, so its names are not either: another script may use them. An import there is, when no script of the program uses it.
- Code after a `return`, `break` or `continue` in the same block.

It ends with 0 if there was nothing to report and 65 otherwise, so it can stop a build. An application with modules of its own (a game engine, say) checks with `nox_check` from C, after it has registered them.

### Formatting

`nox -f main.nox shapes.nox` writes the scripts the one way Nox code is written, in place; a file that is that way already is not touched. There are no settings:

- Two spaces of indent per bracket a line is inside of, and one level more at most than the line that opened it. A statement that goes on over more lines gets two more levels on the lines after its first, so it stands apart from the block it may open.
- One space or none between tokens by what they are: none after `(`, `[`, `.`, `->` and a prefix `-`, `!`, `#` or `~`, or before `)`, `]`, `,` and `;`, or between a name and the paren of its call or the bracket of its index; one around a binary operator and inside braces (`{ x }`). Around a `:` it stays as written.
- Comments stay where they were. Those at the ends of lines that follow each other are lined up two spaces after the longest code, with a comment line that goes on with one.
- At most one empty line in a row, none at the start or the end, and no space at the end of a line.
- Lines end as the file's first line does: `\r\n` stays `\r\n` (a file of Windows), so formatting changes no line of a checkout that converts line ends.

The line breaks stay as they were: it never joins or splits lines. It works on tokens, so it formats a script with a mistake the compiler would stop at too, and checks that the result has the same tokens as the source. It ends with 65 if a file cannot be read as tokens (an unterminated string). The language server formats the same way (Format Document in VS Code), and an application formats with `nox_format`.

Every Nox script of this repository is written so, the tests, examples and benchmarks and the `nox` blocks of its documents: `python3 tools/format.py` formats them all, and `make test` fails, naming them, when one is not (`--check`). A test of a script that cannot be read as tokens is left as it is. `--root FOLDER` does the same for the scripts of another repository, as an application that embeds Nox does with its copy.

### Finding where the time goes

`nox -p main.nox` runs the script as ever and, when it ends (with an error too), prints on standard error the functions and the lines that took the most time:

```
Profile: 0.261 s in the script, the profiler's own time left out.
Total is the time the function was running or waiting on a call.

 self %  total %       calls  function
   61.9     99.9           1  top level of method
   19.8     35.5     2000000  add (method:5)
   12.5     20.7     1000000  flip (method:12)

 self %        runs  line
   25.1     1000000  method:21
```

A function's self time is spent at its own lines, a C function it calls included; its total time also counts the functions it calls, and is looked at once a millisecond. A function is named with the module and the line it starts on, so two of one name are told apart. The scripts run in debug mode, so a little slower than without the profiler, and the time of a line includes a small share of the marks debug mode puts there: compare the lines with each other rather than with the time of a run without it. It also writes the time of every line into `nox-profile.json` in the current folder, which the VS Code extension shows at the end of each line that took 0.1% of the run or more (the setting `nox.showProfile` turns it off). An application profiles its own scripts with `nox_profile_start` and `nox_profile_stop`. (`nox_profile_lines` gives the time of each line).

### Which lines ran

`nox -C main.nox` runs the script as ever and, when it ends, writes into `lcov.info` in the current folder every line of the script and its modules that can run, with how often it ran, and says how much of each file ran:

```
Coverage, written to lcov.info:
  77.8%     7 of     9 lines  main.nox
  80.0%     4 of     5 lines  shapes.nox
```

The file is the tracefile of LCOV, which coverage tools and editor extensions (Coverage Gutters for VS Code, say) read to mark the lines that never ran. A line that can run is a statement, the head of a function (it runs when the function is declared and at every call) or a loop that goes around. An application measures its own scripts with `nox_profile_coverage` while a profile runs, before `nox_profile_stop`.

### What a failure saw

`nox -r main.nox` runs the script as ever; if an error that no `try` catches ends it, it also writes the error into `nox-report.json` in the current folder, with the variables of each function that was running at that moment, as the debugger would have shown them:

```json
{"nox": "0.94.0", "kind": "type", "message": "Operands must be numbers (right operand is nil)",
 "frames": [{"function": "heal", "module": "game", "line": 12, "locals": {"hero": "<Hero instance>", "amount": "nil"}},
            {"function": "main", "module": "main", "line": 3, "locals": {}}]}
```

The innermost function comes first; a value is its string form, as `print` shows it, cut to 200 bytes. It is the report of a failure where no debugger was: an application turns it on with `nox_set_report` and keeps `nox_error_report` with what else it keeps of a crash, so the values are there when it is looked at later.

### When it crashes

A crash of the `nox` program itself (a bug in C, of Nox's or of a library: a segmentation fault, an abort) says first which lines of the scripts were running, then ends as the crash would have:

```
nox: crashed while running:
heal (game:10), line 12
top level of main, line 3
```

That is where to start a bug report: with `nox -R` the script shrinks to what still crashes. An application does the same from its own crash handler with `nox_where`. To learn what went wrong in C, run the script with `nox` built with AddressSanitizer and UndefinedBehaviorSanitizer: `make sanitize` builds it (and tests it), and every run of the CI keeps one for Linux as the artifact `nox-asan-ubsan-linux`. It names where memory was misused and how, with the C stack.

### The smallest script that fails

`nox -R game.nox` runs the script, and if it fails, takes out of it whatever it can while it still fails with the same error (its kind and message; the line may move), and writes what is left beside it as `game.reduced.nox`, formatted:

```
$ nox -R game.nox
Reducing game.nox, which ends with error (name): Undefined variable 'nobody'.
127 tries: 8 of 1870 bytes left, written to game.reduced.nox.
$ cat game.reduced.nox
nobody;
```

It takes out lines first, then tokens, in ever smaller chunks, then a few tokens at every place and pairs of brackets around what they hold, and starts again until nothing more comes out. Each try runs in a VM of its own, with the modules the script imports and the arguments after it, printing nothing; a try that runs 20 million steps is stopped, so taking out a line that ended a loop costs a moment, not forever. What is left is a test to begin with: the bug, without the rest of the program. An application reduces its own scripts with `nox_reduce` and a test of its own.

### Testing

`nox -t` runs tests: functions whose name starts with `test`, declared at the top level of the scripts it is given (`*_test.nox` by custom, which the VS Code extension looks for). Each file runs first as a script in a VM of its own, then its tests are called one by one, in order, in that VM, so what the top level sets up is there for each. A test passes unless an error escapes it, from `assert` or anything else. A line tells how each went, and the error of a failure is written under it:

```
$ nox -t game_test.nox
ok   game_test.nox:4 testHeal
FAIL game_test.nox:3 testHurt
    Error (assert): too much hp.
    line 3 in 'hurt' of 'game_test'
    line 9 in 'testHurt' of 'game_test'
1 passed, 1 failed
```

The line of a failure is where in the file the error was raised (the innermost line of the trace in it). `nox -t game_test.nox:testHeal` runs one test; what the tests print comes between the lines. The command ends with 0 when every test passed, 65 for a syntax error and 70 when a test or a script failed.

### The debugger

`nox -d main.nox` runs the script in the debugger. It stops at the first line, at the breakpoints set, where the script calls `debug.break()` and where an error that no `try` catches is raised (with every function and variable still there, before the error ends the script), says where, and takes commands after `(debug)`:

```
Stepped to top level of main, line 1
(debug) b shapes:4
1: shapes:4
(debug) c
Breakpoint at area (shapes:2), line 4
(debug) l
w = 3
h = 2
(debug) w
> #0 area (shapes:2), line 4
  #1 top level of main, line 9
(debug) n
```

| Command | Does |
| --- | --- |
| `continue`, `c` | Goes on to a breakpoint or `debug.break()`. |
| `step`, `s` | Goes to the next line, into a function it calls. |
| `next`, `n` | Goes to the next line of this function (or of the one it returns to). |
| `out`, `o` | Goes on until this function has returned. |
| `where`, `w` | The functions running, innermost first. |
| `frame N`, `f N` | Looks at the function N calls up from the innermost: `locals` and `print` show its variables. |
| `locals`, `l` | The local variables there and their values. |
| `print WATCH`, `p WATCH` | The value of a watch expression there: a variable (a local, else a global), and what Nox's expressions make of it without calling anything: `hero.hp`, `items[1]`, `#items`, `-`, `not`, `+ - * / %`, comparisons, `and`, `or`. |
| `break [MODULE:]LINE`, `b` | Stops at that line, in the module looked at when none is named; alone it lists the breakpoints. After the line may come, in this order, `after N` (from the Nth time on), `every N` (then at every Nth), `if WATCH` (only where it is true: `break 12 if hero.hp < 5`) and `log TEXT` (a logpoint: prints TEXT, each `{WATCH}` in it worked out, and goes on: `break 12 log hp is {hero.hp}`). |
| `delete [N]`, `d` | Removes breakpoint N, or all of them. |
| `quit`, `q` | Stops the script with an error of kind `"interrupt"`. |
| `help`, `h` | Lists these. |

An empty line does the last command again, and the end of the input lets the script run on. The scripts run in debug mode, so a little slower; between stops, with no breakpoint set, as fast as ever in it. An application debugs its scripts with `nox_debug_attach`, giving it a function that reads the commands and one that writes what it says.

## One file

`make amalgamation` joins the library into one C file, `build/single/nox.c`, and puts a copy of `nox.h` beside it. An application that would rather not link against a library adds the two to its own sources, whatever it is built with:

```sh
cc -O2 game.c nox.c -lm -o game
```

The build options above work on it the same way (`-DNOX_STACK_MAX=4096`), and it compiles as C99 or as C++98. It is the same code in another shape, not a faster one: against the library the benchmarks move a few percent in both directions, as the compiler arranges one big file differently. `tools/amalgamate.py` makes it and takes the directory to write to as its argument; the file is not kept in the repository. `make single` builds the interpreter and the API tests from it and runs the whole test suite, and CI does so on every change.

## CMake

The makefile is what Nox is developed with. For an application built with CMake there is a `CMakeLists.txt` that gives the same library:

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

The [releases](https://github.com/Aerobird98/nox/releases) are built by `.github/workflows/release.yml`. Every push to `master` replaces the files of the `latest` prerelease, and a tag `vX.Y.Z`, which must be the version of `include/nox.h`, makes a release of its own with that version's part of the changelog, which is kept.

| File | What it holds |
|---|---|
| `nox-windows-x64.zip` | `nox.exe`, built with MinGW; it needs no DLL of the compiler. |
| `nox-linux-x64.tar.gz`, `nox-linux-arm64.tar.gz` | `nox`, linked statically, so that it runs whatever C library the system has. |
| `nox-macos-arm64.tar.gz` | `nox` for a Mac with Apple silicon. |
| `nox-android-arm64.tar.gz` | `nox` for Termux on a phone, built with the Android NDK. |
| `nox-single.zip` | The library as one file, `nox.c`, and `nox.h` (see [One file](#one-file)). |

Each of the first four kinds also has the library `libnox.a`, its header `nox.h`, the licence and these documents: `cc game.c libnox.a -lm` links a program against it. `make DIST=name dist` gathers the same files into `build/dist/name`.

## Editors

`editors/` has syntax highlighting for Visual Studio Code (a TextMate grammar, which Sublime Text and others read too), Vim and Neovim, and nano. [editors/README.md](../editors/README.md) says how to install each.
