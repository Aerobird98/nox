# IDEAS

### MAYBES:

- [x] Maybe use hashtags (`#`) for comments instead of double slashes (`//`) (no block comments like `/\* \*/`).
- [ ] Maybe support only `local` variables.
  - Globals are handy for defining mutually recursive functions,
  - Globals play nicer with the REPL,
  - Globals are resolved at run-time and live as long as needed,
  - Globals are slower,
  - Locals have stack-semantics and true block scope which determines their lifetime,
  - Locals are lexically scoped, therefore can be resolved at compile-time,
  - Locals are faster.
- [ ] Maybe allow implicit variable declarations (assignment == declaration, everything is initialized to `nil`)
- [x] Maybe allow returning from top-level code.
  - Allowing return at the top-level isn’t the worst idea in the world. It would give us a natural way to terminate a script early. You could maybe even use a returned number to indicate the process’s exit code.
- [ ] Maybe print an empty string or `nil` when evaluating a print statement without a value, instead of an error.
- [ ] Maybe treat every statement as an expression.
  - print statement -> evaluates to the value it prints or `nil`,
  - block statements -> last expression’s value or `nil`,
  - if/else statements -> `if`s branch expression value, `else`s or `nil`,
  - while statements -> always evaluates to `true`,
  - var declarations -> evaluates to its initial value or `nil` (plays nice with implicit variable declarations),
  - fun declarations -> evaluates to a first-class function (consider having real literals for them),
- [x] Maybe use the `not` keyword for "logical not" instead of the `!` operator (or allow both, think of `!=`).
- [ ] Maybe use `&&` and `||` operators for "logical and" and "logical or" in adition to the keywords `and` and `or` (only makes sense if we have bitwise operators as well).

### CONSIDERS:

- [ ] Consider support for the modulo `%` operator.
- [ ] Consider support for bitwise operators like `&, |, ^, >>, <<` (fix C’s faulty presedence in this regard).
- [ ] Consider support for compound assignment like `+=, -=, \*=, /=, %=, &=, |=, ^=, <<=, >>=`.
- [ ] Consider support for increment, decrement operators like `++`, `--`.
- [ ] Consider support for C’s ternary (conditional) `?:` operator.
- [ ] Consider support for anonymus functions (arrow sintax?, support only anonym functions?).
- [ ] Consider support for escape sequences in strings like `\\`, `\n`, `\"`, `\r`, `\t`, etc...
- [ ] Consider support for string interpolation like `%(expression)` or `%expression` (instead of `~`, the concatenation operator).
- [ ] Consider support for formating in string interpolation.
- [ ] Consider support for hexadecimal number literals like `0xff`.
- [ ] Consider support for scientific notation in number literals like `0.0314159e02`, `0.0314159e+02` or `314.159e-02`.
- [ ] Consider support for user declared native functions from C (replace print statments).
- [ ] Consider writing an embeding API.
- [ ] Consider writing an embeding guide or a detailed API documentation.
- [ ] Consider writing detailed documentation of the implementation acompanied by useful comments in code.
- [ ] Consider writing detailed documentation of the scemantics.
- [ ] Consider writing down the syntax grammar.
- [x] Consider writing a good, comprehensive test suite (end-to-end).
- [ ] Consider writing an automated test runner.
- [ ] Consider optimizing the language implementation to make it faster, more compact, more elegant and more performant.
  - Register based VM,
  - Computed gotos,
  - More specialized instructions,
    - Dedicated operations for certain constant values,
  - Generational GC with Concurrent Incremental Mark-Sweep and Copying collectors,
  - NAN tagging, a compact value representation,
  - Optimized hash tables,
    - Robin Hood hashing with backwards shifting,
    - Good hash function,
      - It must be deterministic. The same input must always hash to the same number. If the same variable ends up in different buckets at different points in time, it’s gonna get really hard to find it.
      - It must be uniform. Given a typical set of inputs, it should produce a wide and evenly-distributed range of output numbers, with as few clumps or patterns as possible. We want it to scatter values across the whole numeric range to minimize collisions and clustering.
      - It must be fast. Every operation on the hash table requires us to hash the key first. If hashing is slow, it can potentially cancel out the speed of the underlying array storage.
  - Single pass compiler,
  - Vaughan Pratt’s “top-down operator precedence parsing”,
  - Function signatures,
  - Well-defined hard-coded limits.

### IT WOULD BE COOL TO HAVE...:

- [ ] It would be cool to have a proper standard library.
- [ ] It would be cool to have first-class collections.
  - Like Lua tables, with support for all value types as values (and keys),
  - Special `for` loop syntax. -> for k, v in collection: {} # Always require a block.
- [ ] It would be cool to have subscript operators like `[0]` or `[-1]` (for strings and collections) to index into them.
- [ ] It would be cool to have range-like number literals (like `0..10` and `0...10`)
  - Allow them inside subscript operators like `[0..2]` or `[2...5]` (for strings and collections) to get a sub-string or sub-collection from them,
  - `..` -> inclusive range,
  - `...` -> exclusive or half-inclusive range,
  - Handle `-10..0`, `0..-10` or `-1..-10`,
  - Special `for` loop syntax. -> for i in 0..10: {} # Always require a block.

### NOTES ON THE IMPLEMENTATION:

