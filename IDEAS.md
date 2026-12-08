# IDEAS

What Nox might still become, and what it decided not to. Ideas that were done are in the [changelog](CHANGELOG.md) and the [docs](docs/).

## OPEN

- [ ] Prototype-based objects in scripts.
  - A map can already have a parent it reads missing keys from, which is what classes are built on, but only the host can set one (`nox_set_parent`).
  - Finch-like objects and messages, where everything is an object, even the built-in types.
- [ ] Overloading by arity, so `fun f(a) {}` and `fun f(a, b) {}` are two different functions.
  - **Status:** Deferred.
- [ ] Faster and smaller still.
  - Robin Hood hashing with backward shifting and linear probing, keeping track of the longest probe to bound lookups (see https://programming.guide/robin-hood-hashing.html).
  - A register-based VM.
  - A generational collector beside the incremental one.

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
