# IDEAS

## CONSIDERS

- [x] Consider support for imperative programing paradigms.
  - Have statements with side effects alongside expressions.
- [x] Consider support for functional programing paradigms.
  - Have first-class functions and closures.
- [ ] Consider support for declarative programming paradigms.
  - Have “pure” functions, no statements with side effects only expressions.
- [ ] Consider support for prototype-based programing paradigms.
  - Have Finch-like objects — instances without classes with messages as operators.
- [ ] Consider support for object-oriented programing paradigms.
  - Have Wren-like classes, instances, fields and methods.
  - Everything is a class, even built-in types.
- [ ] Consider support for `#` comments instead of `//`.
- [x] Consider support for block-comments like `/* */`.
- [x] Consider support for proper nesting in block-comments like `/* /* /* */ */ */`.
- [x] Consider support for the `not` keyword for "logical not" alongside the `!` operator.
- [ ] Consider support for the modulo `%` operator.
- [ ] Consider support for an integer division operator like `//`.
- [ ] Consider support for bitwise operators like `&`, `|`, `^`, `<<` or `>>` while fixing C’s presedence.
- [ ] Consider support for the `&&` and `||` operators for "logical and" and "logical or" alongside the keywords `and` and `or`.
- [ ] Consider support for compound assignment like `+=`, `-=`, `\=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=` or `>>=`.
- [ ] Consider support for increment, decrement operators like `++` or `--`.
- [ ] Consider support for C’s ternary (conditional) `?:` operator.
- [ ] Consider support for “short” multiply notation like `2 (2 (2 + 2))` which is the same as `2 * (2 * (2 + 2))`.
- [ ] Consider support for chained comparison operators like `a < b < c`.
- [ ] Consider support for escape sequences in strings like `\\`, `\"`, `\a`, `\b`, `\n`, `\r`, `\t`, `\v`, etc...
- [ ] Consider support for true signed number literals like `-1` or `-1.0` instead of relying on the `-` operator as the only way to produce signed numbers.
- [ ] Consider support for allowing the separation of successive digits with a `_` for readability like `10_000` is `10000`.
- [ ] Consider support for some fancy notations for number literals like `0.0314159e02`, `0.0314159e+02`, `314.159e-02`, `0xff`, `0x1p-2`, `0x1p+2`, `0x1p02`, `0x2.p10`, `0x1.Fp+0` or `0x1.Fp-0`.
- [ ] Consider support for `nan`, `-nan`, `inf` and `-inf` as number literals and as the results of operations like `0/0`, `1/0` and `-1/0` respectively instead of `1.#IND`, `-1.#IND`, `1.#INF` and `-1.#INF` for consistency.
- [ ] Consider support for real *function literal*s like `fun () {}` or maybe `() => {}`.
  - Handle anonymus functions gracefully.
- [ ] Consider support for string interpolation like `"%(expression)"` or `"%expression"` instead of `~`, the concatenation operator.
  - Allow formating in string interpolation.
- [x] Consider support for allowing `return;` at the top-level.
  - It would give us a natural way to terminate a script early. We could maybe even use a returned number to indicate the process’s exit code.
  - It makes sense because the top-level is almost like an implicitly created `main` function.
- [ ] Consider support for allowing implicit variable declarations with everything uninitialized initialized to `nil`.
  - It would give us a natural way to un-declare a variable and provide a way for safe in-language sandboxing.
  - It would mess up our carefully designed scope rules.
- [ ] Consider support for allowing more or less arguments to be passed to a call than it expects.
  - No arity checking, if we pass more, the rest are discarded, when less, the rest are `nil`.
  - It makes sense since a parameter without an argument is an uninitialized but declared variable which according to our rules sould be `nil`.
- [ ] Consider support for overloading by arity in function declarations thus `fun f(a) {}` and `fun f(a, b) {}` are two different functions.
- [ ] Consider support for in-mutable constant variables declared with `const`.
- [ ] Consider support for multi-variable declarations like `var a, b, c = 1, 2, 3;` or `var a, b, c;`.
- [ ] Consider support for multi-variable assignment like `a, b, c = 3, 2, 1;`.
- [ ] Consider support for multi-value returns like `return 1, 2, 3;`.
- [x] Consider support for some user-facing APIs.
  - User declared _global_ and _constant_ variables from C.
  - User declared _native_ functions from C.
- [ ] Consider support for first-class collections.
  - Arrays like `[0, 1, 2, 3];` with ordered number keys numbered from `0` and support for any types as values.
  - Dictionaries like `{a: 0, b: 1, ["c"]: 2, [d]: 3, e() {}, ["f"]() {}, [g]() {}};` with string keys and support for any types as values.
  - Lua-like tables like dictionaries, with support for all types both as keys and values.
