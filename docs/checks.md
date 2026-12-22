# The checks

For whoever changes Nox itself: every test and check of the implementation, and which change each must pass for.
[Inside Nox](internals.md) describes the source, and [CONTRIBUTING.md](../CONTRIBUTING.md#tests) says what a change brings with it.

| Command | Checks | Must pass for |
| --- | --- | --- |
| `make test` | The test suite: scripts, the command, the editors' servers, the C API, the inside of the library, the documents. | Every change. |
| `make sanitize` | The tests, built with AddressSanitizer and UndefinedBehaviorSanitizer. | Changes to the VM, the compiler or the garbage collector. |
| `make msan` | The tests, built with MemorySanitizer (Clang only): a read of memory that was never written. | The same. |
| `make stress` | The tests with the sanitizers and the garbage collector at its most disruptive. | The same. |
| `make threads`, `make tsan` | Eight VMs at once, each in a thread of its own; `tsan` under ThreadSanitizer. | `make tsan`: changes to `src/`. |
| `make fuzz`, `make libfuzzer` | Scripts made by damaging real ones: Nox must not crash, misread memory or hang. | `make fuzz`: changes to the lexer, the compiler or the VM. |
| `make grammar` | Scripts made from the rules of [grammar.md](grammar.md), compiled and run with the sanitizers on. | Changes to the syntax. |
| `make api-fuzz` | The C API, driven with random sequences of calls against a model of the stack. | Changes to the C API. |
| `make property` | Laws of the built-in functions on random values. | – |
| `make metamorphic` | That what must not change a script's output does not. | – |
| `make differential` | That four builds of Nox print the same. | Changes to the optimizations of the compiler. |
| `make analyze` | Every file of `src/` and `cli/`, with Clang's static analyzer and cppcheck. | Every change. |
| `make valgrind` | The tests under Valgrind's memcheck. | – |
| `make big-endian` | The tests on IBM Z (s390x) under QEMU. | – |
| `make mutation` | What the tests would miss: small changes to `src/*.c` that no test notices. | – |
| `make cxx` | That the sources are also valid C++98; see [Building](building.md). | Every change. |
| `make single` | The whole test suite on the library joined into one file. | – |
| `make coverage` | Which lines of `src/` the tests reach. | – |
| `make bench` | The time of the benchmarks in `bench/`. | – |

A dash means that no change has to pass it before it is committed.

## Internal checks

`-DNOX_ASSERTS` turns on the internal checks.
`make sanitize`, `make stress`, `make msan`, the fuzzers and `make GG=1` all use them.

- Every function the compiler makes is followed path by path.
  Each instruction must find its values on the stack, and the stack must stay within the room the VM makes for the function.
- Every push, pop and peek of the VM stays within the stack and the running frame.
- Every cast of a value checks its type.
- A few more invariants are written as `NOX_ASSERT` in `src/`.

A failed check prints where it was and aborts.

## make stress

It runs the tests twice.
First it makes a full collection on every allocation.
Then it runs a sliver of an incremental cycle on every allocation, with the collector’s invariant checked at the end of every cycle.

At the end of a cycle it also checks the whole heap.
Every reference held by an object, a root or the set of interned strings must be to an object that is still there.
A big heap is checked every few cycles.

## make threads and make tsan

The VMs run scripts that use dates, number text, JSON and the collector (POSIX threads, `tests/threads/`).
Each must print what the same script prints alone.

ThreadSanitizer reports any memory two threads touch without an order between them.
`tests/threads/tsan.supp` lists what is the C library's own business.
CI runs both.
The API tests also run scripts under a locale with a decimal comma, which must not change how numbers are read and written.

## make fuzz and make libfuzzer

`make fuzz` runs 100,000 scripts made by damaging the ones in `tests/`, `examples/` and `fuzz/corpus/` at random.
The damage includes pieces of the language from `fuzz/nox.dict`.
`FUZZ_COUNT` and `FUZZ_SEED` change how many and which.
A script that breaks something is left in `fuzz-last.nox`.

`make libfuzzer` does the same with Clang's libFuzzer for `FUZZ_TIME` seconds, with the same dictionary.
It keeps the scripts that reached new code in `build/corpus` (`FUZZ_DIR`).
`make fuzz-merge` shrinks that folder to the fewest scripts that reach as much.

CI runs both and keeps the folder in its cache between runs.
A daily job (`.github/workflows/fuzz.yml`) fuzzes for 50 minutes to grow it.

A script it finds goes into `tests/fuzz/`, cut down to what matters, in the commit that fixes it.
New syntax or a new built-in name goes into `fuzz/nox.dict` too, so that the fuzzers try it.

## make grammar

It makes 3,000 scripts (`GRAMMAR_COUNT`).
A script may still be refused for what the grammar does not say: a name declared twice, `break` outside a loop, too many of something.
Any other syntax error means that the grammar allows what the compiler does not, and the script is left in `grammar-fail.nox`.
A script that breaks Nox is left in `grammar-last.nox`.
CI runs it with a different `FUZZ_SEED` every time.

`docs/grammar.md` is the grammar the fuzzers make scripts from: a change to the syntax changes it in the same commit.

## make api-fuzz

It runs 3,000 random sequences of calls (`API_FUZZ_COUNT`, `fuzz/api.c`).
The calls are pushes, pops, lists and maps, handles, and collections at any moment.
Scripts call back into C functions that make calls of their own.

A model of the stack window is checked after every call.
It knows how many values the window holds, their types, and the value of each nil, boolean, number and string.
A few laws are checked too: appending makes a list one longer, and a map gives back what was stored.
`nox_next` visits as many entries as `nox_len` counts, and every userdata is finalized.

A tenth as many sequences run again with a slice of collection at every allocation.
The failing sequence is left in `api-last.bin`.
`NOX_API_TRACE=1 build/api-fuzz api-last.bin` lists its calls.

A new function of the API is taught to `fuzz/api.c`.

## make property

The laws are in `fuzz/properties.nox`.
A sort orders and keeps its items and is stable.
`join` undoes `split`, `json.decode` undoes `json.encode`, and `utf8` puts back what it takes apart.
List and map operations agree with a model, and `\` and `%` agree.
A failure names the property, the seed and the values.

A new built-in function with a law to keep (an inverse, an order) gets a property in `fuzz/properties.nox`.

## make metamorphic

It makes 2,000 scripts (`METAMORPHIC_COUNT`) as `make grammar` does and runs each twice: plain, and with changes that must not matter.
The changes are `gc.collect();` before every statement and a block around every expression or assignment statement.
Both stay on the same line, so that every error keeps its line.

What the two write, their errors and what they leave in the names of the prelude must be the same.
They are compared up to where a limit (steps, memory, nesting) stopped one of them.
A pair that differs is left in `grammar-fail.nox`.

## make differential

It compares what each build prints for the test scripts, the fuzz seeds and 2,000 scripts made from the grammar (`DIFF_COUNT`).

| Build | What it is |
| --- | --- |
| Default | NaN boxing and computed gotos. |
| Portable | `NOX_NAN_BOXING=0`, `NOX_COMPUTED_GOTO=0`. |
| Unoptimized | `NOX_NO_OPTIMIZE=1`: no constant folding and no fused instructions. |
| 32-bit | `-m32`, with `DIFF_M32=1`; it needs `gcc-multilib`. |

`tools/differential.py` compares them with the first build and prints the first lines that differ.
A run that a limit stopped is compared up to the limit.
Where an error says what a value was read from, only its type is compared, since the optimizations change what the VM can tell.
CI runs it with the 32-bit build.

The builds with and without it, NaN boxing or a tagged union, and 64 or 32 bits must print the same.

## make analyze

The analyzers look at the files without running them, and the target needs cppcheck.
Any finding fails, in CI too.
A finding that is wrong is silenced where it is (`// cppcheck-suppress id`), with a comment that says why, not for the whole project.

## make valgrind and make big-endian

`make valgrind` uses a build that sends every allocation to the host's allocator (`NOX_POOL=0`).
A read of memory that was never written or was freed fails, and so does a leak.

It takes several minutes, so CI runs it weekly (`.github/workflows/weekly.yml`), together with `make big-endian`.
`make big-endian` needs `gcc-s390x-linux-gnu` and `qemu-user`.
Nox is tested on 32-bit systems (`make differential DIFF_M32=1`) but makes no promise about big-endian ones.
The weekly run says whether they work.

## make mutation

`tools/mutate.py` makes 200 mutants of `src/*.c` (`MUTATION_COUNT`, picked by `FUZZ_SEED`).
Each is one small change, such as `<` to `<=`, `+` to `-` or `true` to `false`.
It builds each in a copy under `build/mutation/` and runs the tests.

A mutant that no test notices survives.
`build/mutation/report.md` lists the survivors with their place and change.
A survivor needs a test, or is a change that does not matter (an equivalent mutant).

The tool only reports and never fails on the score.
CI runs 300 mutants weekly and shows the report in the run's summary.
`python3 tools/mutate.py src/table.c` mutates only the files given.

Look at the survivors of the weekly run in the code you touch.

## make single

It builds the interpreter and the API tests from the one file of `make amalgamation` (see [Building](building.md#one-file)).
CI does so on every change.

## make coverage

It uses Clang's source-based coverage.
`build/coverage/summary.txt` has a line per file, and `build/coverage/html/index.html` shows each line.
CI keeps the report as an artifact of each run.

## make bench

| Option of `tools/bench.py` | Does |
| --- | --- |
| `--save before.json` | Keeps the times of a run. |
| `--compare before.json` | Shows the speedup of a change against a kept run. |
| `--lua`, `--wren`, `--python` | Times idiomatic versions of the same programs in Lua, Wren and Python. |
| `--lua-bin`, `--wren-bin` | Name the interpreters; Wren's is `wren_cli`. |
| `--count` | Counts the instructions each runs under valgrind's callgrind, which tells a change of 1% apart. |
| `--fail 3` | With `--compare`, fails when a benchmark runs more than 3% more. |

CI checks every pull request against its base with `--count --compare --fail 3`.
