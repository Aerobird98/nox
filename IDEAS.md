# IDEAS

## CONSIDERS

- [x] Consider support for imperative programming paradigms.
  - Have statements with side effects alongside expressions.
- [ ] Consider support for declarative programming paradigms.
  - **Status:** Decided against.
  - Have “pure” functions, no statements with side effects only expressions.
- [x] Consider support for functional programming paradigms.
  - Have first-class functions and closures.
- [ ] Consider support for prototype-based programming paradigms.
  - **Status:** Partly: a map can have a parent it reads missing keys from, which is what classes are built on, but only the host can set one (`nox_set_parent`).
  - Have Finch-like objects and messages.
  - Everything is an object, even built-in types.
- [x] Consider support for object-oriented programming paradigms.
  - **Status:** Done as classes over maps: `class Name is Parent { var field; fun method(self) { } }`. An object is a map whose parent is its class, with exactly the fields the class declares; `self` is an ordinary first parameter passed by `->`. A class can define `+ - * /`, unary `-`, `==`, `<` and `<=` for its objects. Members named with a leading underscore are private to code written inside classes.
  - Have Wren-like (or Lox variant) classes, instances, fields and methods.
  - Have them separate or let everything be a class, even built-in types.
- [ ] Consider support for a hashtag `#` instead of slashes `//` for comments.
  - **Status:** Decided against: `#` is the length operator.
  - Support multiple syntax for comments at once?
- [x] Consider support for block-comments like `/* comment */`.
- [x] Consider support for proper nesting in block-comments like `/* a /* nested /* block */ comment */ . */`.
- [x] Consider support for the `not` keyword for “logical not” alongside the prefix bang `!`.
- [x] Consider support for a power operator like `**`.
- [x] Consider support for a modulo operator like `%`.
  - **Status:** Floored, like Lua and Python.
- [x] Consider support for an integer division operator like `//` or use something else.
  - **Status:** Done as the backslash: `7 \ 2`.
- [x] Consider support for bitwise operators like `&`, `|`, `^`, `~`, `<<` or `>>` while fixing C’s precedence.
- [x] Consider support for ampersands `&&` and pipes `||` for “logical and” and “logical or” alongside the keywords `and` and `or`.
- [x] Consider support for escape sequences in strings like `\\`, `\"`, `\n`, `\t` or `\0`.
- [ ] Consider support for “short” multiply notation like `2 (2 (2 + 2))` which is the same as `2 * (2 * (2 + 2))`.
  - **Status:** Decided against.
- [x] Consider support for chained comparison and equality operators like `a < b < c` and `a == b != c`.
  - **Status:** Done for `<`, `<=`, `>` and `>=`; equality does not chain.
- [x] Consider support for allowing the separation of successive digits with an underscore `_` for readability like `10_000` is `10000`.
- [ ] Consider support for true signed number literals like `-1` or `-1.0` instead of relying on the negate `-` operator as the only way to produce signed numbers. (Trade complexity for speed)
  - **Status:** Decided against.
- [x] Consider support for some fancy notations for number literals like `0.0314159e02`, `0.0314159e+02`, `314.159e-02`, `0xff`, `0x1p-2`, `0x1p+2`, `0x1p02`, `0x2.p10`, `0x1.Fp+0` or `0x1.Fp-0` and others. (Trade complexity for usability)
  - **Status:** Done: exponents, `0xff` and `0b1010`; no hexadecimal floats.
- [x] Consider support for compound assignment like `+=`, `-=`, `\=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=` or `>>=`.
- [ ] Consider support for increment, decrement operators like `++` or `--`.
  - **Status:** Decided against: `+= 1` is enough.
- [x] Consider support for `nan`, `-nan`, `inf` and `-inf` as number literals and as the results of operations like `0/0`, `1/0` and `-1/0` respectively instead of relying what the C compiler gives you like `1.#IND`, `-1.#IND`, `1.#INF` and `-1.#INF` on some platforms for consistency. (Trade complexity for consistency)
  - **Status:** Done as `math.nan` and `math.inf`, printed the same on every platform.
- [ ] Consider support for C’s ternary (conditional) `?:` operator.
  - **Status:** Not needed: `if` is an expression.
- [x] Consider support for a ternary operator using keywords like `condition if expression else expression`.
  - **Status:** Done as `if condition { a } else { b }`, and `match` works the same way.
- [ ] Consider support for the absence of semi-colons in certain conditions.
  - **Status:** Decided against.
- [x] Consider support for real *function literal*s like `fun () {}` or maybe `() => {}`.
  - Handle anonymous functions gracefully. (Trade complexity for consistency since functions are first-class)