- [ ] Consider support for a field access operator like `.` for collections.
- [ ] Consider support for subscript operators like `[0]`, `[-1]`, `[2, 3, 5]` to index into strings and collections.
  - Negative-indices count from the end of strings and collections.
  - Multi-indices get and set multi-values like `array[0, 1, 2] = array[2, 1, 0];` reverses the array.
- [ ] Consider support for range-like number literals like `0..10`, `0..10`, `-10..0`, `0..-10`, `-1..-10`, `0...10`, `0...10`, `-10...0`, `0...-10` or `-1...-10`.
  - Usable with `[]` operators, collections, multi-value returns, multi-variable declarations and assignment or `for` loops.
- [ ] Consider support for special `for` loop statements like `for i in 0..10 {}`, `for i in 0...10 {}`, `for c in string {}` or `for k in collection {}`.
  - Use a `{}` block as a non-terminal here.
- [ ] Consider support for some kind of concurency.
  - Wren-like *fiber*s.
  - Novel design idea: merge functions, closures and fibers into one runtime representation. In other words let all functions be concurent and capture upvalues. We need a few keywords to truly support this like `try`, `yield` and `abort`.
- [ ] Consider support for some kind of modularity.
  - Handle Cyclic loading gracefully.
  - Novel design idea: every script is a function, just load it into a variable and call it. They are like normal functions defined by the user.
- [ ] Consider support for a proper standard library.
- [x] Consider support for a good enough, comprehensive test suite (end-to-end).
- [ ] Consider support for an automated test runner.
- [ ] Consider support for detailed comments and notes on; or documentation of; the implementation, scemantics, syntax, grammar and basic usage of the language and the user-facing APIs if any.
- [ ] Consider optimizing the language implementation to make it faster, more compact, more elegant, more balanced, and more performant.
  - Zero static data,
  - Good lexer,
  - Good parser and compiler,
    - Good single-pass compiler
  - Good VM,
    - Register-based or Stack-based bytecode VM,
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
    - 65535 max code jump distance back and forth (checked and limited).
    - 255 max constants in chunk (checked and limited).
    - 255 max locals per-scope (checked and limited).
    - 255 max upvalues (captured/closed locals) per-closures (checked and limited).
    - 255 max function parameters (checked and limited).
    - 255 max function arguments (checked and limited).
    - 32 max consecutive function calls (checked and limited).
    - 32 max scope depth (not limited nor checked yet).
    - 65535 max. values on stack (limited but not checked yet).

## NOTES

- Doing the lexeme to value conversion in the compiler lifts that complexity from the lexer, but it does introduce some redundancy. The work to lex a number literal is awfully similar to the work required to convert a sequence of digit characters to a number value.

- To see if two identifiers are the same, it would be a nice little optimization if we could check their hashes, but tokens aren’t full objStrings, so we haven’t calculated their hashes yet.

- The compiler implicitly claims stack slot zero, for the VM's own internal use. It's holding the function being called but since the slot has no name, it cannot be referenced.

- Since C doesn’t have generic data structures, defining a new struct and manipulation functions each time we need a dynamic-array of a different type is a chore. We could cobble together some preprocessor macros to fake generics.

- Most dynamic-array implementations have a minimum threshold and a growth factor. We picked the numbers 8 and 2 somewhat arbitrarily. The right way to pick a value for these is to profile against real-world usage and see which constants make the best performance trade-off between extra grows versus wasted space.

- Most hash-table implementations have a max load factor. An ideal max load factor varies based on the hash function, collision-handling strategy, and typical keysets you’ll see. We picked the number 0.75 or 75% somewhat arbitrarily. The right way to pick a value for this is to profile against real-world datasets.

- In the chunk, we store a separate array of integers that parallels the bytecode. Each number in the array is the line number for the corresponding byte in the bytecode. Our encoding of line information is hilariously wasteful of memory, but it does do one thing right: it keeps the line information in a separate array instead of interleaving it in the bytecode itself. Since line information is only used when a runtime error occurs, we don’t want it between the instructions, taking up precious space in the CPU cache and causing more cache misses as the VM skips past it to get to the opcodes and operands it cares about.

- Reading and writing the ip field is one of the most frequent operations inside the bytecode loop. Right now, we access it through a pointer to the current `CallFrame`. That requires a pointer indirection which may force the CPU to bypass the cache and hit main memory. That can be a real performance sink. Storing the frame in a local variable encourages the C compiler to keep that pointer in a register. That speeds up access to the frame’s ip. There’s no guarantee that the compiler will do this, but there’s a good chance it will. Ideally, we’d keep the ip itself in a native CPU register. C doesn’t let us require that without dropping into inline assembly, but we can structure the code to encourage the compiler to make that optimization. If we store the ip directly in a C local variable and mark it register, there’s a good chance the C compiler will accede to our polite request. This does mean we need to be careful to load and store the local ip back into the correct `CallFrame` when starting and ending function calls.

