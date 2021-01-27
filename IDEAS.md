# IDEAS

## CONSIDERS

- [x] Consider support for imperative programing paradigms.
- [x] Consider support for functional programing paradigms.
- [ ] Consider support for prototype-based programing paradigms.
  - Finch-like objects and messages.
- [ ] Consider support for object-oriented programing paradigms.
  - Wren-like classes, instances, fields and methods.
- [ ] Consider support for block-comments like `/* */`.
- [x] Consider support for `#` for comments instead of `//`.
- [x] Consider using the `not` keyword for "logical not" in addition to the `!` operator.
- [ ] Consider support for the modulo `%` operator.
- [ ] Consider support for an integer division operator like `//`.
- [ ] Consider support for bitwise operators like `&`, `|`, `^`, `<<` or `>>` with also fixing C’s presedence.
- [ ] Consider using the `&&` and `||` operators for "logical and" and "logical or" in addition to the keywords `and` and `or`.
- [ ] Consider support for compound assignment like `+=`, `-=`, `\=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=` or `>>=`.
- [ ] Consider support for increment, decrement operators like `++` or `--`.
- [ ] Consider support for C’s ternary (conditional) `?:` operator.
- [ ] Consider support for “short” multiply notation like `2 (2 (2 + 2))` which is the same as `2 * (2 * (2 + 2))`.
- [ ] Consider support for escape sequences in strings like `\\`, `\n`, `\"`, `\r`, `\t`, etc...
- [ ] Consider support for true signed number literals like `-1` or `-1.0` instead of relying on the `-` operator as the only way to define signed numbers.
- [ ] Connsider support for allowing the separation of successive digits with a `_` for readability like `10_000` is `10000`.
- [ ] Consider support for some fancy notations for number literals like `0.0314159e02`, `0.0314159e+02`, `314.159e-02`, `0xff`, `0x1p-2`, `0x1p+2`, `0x1p02`, `0x2.p10`, `0x1.Fp+0` or `0x1.Fp-0`.
- [ ] Consider support for `nan`, `-nan`, `inf` and `-inf` for the results of operations like `0/0`, `1/0` and `-1/0` respectively instead of `1.#IND`, `-1.#IND`, `1.#INF` and `-1.#INF` for consistency.
- [ ] Consider support for real function *literal*s like `fun () {}` or maybe `() => {}`.
  - Handle anonymus functions gracefully.
- [ ] Consider support for string interpolation like `%(expression)` or `%expression` instead of `~`, the concatenation operator.
  - Allow formating in string interpolation.
- [x] Consider support for allowing `return` at the top-level.
  - It would give us a natural way to terminate a script early. We could maybe even use a returned number to indicate the process’s exit code.
  - It makes sense because the top-level is almost like an implicitly created `main` function.
- [ ] Consider support for allowing implicit variable declarations like assignment == declaration with everything initialized to `nil`
  - It would give us a natural way to un-declare a variable and provide a way for safe in-language sandboxing.
  - It would mess up our carefully designed scope rules.
- [ ] Consider support for constant variables declared with `const`.
- [ ] Consider support for multi-value returns like `return 1, 2, 3;`.
- [ ] Consider support for multi-variable declarations like `var a, b, c = 1, 2, 3;` or `var a, b, c;`.
- [ ] Consider support for multi-variable assignment like `a, b, c = 3, 2, 1;`.
- [ ] Consider support for some user-facing APIs.
  - User declared _global_ and _constant_ variables from C.
  - User declared _native_ functions from C.
- [x] Consider support for a good enough, comprehensive test suite (end-to-end).
- [ ] Consider support for an automated test runner.
- [ ] Consider support for a proper standard library.
- [ ] Consider support for first-class collections.
  - Arrays like `[0, 1, 2, 3];` with ordered number keys numbered from `0` and support for any types as values.
  - Dictionaries like `{a: 0, b: 1, ["c"]: 2, [d]: 3};` with string keys and support for any types as values.
  - Lua-like tables like dictionaries, with support for all types both as keys and values.
