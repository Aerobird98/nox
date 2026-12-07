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

There is no Wren version of the string benchmark: joining a hundred thousand strings takes Wren 0.4.0 close to a minute, which measures its `join` and not the interpreter.

These are small programs and the numbers move with the machine and the compiler, so read them as an order of magnitude: Nox runs in the same class as the reference Lua interpreter. Run `make bench` to measure on your own machine.

[wren]: https://wren.io
