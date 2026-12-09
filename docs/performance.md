# Performance

Each program in `bench/` exercises one part of the interpreter and has an idiomatic Lua, Wren and Python twin. The best of ten runs of the whole process, in seconds, measured on 2026-12-09 on Linux x86-64 with GCC 13 at `-O3` (the Wren column is from the day before, on the same kind of machine):

| benchmark | what it stresses                        | Nox 0.58.5 | Lua 5.4.6 | Wren 0.4.0 | Python 3.13 |
| --------- | --------------------------------------- | ---------- | --------- | ---------- | ----------- |
| closure   | closure calls and upvalues              | 0.022      | 0.025     | 0.043      | 0.094       |
| fib       | recursive function calls                | 0.039      | 0.042     | 0.076      | 0.084       |
| fiber     | fiber switches                          | 0.032      | 0.089     | 0.050      | 0.076       |
| instances | short-lived objects with three methods  | 0.059      | 0.100     | 0.079      | 0.100       |
| list      | list append, read, write                | 0.037      | 0.117     | 0.543      | 0.124       |
| loop      | arithmetic in nested loops              | 0.061      | 0.067     | 0.122      | 0.248       |
| map       | maps with many string keys              | 0.033      | 0.042     | 0.364      | 0.078       |
| method    | method calls on two long-lived objects  | 0.079      | 0.150     | 0.085      | 0.182       |
| objects   | maps used as records                    | 0.026      | 0.032     | 0.102      | 0.077       |
| string    | split, join and appending               | 0.021      | 0.046     | –          | 0.031       |

Wren has no string number: joining a hundred thousand strings takes Wren 0.4.0 close to a minute, which measures its `join` and not the interpreter.

Classes are where Wren is hardest to match. Its fields are numbered slots and its methods are found by a number the compiler worked out, while a Nox object is a map whose parent is its class. Nox makes up for it by having each `object->name(...)` and `object.name` remember the class it saw last and what it found there.

These are small programs, and the numbers move with the machine and the compiler: read them as an order of magnitude. To measure on your own machine:

```
make bench                                    # Nox alone
python3 tools/bench.py --lua --wren --python  # with the others (--lua-bin, --wren-bin name them)
python3 tools/bench.py --save before.json     # then, after a change:
python3 tools/bench.py --compare before.json
```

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