- [x] Consider support for string interpolation like `"%(expression)"` or `"%expression"` instead or alongside of the dots `..` concatenation operator. (Trade complexity for usability)
  - **Status:** Done as `"%(expression)"`, with an optional format: `"%(price:8.2)"`.
  - Allow formatting in string interpolation.
- [x] Consider support for allowing `return;` at the top-level.
  - It would give us a natural way to terminate a script early. We could maybe even use a returned number to indicate the process’s exit code.
  - It makes sense because the top-level is almost like an implicitly created `main` function.
- [ ] Consider support for allowing implicit variable declarations with everything uninitialized, initialized to `nil`.
  - **Status:** Decided against.
  - It would give us a natural way to un-declare a variable and provide a way for safe in-language sandboxing.
  - It would mess up our carefully designed scope rules.
  - Maybe enable it only for the top level global variables?
- [ ] Consider support for less constrained arity checking, or non at all.
  - **Status:** Decided against: arity stays strict.
  - If you pass too many arguments, the extra ones will be ignored (or maybe emit an error?). If you don’t pass enough, it will assign `nil` to the missing ones.
  - It makes sense since a parameter without an argument is an uninitialized but declared variable which according to our rules should be `nil` (not declared, just defined, declaration happens with initialization. Definition has a special marked state between non- and initialized state).
  - Passing too many however should be an error since the extra ones are unnecessary.
- [ ] Consider support for overloading by arity in function declarations thus `fun f(a) {}` and `fun f(a, b) {}` are two different functions.
  - **Status:** Deferred.
- [x] Consider support for immutable constant variables declared with `const` like `const PI = 3.14;`.
  - **Status:** Done with the `def` keyword: `def PI = 3.14;`.
  - Variables declared with `var` are remain mutable.
- [x] Consider support for multi-variable declarations like `var a, b, c = 1, 2, 3;` or `var a, b, c;`.
- [x] Consider support for multi-variable assignment like `a, b, c = 3, 2, 1;`.
- [x] Consider support for multi-value returns like `return 1, 2, 3;`.
  - **Status:** Done by returning a list and unpacking it: `var a, b = f();`.
- [x] Consider support for some user-facing APIs.
  - We should at very least need a way to...
    - Resolve _global_ variables defined in the language from C (and hold onto them),
    - Define _global_ variables accessible by the language, written in C,
    - Define _native_ functions accessible by the language, written in C,
    - Define _foreign_ functions accessible by C, written in the language,
    - Call _native_ functions defined in C from the language.
    - Call _foreign_ functions defined in the language from C (and hold onto them).
  - We also need proper error handling for _native_ functions, like for arity- and/or type related errors.
- [x] Consider support for first-class collections or compound literals.
  - **Status:** Done: lists and maps.
  - Arrays like `[ 0, 1, 2, 3 ];` with ordered number keys numbered from `0` and support for any types as values.
  - Dictionaries like `[ a = 0, b = 1, c = d() {} ];` with string keys and support for any types as values.
  - Lua-like tables like dictionaries, with support for all types both as keys and values.
  - C-like structs.
- [x] Consider support for a length operator like `#` for strings and collections.
- [x] Consider support for subscript operators like `[0]`, `[-1]`, `[2, 3, 5]` to index into strings and collections.
  - **Status:** Done with a single index and slices like `list[1:3]`; no multi-index.
  - Negative-indices count from the end of strings and collections.
  - Multi-indices get and set multi-values like `array[0, 1, 2] = array[2, 1, 0 ];` reverses the array.
- [x] Consider support for a field access operator like `.` for collections.
- [x] Consider support for a method access operator like `:` for collections.
  - **Status:** Done as an arrow, since `:` separates the bounds of a slice: `object->name(args)` calls the field `name` with the object as the first argument, on maps and userdata.
- [x] Consider support for range-like number literals like `0..10`, `0..10`, `-10..0`, `0..-10`, `-1..-10`, `0...10`, `0...10`, `-10...0`, `0...-10` or `-1...-10`.
  - **Status:** Done as the `range(start, end, step)` function instead of a literal.
  - Usable with subscript `[ ]` operators, collections, multi-value returns, multi-variable declarations and assignment or with special `for` loops (we need to get rid of the concatenation operator which uses the dots `..` token).
  - Resolve them at compile time, like `0..3` could mean: insert `0, 1, 2, 3` into user code.
- [x] Consider support for special `for` loop statements like `for i in 0..10 {}`, `for i in 0...10 {}`, `for c in string {}` or `for k in collection {}`.
  - These constructs should always require braces `{ }`.
- [x] Consider support for some kind of concurrency.
  - **Status:** Done: fibers with `yield`.
  - Wren-like *fiber*s.
  - We need to integrate them coherently into the existing ecosystem to play along well with standard functions and closures we already have.
  - Here are a few keywords to think on like `go`, `call`, `try`, `yield`, `abort`, `defer`, `panic`, and `recover`.
