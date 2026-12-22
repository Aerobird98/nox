# Why Nox is the way it is

What Nox decided not to be, and why.
Ideas that are still open are [issues](https://github.com/Aerobird98/nox/issues?q=is%3Aissue+is%3Aopen+label%3Aenhancement), and what was done is in the [changelog](../CHANGELOG.md).

- Declarative style: only pure functions and expressions, no statements with side effects.
- A hashtag `#` for comments: it is the length operator.
- “Short” multiplication like `2 (2 + 2)` for `2 * (2 + 2)`.
- Signed number literals like `-1`: the negation operator does the job.
- `++` and `--`: `+= 1` is enough.
- C’s `?:` operator: `if` is an expression, `if c { a } else { b }`.
- Leaving out semicolons.
- Implicit declaration, where assigning to an unknown name declares it.
- Loose arity checking, where missing arguments are `nil` and extra ones are dropped: arity stays strict.
- Prototype-based objects in scripts: a map can have a parent it reads missing keys from, but only the host can set one (`nox_set_parent`).
  Scripts have `class`, and one object model is enough.
- Finch-like objects and messages, where everything is an object: `->` already calls the functions of the built-in types (`s->upper()`), and the rest would be another language.
- Overloading by arity, so `fun f(a) {}` and `fun f(a, b) {}` are two different functions: a function is a value, and `var g = f;` could not tell which one it means.
- Robin Hood hashing: maps keep their entries in order beside a small index, globals are numbered and fields are remembered at each place they are read, so little is left for a better probe sequence to win.
- A register-based VM: a rewrite of the compiler and the interpreter, when the stack VM with its fused instructions already keeps up with register-based ones (see [performance](performance.md)).