- [ ] Consider support for a field access operator like `.` for collections.
- [ ] Consider support for subscript operators like `[0]`, `[-1]`, `[2, 3, 5]` to index into strings and collections.
  - Negative indices count from the end of strings and collections.
  - Multi indices allow for in-place shuffle of strings and collections and provide a simple way of making sub- strings and collections.
- [ ] Consider support for range-like number literals like `0..10`, `0..10`, `-10..0`, `0..-10`, `-1..-10`, `0...10`, `0...10`, `-10...0`, `0...-10` or `-1...-10`.
  - Usable with `[]` operators, collections, multi-value returns, multi-variable declarations and assignment or `for` loops.
- [ ] Consider support for special `for` loop statements like `for i in 0..10 {}`, `for i in 0...10 {}` or `for k in collection {}`.
  - Use a `{}` block as a non-terminal here.
- [ ] Consider support for some kind of concurency.
  - Wren-like *fiber*s.
  - Novel design idea: merge functions, closures and fibers into one runtime representation. In other words let all functions be concurent and capture upvalues. We need a few keywords or built-in _native_ functions to truly support this like `try`, `yield` and `abort`.
- [ ] Consider support for some kind of modularity.
  - Handle Cyclic loading gracefully.
  - Novel design idea: every script is a function, just load it into a variable and call it. They can have side effects and a return value like normal functions defined by the user.
- [ ] Consider optimizing the language implementation to make it faster, more compact, more elegant, more balanced, and more performant.
  - Zero static data,
  - Good lexer,
  - Good parser,
    - Good single-pass compiler
    - Function signatures (parameters are part of the function definition).
  - Register based bytecode VM,
  - Computed gotos,
  - More specialized instructions,
    - Dedicated operations for certain constant values.
    - Merging several common instruction sequences into one.
  - Smarter memory management,
    - Concurrent Generational GC with Incremental Mark-Sweep and Copying collectors.
    - NAN tagging, a compact value representation.
  - Balanced hash tables,
    - Robin Hood hashing with backwards shifting,
    - Good hash function,
      - **It must be deterministic.** – The same input must always hash to the same number. If the same variable ends up in different buckets at different points in time, it’s gonna get really hard to find it.
      - **It must be uniform.** – Given a typical set of inputs, it should produce a wide and evenly-distributed range of output numbers, with as few clumps or patterns as possible. We want it to scatter values across the whole numeric range to minimize collisions and clustering.
      - **It must be fast.** – Every operation on the hash table requires us to hash the key first. If hashing is slow, it can potentially cancel out the speed of the underlying array storage.
  - Well-defined hard-coded limits.
    - 65535 max code jump distance (back and forth, checked and limited).
    - 255 max constants in one chunk (checked and limited).
    - 255 max locals per-scope (checked and limited).
    - 255 max upvalues (captured/closed locals) per-closures (checked and limited).
    - 255 max function parameters (checked and limited).
    - 255 max function arguments (checked and limited).
    - 255 max consecutive function calls (checked and limited).
    - 255 max scope depth (not limited nor checked yet).
    - 255 max function declaration depth (not limited nor checked yet).
    - 65535 (255x255) max. values on stack (limited but not checked yet).
- [ ] Consider support for detailed comments and notes on; or documentation of; the implementation, scemantics, syntax, grammar and basic usage of the user-facing APIs if any.

## NOTES

- We could construct one big giant _DFA_ that does all of the lexical analysis for us, a single state machine that recognizes and spits out all of the tokens we need.

- Doing the lexeme to value conversion in the compiler lifts that complexity from the lexer, but it does introduce some redundancy. The work to lex a number literal is awfully similar to the work required to convert a sequence of digit characters to a number value.