- [x] Consider support for some kind of modularity.
  - Handle Cyclic loading gracefully.
- [x] Consider support for a proper standard library. (Or leave it to the end-user, but we still need to provide proper API support for it.)
- [x] Consider support for a good enough, comprehensive test suite (end-to-end) or unit tests.
- [x] Consider support for an automated test runner.
- [x] Consider support for detailed comments and notes on; or documentation of; the implementation, semantics, syntax, grammar and basic usage of the language and the user-facing APIs if any.
  - **Status:** See `docs/`.
- [ ] Consider optimizing the language implementation to make it faster, more compact, more elegant, more balanced, and more performant.
  - Zero static data,
  - lexer,
  - parser,
    - Pratt parser,
    - See: http://journal.stuffwithstuff.com/2011/03/19/pratt-parsers-expression-parsing-made-easy/.
  - compiler
    - Single-pass compiler.
  - VM,
    - Register-based or Stack-based bytecode VM,
    - Computed gotos for faster decoding and dispatching of instructions,
    - More dedicated instructions,
      - Dedicated operations for certain constant values.
      - Merging several common instruction sequences into one.
    - Smarter automatic memory management (Currently we don’t have any...),
      - Concurrent Generational GC with Incremental Mark-Sweep and Copying collectors.
      - NAN tagging, a compact value representation.
    - Optimized dynamic arrays
    - Balanced hash-tables/scatter-tables,
      - Robin Hood hashing with backwards shifting and cache friendly linear probing while keeping track of the global min and max PSL to minimize probe length. Smarter algorithms probably more vulnerable for bad hash-functions than general ones,
      - See: https://programming.guide/robin-hood-hashing.html,
      - Good hash-function,
        - **It must be deterministic.** – The same input must always hash to the same number. If the same variable ends up in different buckets at different points in time, it’s gonna get really hard to find it.
        - **It must be uniform.** – Given a typical set of inputs, it should produce a wide and evenly-distributed range of output numbers, with as few clumps or patterns as possible (ideally none). We want it to scatter values across the whole numeric range to minimize collisions and clustering (or to eliminate them entirely).
        - **It must be fast.** – Every operation on the hash-table requires us to hash the key first. If hashing is slow, it can potentially cancel out the speed of the underlying array storage (which needs to be fast too).
  - Well-defined hard-coded limits.
    - 65535 max code jump distance back and forth (checked and limited).
    - 255 max constants in chunk (checked and limited).
    - 255 max locals per-scope (checked and limited).
    - 255 max upvalues (captured/closed locals) per-closures (checked and limited).
    - 255 max function parameters (checked and limited).
    - 255 max function arguments (checked and limited).
    - 255 max consecutive function calls (checked and limited).
    - 255 max scope depth (not limited nor checked yet, that’s a mistake...see notes).
    - 65535 max. values on stack (limited but not checked yet, that’s another mistake...see notes).

## NOTES

- Doing the lexeme to value conversion in the compiler lifts that complexity from the lexer, but it does introduce some redundancy. The work to lex a number literal is awfully similar to the work required to convert a sequence of digit characters to a number value. Likewise when we are comparing identifiers it would be a nice little optimization if we could check their hashes, but tokens aren’t full objStrings, so we haven’t calculated their hashes yet.

- Since C doesn’t have generic data structures, defining a new struct and manipulation functions each time we need a dynamic-array of a different type is a chore. We could cobble together some preprocessor macros to fake generics.

- Most dynamic-array implementations have a minimum threshold and a growth factor. We picked the numbers 8 and 2 somewhat arbitrarily. The right way to pick a value for these is to profile against real-world usage and see which constants make the best performance trade-off between extra grows versus wasted space.

- Most hash-table implementations have a max load factor. An ideal max load factor varies based on the hash function, collision-handling strategy, and typical keysets you’ll see. We picked the number 0.75 or 75% somewhat arbitrarily. The right way to pick a value for this is to profile against real-world datasets.

- In the chunk, we store a separate array of integers that parallels the bytecode. Each number in the array is the line number for the corresponding byte in the bytecode. Our encoding of line information is hilariously wasteful of memory, but it does do one thing right: it keeps the line information in a separate array instead of interleaving it in the bytecode itself. Since line information is only used when a runtime error occurs, we don’t want it between the instructions, taking up precious space in the CPU cache and causing more cache misses as the VM skips past it to get to the opcodes and operands it cares about. (I personally prefer row, col data instead of just a line number...)

