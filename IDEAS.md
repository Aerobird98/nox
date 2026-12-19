# IDEAS

What Nox might still become, and what it decided not to. Ideas that were done are in the [changelog](CHANGELOG.md) and the [docs](docs/).

## OPEN

- [ ] A generational collector beside the incremental one.
  - **Status:** Deferred. The pauses are short already; this would be about throughput, and is worth doing once a real program shows the collector is what holds it back.
- [ ] Saving compiled bytecode and loading it back, to ship a program without its source and start it faster.
  - **Status:** Deferred.
- [ ] Weak references, for caches and lists of listeners that should not keep their objects alive.
  - **Status:** Deferred.
- [ ] A buffer of bytes as a type of its own, for binary files and data handed to the host.
  - **Status:** Deferred.
- [ ] Indexing, length and iteration for classes: `[]`, `#` and `for ... in` asking functions of the class, for containers written in Nox.
  - **Status:** Deferred. A few days of work, and nothing has needed it yet.
- [ ] `%`, `\` and `**` for classes, beside the `+`, `-`, `*` and `/` they have.
  - **Status:** Deferred. The four are enough for vectors and money; the list of operators is closed on purpose.
- [ ] A built-in small vector type: two to four numbers that are equal by value and can be the key of a map.
  - **Status:** Deferred. A value is 8 bytes, so a vector would still be an object of its own and roughly twice as fast as a map, no more; a class or a userdata with operators does the job. Worth another look if a real program shows that making vectors is what holds it back.
- [ ] A column beside the line in error messages and traces.
  - **Status:** Deferred. It touches everything from the lexer to the errors.

## DECIDED AGAINST

- Declarative style: only pure functions and expressions, no statements with side effects.
- A hashtag `#` for comments: it is the length operator.
- “Short” multiplication like `2 (2 + 2)` for `2 * (2 + 2)`.
- Signed number literals like `-1`: the negation operator does the job.
- `++` and `--`: `+= 1` is enough.
- C’s `?:` operator: `if` is an expression, `if c { a } else { b }`.
- Leaving out semicolons.
- Implicit declaration, where assigning to an unknown name declares it.
- Loose arity checking, where missing arguments are `nil` and extra ones are dropped: arity stays strict.
- Prototype-based objects in scripts: a map can have a parent it reads missing keys from, but only the host can set one (`nox_set_parent`). Scripts have `class`, and one object model is enough.
- Finch-like objects and messages, where everything is an object: `->` already calls the functions of the built-in types (`s->upper()`), and the rest would be another language.
- Overloading by arity, so `fun f(a) {}` and `fun f(a, b) {}` are two different functions: a function is a value, and `var g = f;` could not tell which one it means.
- Robin Hood hashing: maps keep their entries in order beside a small index, globals are numbered and fields are remembered at each place they are read, so little is left for a better probe sequence to win.
- A register-based VM: a rewrite of the compiler and the interpreter, when the stack VM with its fused instructions already keeps up with register-based ones (see [performance](docs/performance.md)).

## PLANS WITH THE LANGUAGE — A COMFORTABLE DESIGN-ORIENTED 2D VIDEO-GAME ENGINE WITH THIS AS ITS SCRIPTING LANGUAGE

This plan became [Lucerna](https://github.com/Aerobird98/lucerna), a roguelike engine on SDL3 with its games written in Nox. The first dream of it, as it was written down:

“It has been built for performance through leveraging the vulkan API. It has been designed to provide simple APIs for making 2D games, so that you feel comfortable, whatever you’re making. It aims to rely on as few dependencies as possible, easy to build on most platforms and games made with it are easy to share. Much like dome for Wren with additional creativity-boosting restrictions borrowed from the likes of Pico-8, TIC-80 and others. A fictional console maybe? A small computing ecosystem like uxn? Develop real hardware for it like playdate?”
