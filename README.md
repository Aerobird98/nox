# Nox

Nox is a small and compact dynamically-typed high-level “scripting” language.

- **It’s simple but not simplistic.** – It has a clean, familiar and powerful syntax. The semantics are consistent and intuitive with advanced features like closures and lots of finely tuned details.

- **It’s small, but not dense.** – The VM implementation is rather compact, readable and logical. You can skim the whole thing with ease.

- **It’s fast and efficient.** – A fast single-pass compiler to tight stack-based bytecode, and a compact _value_ representation makes it well suited for a wide range of use-cases. Memory use is strictly contained. The core uses zero static data and it does not leak memory.

- **It’s concurrent.** – Lightweight _fibers_ are core to the execution model and let you organize your scripts into a flock of communicating coroutines.

- **It’s flexible and sustainable.** – It’s an extendable scripting language intended for embedding in applications. It has no dependencies besides a handful of ANSI C library functions and offers an easy-to-use, flexible C API. It compiles cleanly as C99, C++98 or anything later.

## A taste

```
import string;

// Functions are values, and they close over the variables around them.
fun counter(step) {
    var total = 0;
    return fun() { total += step; return total; };
}

def next = counter(5);
print(next(), next());             // 5 10

// Lists, slices, several values at once, and for as an expression.
var words = string.split("the quick brown fox", " ");
var first, rest = words[0], words[1:];
var long = for word in rest { if #word > 3 { string.upper(word) } };
print(first, long);                // the ["QUICK", "BROWN"]

// if and match are expressions too.
fun describe(n) {
    def size = if 0 <= n < 10 { "small" } else { "large" };
    return "%(n) is %(size) and " .. match n % 2 { 0 { "even" } } else { "odd" };
}
print(describe(7));                // 7 is small and odd

// Fibers are coroutines: a function that can pause and carry on later.
var squares = fiber(fun() {
    for i in range(1, 4) { yield i * i; }
});
for square in squares {
    print(square);                 // 1, 4, 9
}
```

## Getting started

Nox lives on [Github][]. It needs nothing but a C99 compiler and `make`:

```
make            # builds ./nox and build/libnox.a
./nox           # starts the interactive REPL (editing, history, completion)
./nox script.nox one two    # runs a script; it finds ["one", "two"] in os.args
./nox -e "print(1 + 2);"    # runs the code given (also --eval)
./nox --version
make test       # runs the test suite (needs Python 3)
```

On Windows use `make.bat` with MinGW. The other targets and build options are in [Building and running](docs/building.md). There is a `CMakeLists.txt` for applications built with CMake, `make amalgamation` gives the library as one `nox.c` to add to a project, and [editors/](editors/README.md) has syntax highlighting for Visual Studio Code, Vim and nano.

## Documentation

- [The language](docs/language.md) – a tour of the syntax and semantics: values, expressions, statements, scope, fibers.
- [Grammar](docs/grammar.md) – the complete formal grammar.
- [Standard library](docs/stdlib.md) – the built-in functions and the `math`, `string`, `list`, `map`, `gc`, `time`, `utf8`, `io` and `os` modules.
- [Embedding](docs/embedding.md) – using Nox from C or C++ through `include/nox.h`.
- [The C API](docs/api.md) – every function and type of `include/nox.h`, by subject.
- [Building and running](docs/building.md) – make targets, build options, the source tree, the REPL.
- [Performance](docs/performance.md) – benchmarks against Lua, Python and Wren.
- [Changelog](CHANGELOG.md) – what changed in each version.
- [Examples](examples/patterns) – eight of the patterns from *Game Programming Patterns* as they come out in Nox: Command, Observer, State, Update Method, Prototype, Flyweight, Event Queue, Type Object.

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

Nox runs in the same class as the reference Lua 5.4 interpreter, and ahead of it on the benchmarks in `bench/`. The numbers and how to reproduce them are in [Performance](docs/performance.md).

## Background

Nox’s based upon [Bob Nystrom][]’s [Lox][] and [Wren][] languages; the former is described in his awesome book: [Crafting Interpreters][]. Nox looks most like JavaScript, mainly because most C-like languages do with some semantics borrowed from [Go][] while its approach to scoping hews closely to [Scheme][]. Written in ANSI C heavily indebted to [Lua][]’s clean and efficient implementation with a **hand-written** lexer and parser. It has **NO** dependencies other than the C standard library.

## Contributing

**Every help is appreciated**. I’m not a language designer nor a full-time developer (heck, not even a programmer!) so if you like this lil’ language and want to improve upon things here, please don’t hesitate to **file an issue** or **open a pull-request**. Ideas — reasonable ones, regarding the language’s semantics are also **welcome**.

I would be glad if this could be useful for someone.

The commit message, code style and testing conventions are in [CONTRIBUTING.md](CONTRIBUTING.md).

## License

It is distributed under the [MIT license][], a short and simple permissive license with conditions _only_ requiring **preservation of copyright and license notices**. Licensed works, modifications, and larger works may be distributed under different terms and without source code.

[github]: https://github.com/Aerobird98/nox
[bob nystrom]: https://github.com/munificent
[crafting interpreters]: http://www.craftinginterpreters.com
[lox]: http://craftinginterpreters.com/the-lox-language.html
[wren]: https://wren.io
[go]: https://golang.org
[scheme]: https://www.scheme.com/tspl4/
[lua]: http://www.lua.org
[mit license]: LICENSE.txt