- Recognizing that a few specific bytecode instructions often occur one after the other, creating a new single instruction that merges those into one operation is a classic optimization technique in bytecode VMs. One of the largest performance drains in a bytecode VM is the overhead of decoding and dispatching each instruction. Merging several instructions into one eliminates some of that. The challenge is determining which instruction sequences are common enough to benefit from this optimization. Every new instruction claims an opcode for its own use and there are only so many of those to go around. Add too many and we’ll need a larger encoding for opcodes which then increases code size and makes decoding all instructions slower. When multiple local variables go out of scope at once, we get a series of `OP_POP` instructions which get interpreted one at a time. It would be a good to have a specialized `OP_POPN` instruction that takes an operand for the number of slots to pop and pops them all at once. We could use a similar optimization for closing multiple upvalues with a specialized `OP_CLOSE_UPVALUES` instruction.

- The VM’s stack has a fixed size, and we don’t check if pushing a value overflows it. This means the wrong series of instructions could cause our VM to crash or go into undefined behavior.

- When emiting an `OP_GET_LOCAL` instruction, it seems redundant to push the local’s value onto the stack since it’s already on the stack lower down somewhere. The problem is that the other bytecode instructions only look for data at the top of the stack. This is the core aspect that makes our bytecode instruction set stack-based. Register-based bytecode instruction sets avoid this stack juggling at the cost of having larger instructions with more operands.

- The compiler compiles local variables to direct slot access. The local variable’s name never leaves the compiler to make it into the chunk at all. That’s great for performance, but not so great for introspection. When we disassemble these instructions, we can’t show the variable’s name like we could with globals. Instead, we just show the slot number. Erasing local variable names in the compiler is a real issue if we ever want to implement a debugger for our VM. When users step through code, they expect to see the values of local variables organized by their names. To support that, we’d need to output some additional information that tracks the name of each local variable at each stack slot.

- Our simple local array is well suited for calculating the stack slot of each local variable. But it means that when the compiler resolves a reference to a variable, we have to search through the array, this also applies to upvalues.

- There’s nothing preventing us from closing the outermost function scope in the compiler and emitting `OP_POP` and `OP_CLOSE_UPVALUE` instructions. Doing so was just unnecessary because the runtime discards all of the stack slots used by the function implicitly when it pops the call frame.

- Using the native stack for compiler structs does mean our compiler has a practical limit on how deeply nested function declarations can be. Go too far and we could overflow the C stack. Consider artificially limiting this.

- Emitting the `OP_NEGATE` or an `OP_NOT` instruction in the compiler after the operands does mean that the current token when the bytecode is written is not the `-`, `!` or `not` token. That _mostly_ doesn’t matter, except that we use that token for the line number to associate with that instruction. This means if we have a multi-line prefix expression, like negation:

  ```
  1.| print(
  2.|   -
  3.|   true);
  ```

  Then the runtime error will be reported on the wrong line. Here, it would show the error on line 3, even though the `-` is on line 2. A more robust approach would be to store the token’s line before compiling the operand and then pass that into `emitByte()`.

- When capturing upvalues, there is a shorter implementation that handles updating either the head pointer or the previous upvalue’s next pointer uniformly by using a pointer to a pointer.

- We wrap every function in an `ObjClosure`, even if the function doesn’t actually close over and capture any surrounding local variables. This has a performance cost, but it simplifies the VM because we can always assume that the function we’re calling is an `ObjClosure`. This means faster calls while fuction creation being a bit slower.

- Right now, there’s no way for a native function to signal a runtime error. In a real implementation, this is something we’d need to support because native functions live in a statically-typed world but are called from a dynamically-typed one. If a user, say, tries to pass a string to `sqrt()`, that native function needs to report a runtime error.

- In the yet-to-be-implemented GC’s sweep phase, we don’t need to reset the mark. We can just use another number as the "traversed" mark for the next traversal. We can increment the mark at each traversal, and wrap it around a fixed bound that must be higher than the total number of colors we need, plus one. This saves us one write per non-freed object, which is nice.

- Our error handling is rather... parse. All errors are fatal and immediately halt the VM. There’s no way for user code to recover from an error.

- A quality REPL handles input that spans multiple lines gracefully and doesn’t have a hardcoded line length limit.

## PLANS WITH THE LANGUAGE — A CONFORTABLE DESIGN-ORIENTED 2D VIDEO-GAME ENGINE WITH THIS AS ITS SCRIPTING LANGUAGE

It has been designed to provide simple APIs for making 2D games, so that you feel comfortable, whatever you’re making. It aims to rely on as few dependencies as possible, easy to build on most platforms and games made with it are easy to share.
