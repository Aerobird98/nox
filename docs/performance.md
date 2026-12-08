# Performance

The programs in `bench/` exercise one part of the interpreter each, and every one has an idiomatic Lua and Python version next to it. Timed with `python3 tools/bench.py --runs 10 --lua --python` (the best of ten runs of the whole process, in seconds) on Linux x86-64 with GCC 13 at `-O3`:

| benchmark | what it stresses           | Nox 0.16.9 | Lua 5.4.6 | Python 3.13 |
| --------- | -------------------------- | ---------- | --------- | ----------- |
| closure   | closure calls and upvalues | 0.029      | 0.032     | 0.127       |
| fib       | recursive function calls   | 0.053      | 0.056     | 0.114       |
| fiber     | fiber switches             | 0.036      | 0.129     | 0.096       |
| list      | list append, read, write   | 0.045      | 0.166     | 0.168       |
| loop      | arithmetic in nested loops | 0.080      | 0.092     | 0.323       |
| map       | maps with many string keys | 0.045      | 0.061     | 0.107       |
| objects   | maps used as records       | 0.039      | 0.046     | 0.105       |
| string    | split, join and appending  | 0.049      | 0.064     | 0.043       |

[Wren][] is the closest relative of Nox, so it is a reference point too (`--wren`). The same programs on Windows x86-64, Nox built with MinGW-w64 GCC 16 at `-O3` against the official `wren_cli` 0.4.0 release:

| benchmark | Nox 0.16.9 | Wren 0.4.0 |
| --------- | ---------- | ---------- |
| closure   | 0.017      | 0.041      |
| fib       | 0.027      | 0.067      |
| fiber     | 0.024      | 0.045      |
| list      | 0.028      | 0.463      |
| loop      | 0.051      | 0.098      |
| map       | 0.027      | 0.324      |
| objects   | 0.038      | 0.103      |

Two more programs are about objects: classes with fields and methods in every language (metatables in Lua). On the same Linux machine, with Nox 0.42.1 and the official `wren_cli` 0.4.0 release for Linux:

| benchmark | what it stresses                         | Nox 0.42.1 | Wren 0.4.0 | Lua 5.4.6 | Python 3.13 |
| --------- | ---------------------------------------- | ---------- | ---------- | --------- | ----------- |
| method    | method calls on two long-lived objects   | 0.103      | 0.116      | 0.174     | 0.238       |
| instances | short-lived objects with three methods   | 0.084      | 0.110      | 0.142     | 0.133       |

Wren is the hard one to match here: its classes are a type of their own, a field is a numbered slot and a method is found by a number the compiler worked out. A Nox object is a map whose class is its parent, and up to 0.42.0 every call and field access looked its name up, which left Nox about a tenth behind. Now each `object->name(...)` and `object.name` in the code remembers the class of the last object it saw and what it found for it, the function or the place of the field, and uses that again while the class stays the same. The two interpreters run nearly the same number of machine instructions on these programs.

There is no Wren version of the string benchmark: joining a hundred thousand strings takes Wren 0.4.0 close to a minute, which measures its `join` and not the interpreter.

These are small programs and the numbers move with the machine and the compiler, so read them as an order of magnitude: Nox runs in the same class as the reference Lua interpreter. Run `make bench` to measure on your own machine.

## Garbage collection pauses

The collector is incremental: a cycle is split into steps that run as the script allocates. What matters for a game or anything interactive is the longest single step, since that is how long the script is held up. The programs in `bench/gc/` measure it (`make NOX_FLAGS=-DNOX_GC_TRACE`, then run them); here against the stop-the-world collector Nox had up to 0.28, on Linux x86-64 with GCC 13 at `-O3`:

| program | what it does                                    | longest pause before | longest pause now | peak heap before | peak heap now |
| ------- | ----------------------------------------------- | -------------------- | ----------------- | ---------------- | ------------- |
| frames  | 5,000 entities updated for 300 frames           | 3.4 ms               | 0.2 ms            | 5.9 MB           | 7.1 MB        |
| tree    | a tree of 262,000 nodes, many short-lived trees | 25 ms                | 0.1 ms            | 64 MB            | 62 MB         |
| heap    | 300,000 records in one list, steady garbage     | 87 ms                | 0.4 ms            | 205 MB           | 210 MB        |
| table   | 300,000 records in one map, keys come and go    | –                    | 0.4 ms            | –                | 199 MB        |
| copies  | a 1,000,000-item list copied again and again    | –                    | 0.8 ms            | –                | 57 MB         |
| deep    | 50,000 nested calls, garbage made at the bottom | –                    | 0.4 ms            | –                | 34 MB         |

The total time spent collecting and the running time of the programs stayed the same or went down. The heap peaks a little higher because the script keeps allocating while a cycle is under way. No object is marked in one piece: a long list, a large map and the stack of a parked fiber all go a thousand or two entries at a time, and one large allocation does not buy one long step, so `heap` and `table`, each with 300,000 records in a single object, are held up no longer than the others. In `copies` most of the longest step is the system allocator freeing an 8 MB block.

The running stack is not gone through in one go either. Frames that wait on a call cannot change, so they are marked a piece at a time, once per cycle, and only what has run since is looked at again; `deep` used to be held up for one to three milliseconds by its 250,000 stack slots. Noticing that a waiting frame runs again costs nothing on a return: it rides on the comparison the interpreter makes there anyway. What is still marked in one go at the start and the end of a cycle is small: the frame that is running, the global variables and the values the host holds on to.

[wren]: https://wren.io