- To see if two identifiers are the same, it would be a nice little optimization if we could check their hashes, but tokens aren’t full objStrings, so we haven’t calculated their hashes yet.

- Most dynamic array implementations have a minimum threshold. We picked the number 8 somewhat arbitrarily. The right way to pick a value for this is to profile against real-world usage and see which constant makes the best performance trade-off between extra grows versus wasted space.

- Since C doesn’t have generic data structures, defining a new struct and manipulation functions each time we need a dynamic array of a different type is a chore. We could cobble together some preprocessor macros to fake generics.

- In the chunk, we store a separate array of integers that parallels the bytecode. Each number in the array is the line number for the corresponding byte in the bytecode. Our encoding of line information is hilariously wasteful of memory, but it does do one thing right: it keeps the line information in a separate array instead of interleaving it in the bytecode itself. Since line information is only used when a runtime error occurs, we don’t want it between the instructions, taking up precious space in the CPU cache and causing more cache misses as the VM skips past it to get to the opcodes and operands it cares about.

- Reading and writing the ip field is one of the most frequent operations inside the bytecode loop. Right now, we access it through a pointer to the current `CallFrame`. That requires a pointer indirection which may force the CPU to bypass the cache and hit main memory. That can be a real performance sink. Storing the frame in a local variable encourages the C compiler to keep that pointer in a register. That speeds up access to the frame’s ip. There’s no guarantee that the compiler will do this, but there’s a good chance it will. Ideally, we’d keep the ip itself in a native CPU register. C doesn’t let us require that without dropping into inline assembly, but we can structure the code to encourage the compiler to make that optimization. If we store the ip directly in a C local variable and mark it register, there’s a good chance the C compiler will accede to our polite request. This does mean we need to be careful to load and store the local ip back into the correct `CallFrame` when starting and ending function calls.

- Recognizing that a few specific bytecode instructions often occur one after the other and creating a new single instruction that fuses those into one operation is a classic optimization technique in bytecode VMs. One of the largest performance drains in a bytecode VM is the overhead of decoding and dispatching each instruction. Merging several instructions into one eliminates some of that. The challenge is determining which instruction sequences are common enough to benefit from this optimization. Every new instruction claims an opcode for its own use and there are only so many of those to go around. Add too many and we’ll need a larger encoding for opcodes which then increases code size and makes decoding all instructions slower.

- When multiple local variables go out of scope at once, we get a series of `OP_POP` instructions which get interpreted one at a time. A simple optimization would be to have a specialized `OP_POPN` instruction that takes an operand for the number of slots to pop and pops them all at once. We could use a similar optimization for closing multiple upvalues with a specialized `OP_CLOSE_UPVALUES` instruction.

- The VM’s stack has a fixed size, and we don’t check if pushing a value overflows it. This means the wrong series of instructions could cause our VM to crash or go into undefined behavior.

- Our simple local array is well suited for calculating the stack slot of each local variable. But it means that when the compiler resolves a reference to a variable, we have to do a linear scan through the array.

- There’s nothing preventing us from closing the outermost function scope in the compiler and emitting `OP_POP` and `OP_CLOSE_UPVALUE` instructions. Doing so was just unnecessary because the runtime discards all of the stack slots used by the function implicitly when it pops the call frame.

- The VM has its own list of all open upvalues that point to variables still on the stack. Searching a list each time the VM needs an upvalue sounds like it might be slow, but in practice, it’s not bad. We need this because if two sibling closures capture the same local variable, they each create a separate ObjUpvalue. The necessary sharing is missing.

- Using the native stack for compiler structs does mean our compiler has a practical limit on how deeply nested function declarations can be. Go too far and we could overflow the C stack. Consider artificially limiting this.

