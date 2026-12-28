# Inside Nox

For whoever changes Nox itself: where the source is, and the rules that code inside the VM keeps.
[The checks](checks.md) lists every test and check of the implementation.

## The source tree

The source is split into a small library and a command line interpreter.
Internal names are prefixed with `nox`, public ones with `nox_`.

| Place | What is in it |
| --- | --- |
| `include/nox.h` | The public C API, the only header an embedding application needs. |
| `src/` | The library (`build/libnox.a`): lexer, compiler, VM, objects, tables and memory. |
| `src/lib_base.c` | The base library: `print`, `read`, `error`, `range`. |
| `src/lib_std.c`, `src/lib_clone.c`, `src/lib_same.c` | The functions every script has, `clone` and `same` among them. |
| `src/lib_<name>.c` | One file per built-in module; `lib_math.c` has its functions in `fmath.c`. |
| `cli/` | The `nox` executable, built only on top of `nox.h`. |
| `cli/main.c`, `cli/repl.c`, `cli/line.c` | What runs scripts; the REPL, and its line editor. |
| `examples/embed.c` | An embedding example (`make example`). |
| `examples/tutorial/` | The scripts of [the tutorial](tutorial.md), which `tools/tutorial.py` holds the page to. |
| `examples/patterns/` | Programs after Robert Nystrom's *Game Programming Patterns*, and the turn loop of his roguelike Hauberk. |
| `tests/api/api_test.c` | Tests for the C API, run by `make test`. |
| `tests/unit/unit_test.c` | Tests of the inside of the library, built against the headers of `src/`. |

The built-in modules are `math`, `string`, `list`, `map`, `gc`, `time`, `utf8`, `json`, `serial`, `io` and `os`.
A module uses the public header wherever that costs no speed (see [CONTRIBUTING.md](../CONTRIBUTING.md#tests)).

The patterns are Command (with undo and redo), Flyweight, Observer, Prototype, State, Double Buffer, Game Loop, Update Method and Bytecode.
Then come Subclass Sandbox, Type Object, Component, Event Queue, Service Locator, Dirty Flag, Object Pool and Spatial Partition.
`turn_loop.nox` is the energy-based turn loop.
Each prints what its comments expect, and `make test` runs them all.

The unit tests cover the tokens of the lexer, the bytecode the compiler emits, values, strings, the string table and maps.
They also cover the collector and the state a run leaves the VM in.

## Rules inside the VM

### Separate VMs

Separate VMs share nothing, so `src/` has no mutable global or static data.
It calls no C function that keeps its result in a buffer of its own (`localtime`, `gmtime`, `strerror`, `strtok`).
It calls none that reads numbers by the locale (`strtod`, `atof`, `printf` of a double: use `src/number.h`).

### Conditions that always hold

A condition that holds whatever a script or a host does is written down as `NOX_ASSERT(condition)` (`src/common.h`).
It is checked in the test builds and costs nothing in a release build.
A new instruction with an unusual effect on the stack is taught to `noxVerifyStack` in `src/debug.c` as well.

### Stores into an object

The collector is incremental.
So code that stores a reference into an object that already exists calls `noxBarrier` or `noxBarrierObject` from `src/memory.h` for the value it stores.
An object it has just allocated needs none.
`noxWriteValueArray` and `noxMapSet` do it themselves.
`make stress` finds a store that forgot, provided a test in `tests/gc` exercises it.

### Reordering a list, a map or a fiber

Lists, maps and parked fibers are marked a piece at a time.
Code may move references toward the front inside one: removing from a list, reversing it, closing the gaps of a map.
Or it may swap them wholesale, as a fiber that has run does.
Such code sets the `scanned` field back to 0, which `noxListReordered` does for a list.

### Allocations

An allocation cannot fail where it is made (see "Running out of memory" in `src/memory.c`).
So code that may need a lot of memory at once asks first, at a point where it can still raise an error.
It calls `noxCanAllocate` before building a string, `noxValueArrayRoom` before `noxWriteValueArray` on a list, and `noxMapRoom` before `noxMapSet`.
On false it raises an error of kind `memory`.
Add what the new code does to the script in `tests/api/oom_test.c`.

### One file

The files of `src/` are also compiled as one (`make single`), so a `static` name or a macro of one file must not clash with another's.

### Optimizations

An optimization of the compiler is left out when `NOX_NO_OPTIMIZE` is 1 (`src/common.h`).