- Reading and writing the ip field is one of the most frequent operations inside the bytecode loop. Right now, we access it through a pointer to the current `CallFrame`. That requires a pointer indirection which may force the CPU to bypass the cache and hit main memory. That can be a real performance sink. Storing the frame in a local variable encourages the C compiler to keep that pointer in a register. That speeds up access to the frame’s ip. There’s no guarantee that the compiler will do this, but there’s a good chance it will. Ideally, we’d keep the ip itself in a native CPU register. C doesn’t let us require that without dropping into inline assembly, but we can structure the code to encourage the compiler to make that optimization. If we store the ip directly in a C local variable and mark it register, there’s a good chance the C compiler will accede to our polite request. This does mean we need to be careful to load and store the local ip back into the correct `CallFrame` when starting and ending function calls.

- Recognizing that a few specific bytecode instructions often occur one after the other, creating a new single instruction that merges those into one operation is a classic optimization technique in bytecode VMs. One of the largest performance drains in a bytecode VM is the overhead of decoding and dispatching each instruction. Merging several instructions into one eliminates some of that. The challenge is determining which instruction sequences are common enough to benefit from this optimization. Every new instruction claims an opcode for its own use and there are only so many of those to go around. Add too many and we’ll need a larger encoding for opcodes which then increases code size and makes decoding all instructions slower. A good candidate for this is for example when multiple local variables go out of scope at once, we get a series of `OP_POP` instructions which get interpreted one at a time. It would be good to have a dedicated `OP_POPN` instruction that takes an operand for the number of slots to pop and pops them all at once. We could use a similar optimization for closing multiple upvalues with a dedicated `OP_CLOSE_UPVALUES` instruction.

- The VM’s stack has a fixed size, and we don’t check if pushing a value overflows it. This means the wrong series of instructions could cause our VM to crash or go into undefined behavior.

- The compiler implicitly claims stack slot zero, for the VM’s own internal use. It’s holding the function being called but since the slot has no name, it cannot be referenced, clever.

- The compiler compiles local variables to direct slot access. The local variable’s name never leaves the compiler to make it into the chunk at all. That’s great for performance, but not so great for introspection. When we disassemble these instructions, we can’t show the variable’s name like we could with globals. Instead, we just show the slot number. Erasing local variable names in the compiler is a real issue if we ever want to implement a debugger for our VM. When users step through code, they expect to see the values of local variables organized by their names. To support that, we’d need to output some additional information that tracks the name of each local variable at each stack slot.

- Our simple local array is well suited for calculating the stack slot of each local variable. But it means that when the compiler resolves a reference to a variable, we have to search through the array, this also applies more-or-less to upvalues.

- There’s nothing preventing us from closing the outermost function scope in the compiler when we are done with it and emitting `OP_POP` and `OP_CLOSE_UPVALUE` instructions. Doing so was just unnecessary because the runtime discards all of the stack slots used by the function implicitly when it pops the call frame.

- Using the native stack for compiler structs does mean our compiler has a practical limit on how deeply nested function declarations can be. Go too far and we could overflow the C stack. Consider artificially limiting this.

- When capturing upvalues, there is a shorter implementation that handles updating either the head pointer or the previous upvalue’s next pointer uniformly by using a pointer to a pointer. We should use that instead of the current implementation.

- We wrap every function in an `ObjClosure`, even if the function doesn’t actually close over and capture any surrounding local variables. This has a performance cost, but it simplifies the VM because we can always assume that the function we’re calling is an `ObjClosure`. This means faster calls while function creation being a bit slower and since calls occur more often than creation, that’s a win!

- Right now, there’s no way for a native function to signal a runtime error. In a real implementation, this is something we’d need to support because native functions live in a statically-typed world but are called from a dynamically-typed one. If a user, say, tries to pass a string to `sqrt()`, that native function needs to report a runtime error.

- In the yet-to-be-implemented GC’s sweep phase, we don’t need to reset the mark. We can just use another number as the “traversed” mark for the next traversal. We can increment the mark at each traversal, and wrap it around a fixed bound that must be higher than the total number of colors we need, plus one. This saves us one write per non-freed object, which is nice. Clever.

- Our error handling is rather... parse. All errors are fatal and immediately halt the VM. There’s no way for user code to recover from an error.

- A quality REPL handles input that spans multiple lines gracefully and doesn’t have a hardcoded line length limit like `1024`.

## PLANS WITH THE LANGUAGE — A COMFORTABLE DESIGN-ORIENTED 2D VIDEO-GAME ENGINE WITH THIS AS ITS SCRIPTING LANGUAGE

“It has been built for performance through leveraging the vulkan API. It has been designed to provide simple APIs for making 2D games, so that you feel comfortable, whatever you’re making. It aims to rely on as few dependencies as possible, easy to build on most platforms and games made with it are easy to share. Much like dome for Wren with additional creativity-boosting restrictions borrowed from the likes of Pico-8, TIC-80 and others. A fictional console maybe? A small computing ecosystem like uxn? Develop real hardware for it like playdate?”
