# Nox

Nox is a small, fast scripting language made to live inside other programs.

- **It’s simple but not simplistic.** – A clean, familiar syntax with closures, classes, fibers and lots of finely tuned details. The semantics are consistent and hold no surprises.

- **It’s small, but not dense.** – The VM is compact, readable and logical. You can skim the whole thing with ease.

- **It’s fast and efficient.** – A single-pass compiler to tight bytecode and NaN-boxed values put it ahead of Lua 5.4 and Wren 0.4.0 on its own benchmarks. Memory use is strictly contained: the core has no static data and does not leak.

- **It’s built around fibers.** – Lightweight coroutines are core to the execution model and let you organize your scripts into a flock of cooperating tasks.

- **It’s made to be embedded.** – One header, no dependencies beyond the C standard library, and a C API where errors never `longjmp` through your code. It compiles cleanly as C99, C++98 or anything later.

## A taste

```nox
class Ship {
  var name;
  var speed = 0;

  fun init(self, name) { self.name = name; }
  fun boost(self, by) { self.speed += by; return self; }
}

var fleet = for name in ["Nova", "Lumen", "Vesper"] { Ship(name) };
fleet[1]->boost(3)->boost(4);

for ship in fleet {
  def pace = if ship.speed > 5 { "cruising" } else { "docked" };
  print("%(ship.name:-7) %(pace)");
}

var countdown = fiber(fun() {
  for n in range(3, 0, -1) { yield n; }
});

for n in countdown { print(n); }
```

## Getting started

Nox lives on [GitHub][]. It needs nothing but a C99 compiler and `make`:

```
make            # builds ./nox and build/libnox.a
./nox           # starts the interactive REPL (editing, history, completion)
./nox script.nox one two    # runs a script; it finds ["one", "two"] in os.args
./nox -e "print(1 + 2);"    # runs the code given (also --eval)
./nox -c script.nox         # looks for mistakes without running it (also --check)
./nox -p script.nox         # runs it and tells where its time went (also --profile)
./nox -C script.nox         # runs it and writes which lines ran into lcov.info
./nox -d script.nox         # runs it in the debugger (also --debug)
./nox -f a.nox b.nox        # formats the scripts in place (also --format)
./nox --lsp                 # the language server editors start (see editors/)
./nox --dap                 # the debugger editors start
./nox --version
make test       # runs the test suite (needs Python 3)
```

Or take it built: the [latest release](https://github.com/Aerobird98/nox/releases/tag/latest) has the interpreter, the library and its header for Windows, Linux, macOS and Termux, made from the newest `master`.

On Windows use `make.bat` with MinGW. The other targets and build options are in [Building and running](docs/building.md). There is a `CMakeLists.txt` for applications built with CMake, `make amalgamation` gives the library as one `nox.c` to add to a project, and [editors/](editors/README.md) has support for Visual Studio Code (errors as you type, completion, the debugger, tests) and syntax files for Vim and nano.

## Documentation

Start here:

- [A first hour with Nox](docs/tutorial.md) – the language step by step, each step a script and what it prints.

The language:

- [The language](docs/language.md) – a tour of the syntax and semantics: values, expressions, statements, scope, fibers.
- [Standard library](docs/stdlib.md) – the built-in functions and modules.
- [Grammar](docs/grammar.md) – the complete formal grammar.
- [Examples](examples/patterns) – seventeen patterns from *Game Programming Patterns* and the turn-based game loop of Hauberk, written in Nox.

Using it:

- [Tools](docs/tools.md) – checking, formatting, profiling, coverage, tests and the debugger.
- [Editors](editors/README.md) – Visual Studio Code, Vim and nano.
- [Embedding](docs/embedding.md) – using Nox from C or C++ through `include/nox.h`.
- [The C API](docs/api.md) – every function and type of `include/nox.h`, by subject.

Working on it:

- [Building and running](docs/building.md) – make targets, build options, testing Nox itself, the source tree, the REPL.
- [Performance](docs/performance.md) – benchmarks against Lua, Python and Wren.
- [Changelog](CHANGELOG.md) – what changed in each version.

## Embedding

Nox is made to live inside another program. The whole API is one header, each VM is independent, and errors never `longjmp` through your code:

```c
#include "nox.h"

// A native function: arguments are at stack indices 1..argc.
static int add(NoxVM *vm, int argc) {
    double a = nox_check_number(vm, 1);  // Reports an error on a bad argument.
    double b = nox_check_number(vm, 2);
    nox_push_number(vm, a + b);
    return 1;                            // One result, on top of the stack.
}

int main(void) {
    NoxVM *vm = nox_new(NULL);           // Or pass a NoxConfig.
    nox_open_base(vm);
    nox_register(vm, "add", add);

    nox_eval(vm, "script", "fun twice(x) { return add(x, x); }");

    nox_get_global(vm, "twice");         // Call a script function from C.
    nox_push_number(vm, 21);
    if (nox_call(vm, 1) == NOX_OK) {
        printf("%g\n", nox_to_number(vm, -1));  // 42
        nox_pop(vm, 1);
    }

    nox_free(vm);
}
```

More in [Embedding](docs/embedding.md).

## Performance

The best of ten runs, in seconds, of the programs in `bench/`, measured with Nox 0.62.0 (Linux x86-64, GCC 13 at `-O3`; Lua 5.4.6, LuaJIT 2.1 with its JIT, Wren 0.4.0, Python 3.13; Wren was measured with Nox 0.58.5):

| benchmark | Nox   | Lua   | LuaJIT | Wren  | Python |
| --------- | ----- | ----- | ------ | ----- | ------ |
| closure   | 0.021 | 0.023 | 0.002  | 0.043 | 0.093  |
| fib       | 0.038 | 0.041 | 0.005  | 0.076 | 0.079  |
| fiber     | 0.030 | 0.089 | 0.046  | 0.050 | 0.071  |
| instances | 0.058 | 0.100 | 0.002  | 0.079 | 0.100  |
| list      | 0.036 | 0.117 | 0.085  | 0.543 | 0.128  |
| loop      | 0.059 | 0.065 | 0.005  | 0.122 | 0.233  |
| map       | 0.033 | 0.042 | 0.017  | 0.364 | 0.077  |
| method    | 0.078 | 0.136 | 0.002  | 0.085 | 0.187  |
| objects   | 0.024 | 0.032 | 0.001  | 0.102 | 0.074  |
| string    | 0.019 | 0.043 | 0.103  | –     | 0.028  |

What each one measures, and how to run them yourself, is in [Performance](docs/performance.md).

## Origin

Nox started in 2020 as a weekend fork of [Lox][] from [Crafting Interpreters][]. It grew slowly for a few years, then suddenly got serious: today it is a small, embeddable language that beats Lua 5.4 and even Wren 0.4.0 on its own benchmarks.

It owes the most to [Bob Nystrom][]: Lox gave it its bones and [Wren][] its fibers and much of its spirit. Its C API and its collector follow [Lua][]’s lead.

## Contributing

Issues and pull requests are welcome, and so are ideas about the language. How commits, code and tests are written is in [CONTRIBUTING.md](CONTRIBUTING.md).

## License

Nox is distributed under the [MIT license][].

Not to be confused with [nox][nox-python], the Python test automation tool.

[github]: https://github.com/Aerobird98/nox
[bob nystrom]: https://github.com/munificent
[crafting interpreters]: https://craftinginterpreters.com
[lox]: https://craftinginterpreters.com/the-lox-language.html
[wren]: https://wren.io
[lua]: https://www.lua.org
[nox-python]: https://nox.thea.codes
[mit license]: LICENSE.txt