- We could construct one big giant DFA that does all of the lexical analysis for us, a single state machine that recognizes and spits out all of the tokens we need.
- Doing the lexeme to value conversion in the compiler lifts that complexity from the lexer, but it does introduce some redundancy. The work to lex a number literal is awfully similar to the work required to convert a sequence of digit characters to a number value. But there isn’t that much redundancy, it isn’t in anything performance-critical, and it keeps our lexer simpler.
- Most dynamic array implementations have a minimum threshold. I picked the number 8 somewhat arbitrarily. The right way to pick a value for this is to profile against real-world usage and see which constant makes the best performance trade-off between extra grows versus wasted space.
- Since C doesn’t have generic data structures, defining a new struct and manipulation functions each time we need a dynamic array of a different type is a chore. We could cobble together some preprocessor macros to fake generics.
- In the chunk, we store a separate array of integers that parallels the bytecode. Each number in the array is the line number for the corresponding byte in the bytecode. Our encoding of line information is hilariously wasteful of memory, but it does do one thing right: it keeps the line information in a separate array instead of interleaving it in the bytecode itself. Since line information is only used when a runtime error occurs, we don’t want it between the instructions, taking up precious space in the CPU cache and causing more cache misses as the interpreter skips past it to get to the opcodes and operands it cares about.
- The VM’s stack has a fixed size, and we don’t check if pushing a value overflows it. This means the wrong series of instructions could cause our interpreter to crash or go into undefined behavior.
- Using the native stack for Compiler structs does mean our compiler has a practical limit on how deeply nested function declarations can be. Go too far and we could overflow the C stack. Consider artificially limiting this.
- Reading and writing the ip field is one of the most frequent operations inside the bytecode loop. Right now, we access it through a pointer to the current `CallFrame`. That requires a pointer indirection which may force the CPU to bypass the cache and hit main memory. That can be a real performance sink. Storing the frame in a local variable encourages the C compiler to keep that pointer in a register. That speeds up access to the frame’s ip. There’s no guarantee that the compiler will do this, but there’s a good chance it will. Ideally, we’d keep the ip itself in a native CPU register. C doesn’t let us require that without dropping into inline assembly, but we can structure the code to encourage the compiler to make that optimization. If we store the ip directly in a C local variable and mark it register, there’s a good chance the C compiler will accede to our polite request. This does mean we need to be careful to load and store the local ip back into the correct `CallFrame` when starting and ending function calls.
- Emitting the `OP_NEGATE` instruction after the operands does mean that the current token when the bytecode is written is not the - token. That _mostly_ doesn’t matter, except that we use that token for the line number to associate with that instruction.

  This means if you have a multi-line negation expression, like:

  ```
  print -
    true;
  ```

  Then the runtime error will be reported on the wrong line. Here, it would show the error on line 2, even though the - is on line 1. A more robust approach would be to store the token’s line before compiling the operand and then pass that into `emitByte()`.

- We wrap every function in an `ObjClosure`, even if the function doesn’t actually close over and capture any surrounding local variables. This has a performance cost, but it simplifies the VM because we can always assume that the function we’re calling is an `ObjClosure`.
- In the yet-to-be-implemented GC’s sweep phase, we don’t need to reset the mark. We can just use another number as the "traversed" mark for the next traversal. We can increment the mark at each traversal, and wrap it around a fixed bound that must be higher than the total number of colors we need, plus one. This saves us one write per non-freed object, which is nice.
- Error handling is rather... parse. All errors are fatal and immediately halt the interpreter. There’s no way for user code to recover from an error.
- A quality REPL handles input that spans multiple lines gracefully and doesn’t have a hardcoded line length limit.

### EXPECTATIONS:

- **Extending is easy**: It has been designed to work together with C. The VM offers a small, yet flexible C API. Binding to C libraries is simple, often enough a few lines suffice. Even beginners can write a binding in minutes without studying huge manuals. Compared to other language’s binding mechanisms, it’s C API effectively provides a shield between the internals of the VM and the outer world. One does not have to care about internal structures of the VM or even the garbage collector.
- **Embeding is easy**: The core uses zero static data. All C APIs require a single opaque handle which carries along the complete state of the VM. Memory use is strictly contained. The core does not leak memory. Even custom memory allocation functions can be used. It’s easy to use multiple completely independent interpreters in a single process if there should be a need. It needs only a handful of ANSI C library functions for operation. And even these can be further reduced. It has excellent portability to even the most restricted embedded environments.
- **It can be sandboxed**: it’s easy to restrict access to library functions on a function-by-function basis. Memory use as well as CPU usage can be restricted, too. Removing certain dangerous library functions or (better yet) just offering a handful of "safe" functions for use by user-written code is easy. It’s even possible to manage multiple protection domains with different privilege levels in the same VM. It can be sandboxed _in_ itself and with standard in-language calls, providing for maximum flexibility at minimum cost.
- **It is simple, but not simplistic**: It has a simple, yet powerful syntax. The semantics are consistent and intuitive. Beginners can use it right away. Teaching it is easy. It also has advanced features like closures and lots of finely tuned details. All of these make it attractive for professional developers, too. But none of these features get in the way of beginners.

### PLANS WITH THE LANGUAGE – A FICTIONAL VIDEO-GAME CONSOLE:

In the future I want to build a fictional video-game console (like pico-8) that uses this as its coding language.

It would have limitations like a display of 127x127px/60fps with 16 colours, 32kb of cartridge size, 4-channel chip-blerps, a maximum of 256 8x8 sprites and 128x32 map cels.

It would have tools for editing code, music, sound, sprites and maps built right into the console. It would also have a built-in cartridge browser for searching carts from a collection.

Cartridges would be stored as plain text in the console’s virtual drive.

It would run on anything with a ~700MHz CPU (like on a Raspberry PI Zero).