- Emitting the `OP_NEGATE` or an `OP_NOT` instruction in the compiler after the operands does mean that the current token when the bytecode is written is not the `-`, `!` or `not` token. That _mostly_ doesn’t matter, except that we use that token for the line number to associate with that instruction. This means if we have a multi-line prefix expression, like negation:

  ```
  1.| print
  2.| -
  3.| true;
  ```

  Then the runtime error will be reported on the wrong line. Here, it would show the error on line 3, even though the `-` is on line 2. A more robust approach would be to store the token’s line before compiling the operand and then pass that into `emitByte()`.

- We wrap every function in an `ObjClosure`, even if the function doesn’t actually close over and capture any surrounding local variables. This has a performance cost, but it simplifies the VM because we can always assume that the function we’re calling is an `ObjClosure`.

- Our error handling is rather... parse. All errors are fatal and immediately halt the VM. There’s no way for user code to recover from an error.

- In the yet-to-be-implemented GC’s sweep phase, we don’t need to reset the mark. We can just use another number as the "traversed" mark for the next traversal. We can increment the mark at each traversal, and wrap it around a fixed bound that must be higher than the total number of colors we need, plus one. This saves us one write per non-freed object, which is nice.

- A quality REPL handles input that spans multiple lines gracefully and doesn’t have a hardcoded line length limit.

## EXPECTATIONS FOR THE LANGUAGE

- **Its syntax is simple, but not simplistic.** – It has a simple, yet powerful syntax. The semantics are consistent, intuitive and compact. It also has advanced features like closures and lots of finely tuned details.

- **It’s small, but not dense.** – The VM implementation is under 4,000 semicolons, readable and lovingly-commented. You can skim the whole thing in an afternoon.

- **It’s fast and efficient.** – A fast single-pass compiler to tight bytecode, and a compact value and object representation makes it well suited for games. The core is efficient and uses zero static data. Memory use is strictly contained and it does not leak memory.

- **It’s concurrent.** – Lightweight _fibers_ are core to the execution model and let you organize your program into a flock of communicating coroutines.

- **It’s a scripting language.** – It’s intended for embedding in games. You can have multiple completely independent VMs in a single process. Memory use as well as CPU usage can be restricted. It can be sandboxed _in_ itself and with standard in-language calls, providing for maximum flexibility at minimum cost. It has no dependencies besides a handful of ANSI C library functions. It offers an easy-to-use, small, yet flexible C API which effectively provides a shield between the internals of the VM and the outer world. All C APIs require a single opaque handle which carries along the complete state of the VM. It compiles cleanly as C99, C++98 or anything later.

## PLANS WITH THE LANGUAGE – A FICTIONAL VIDEO-GAME CONSOLE WITH THIS AS ITS SCRIPTING LANGUAGE

It has been designed with hard-coded limitations in mind like a display of 128x128px/60fps with 16 colours (hard-coded into the console), 32kb of cartridge size, 4-channel chip-blerps, a maximum of 256 8x8px sprites (2048x2048px spritesheet) and 256 8x8px map cels (forming one 2048x2048px spritesheet), seven buttons, four movement, 2 for actions (X & Y or A & B) and one branded _console_ button for accesing other options with extended keyboard, mouse and gamepad support trough compiling the console in “overcharge” mode.

Cartridges are stored as plain text in the console’s virtual drive. It has tools for editing code, music, sound, sprites and maps built right into the console. It also has a built-in cartridge browser for searching carts from a local collection.

It runs on anything with a ~700MHz CPU (like on a Raspberry PI Zero).

## PLANS WITH THE LANGUAGE – A CONFORTABLE VIDEO-GAME ENGINE WITH THIS AS ITS SCRIPTING LANGUAGE

It has been designed to provide simple APIs for making games, so that you feel comfortable, whatever you’re making. It aims to rely on as few dependencies as possible, easy to build on most platforms and games made with it are easy to share.

## PLANS WITH THE LANGUAGE – A FEW INOVATIVE VIDEO-GAMES WRITTEN IN THIS SCRIPTING LANGUAGE

...
