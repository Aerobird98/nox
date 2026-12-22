# Embedding Nox

Nox is a library first: `build/libnox.a` and the single header `include/nox.h`.
The `nox` command itself is a small program written on top of that header, and `examples/embed.c` is a complete example (`make example`).

An application has three ways to take it in: link `libnox.a`, add the one-file form to its own sources, or use the `CMakeLists.txt`.
`make amalgamation` gives the one-file form, `nox.c` and `nox.h`.
[Building](building.md) describes all three.

Embedding Nox looks like this:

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
  } else {
      nox_get_error(vm);               // What went wrong, as a value.
      nox_get_field(vm, -1, "kind");
      printf("failed: %s\n", nox_to_string(vm, -1, NULL));
      nox_pop(vm, 2);
  }

  nox_free(vm);
}
```

The rest of this page is the C API in a nutshell, a section for each part.
[The C API](api.md) lists every name, and `include/nox.h` has the details.

## Configuration

`NoxConfig` sets the allocator, where `print` writes and where errors go.
Each VM is independent; there is no global state.

## A value stack, like Lua’s

Positive indices count from the bottom of the current window, negative ones from the top.
Inside a native, 1 is the first argument.
The functions are `nox_push_*`, `nox_to_*`, `nox_is_*`, `nox_type`, `nox_get_top` and `nox_set_top`.

## Errors without `longjmp`

A native reports an error with `return nox_error(vm, ...)`, a failed `nox_check_*`, or `return nox_raise(vm)` to raise the value on top of the stack.
It is raised when the native returns, and a script’s `try` … `else` can catch it.
`nox_error_kind` and `nox_raise_kind` give the error a kind of the host’s own, such as `"io"`, for scripts to branch on.
A caught error is a value of type `NOX_TYPE_ERROR` (`nox_is_error`) whose fields `nox_get_field` reads.
All of it is safe to use from C++.

## Functions with data of their own

`nox_push_cclosure` pushes a C function together with values popped from the stack.
A function written in Nox keeps the variables around it the same way.
While it runs, `nox_push_upvalue(vm, 1)` reads the first of them and `nox_set_upvalue` replaces it.

This is where a callback’s context goes instead of a global: a userdata holding a pointer, a counter, another function.
One C function can be pushed many times with different values.
`nox_push_cfunction` is the same with none.

## Checked arguments

`nox_check_number`, `nox_check_integer`, `nox_check_string` and `nox_check_userdata` give an argument or report what was expected instead.
`nox_opt_number` and `nox_opt_integer` take a fallback for an argument left out.
The error is raised when the function returns.
`nox_has_error` tells it earlier if the function would rather stop.

## Counted arguments

`nox_set_arity(vm, index, min, max)` tells how many arguments a C function takes (`-1` for no upper limit).
A call with another count then fails with an error of kind `arity` before the function runs.
So the function need not check `argc` itself.
Functions take any number until told; all of the standard library is told.

## Calling back into scripts

`nox_call` works from the host and from inside natives.
An error is unwound to the caller and the VM stays usable.
`nox_load` compiles a script without running it and pushes it as a function.
So the host can check it first, run it later with `nox_call` and read the value it returned.

## Reading an error

After `nox_call` or `nox_eval` returns `NOX_RUNTIME_ERROR`, `nox_get_error` pushes the error itself.
`nox_get_field` reads its `kind`, `message`, `value`, `line` and `trace`.

Errors are also reported through `NoxConfig.error`:

| What is reported | With |
| --- | --- |
| A syntax error | The name of the script or module it is in. |
| A runtime error | Its kind, in the same place. |
| Each line of a stack trace | The function and, as its message, the script or module the function belongs to. |

A C function that was calling back into a script has a line of its own in the trace, numbered 0.
Give `NoxConfig.error` a function that does nothing to handle errors in one place only.

## Keeping scripts in check

A script can’t be trusted to finish or to stay small.
`nox_interrupt` stops the running script and may be called from another thread or a signal handler.
`nox_set_step_limit` gives every call the host makes a budget of loop iterations and calls.
`NoxConfig.maxHeap` limits the memory scripts keep alive.
Each stops the script with an error of kind `interrupt` or `memory` that no `try` block catches, and the VM stays usable.

## What the allocator sees

`NoxConfig.reallocate` is asked for 16 KB blocks, out of which the VM serves its small allocations (up to 256 bytes) itself.
It is asked for every larger allocation directly.
A block is returned when nothing in it is used any more, and all of them when the VM is freed.
`nox_gc_bytes` and `maxHeap` count the bytes the program uses, not the blocks.

## Running out of memory

When `NoxConfig.reallocate` returns `NULL`, the program is not lost.
The VM keeps 64 KB in reserve.
It gives that back to the allocator and stops the script with the same `memory` error the heap limit raises.

The reserve is taken again before the next call.
While there is no memory for it, `nox_call` and `nox_eval` fail at once.
They do until the host frees some or clears the globals that hold it (`nox_push_nil`, `nox_set_global`).

A single large allocation that doesn’t fit, or that would cross `maxHeap`, fails before it is made, with a `memory` error the script can catch.

`NoxConfig.fatal` is called only when the reserve is used up too.
The host’s own allocations through the API can use it up, or a script without a loop or a call in it.
`NoxConfig.fatal` must not return, and the VM can’t be used again.
Without it, Nox prints a message and calls `abort()`.

`make test` runs a script again and again while the allocator fails at every allocation in turn (`tests/api/oom_test.c`).

## Handles

`nox_ref` keeps a value (for example a callback) alive from C until `nox_unref`.

## Parents

`nox_set_parent` gives a map a parent.
Reading a key the map does not have goes on to the parent, and to the parent of that.
Assignments always go to the map itself, and `#`, iteration and printing only see its own keys.

Many objects can share their functions this way: `enemy->hit(1)` finds `hit` in the parent and passes `enemy`.
`nox_get_parent` reads it back.
A parent cannot be its own ancestor, and a chain is at most 64 long, however it is put together.
Scripts do not set parents themselves: they declare classes, which are built on this.

## Classes and objects

To the host a class and an object of one are maps (`NOX_TYPE_MAP`).
Calling a class with `nox_call` makes an object.
`nox_get_field` reads its fields and the functions of its class.
`nox_set_field` assigns a field the class declares and refuses any other.
Neither takes a new parent.

## Methods of built-in types

`value->name(...)` on a string, a list, a number or a plain map looks `name` up in a module.
It is the module registered (`nox_register_module`) as `string`, `list`, `math` or `map`.
`nox_open_libs` registers those.
A host that registers its own module under one of the names gives that type its methods.

## Userdata

`nox_new_userdata` wraps C memory with a type tag and a finalizer the collector runs.

### Functions of a type

`nox_set_userdata_fields` gives every userdata of a tag a map to read from, so a type’s functions travel with its values.
Once the map holds `move`, a script writes `sprite->move(1, 0)`, short for `sprite.move(sprite, 1, 0)`, instead of calling a global `sprite_move`.
The map is shared by the type, and scripts can’t assign to it through a userdata.
It can have a parent of its own, which is how one userdata type inherits from another.

### Fields of a value

What each userdata holds by itself, like the position of a sprite, goes through two functions of the type, given to `nox_set_userdata_access`.
`get(userdata, key)` is called when a script reads a field the shared map doesn’t have.
`set(userdata, key, value)` is called when it assigns one, so `sprite.x += 1` reads and writes the C struct.
They are ordinary native functions and raise ordinary errors, for a name they don’t know for instance.

### Operators

A function the shared map holds under the name of an operator gives that operator a meaning for the type.
A [class](language.md#classes) does it the same way.
With `+` there, `position + speed` adds two vectors written in C.
The names are `+`, `-`, `*`, `/`, `<`, `<=`, `==` and `unary -`.

The type of the left operand is asked.
The right one is asked when the left is a number and the sign is one of `+ - * /`.
The operands come in the order they were written.
`==` is asked only about two userdata of the same tag.
A type with `<` but no `<=` gets `a <= b` as `a < b or a == b`.

Such a function takes more than one kind of value, which is what `nox_test_userdata` is for.
It gives the memory of a userdata of a tag, or `NULL` without raising anything.

### Snapshots

Three more names in the shared map let a userdata join a snapshot of the whole program.

| Name | What it gives |
| --- | --- |
| `clone(userdata)` | The copy the global `clone` uses. |
| `save(userdata)` | Plain data (numbers, strings, lists, maps) that `serial.encode` writes for it. |
| `load(data)` | A userdata made from that data again, for `serial.decode`. |

## Modules

`nox_new_library` builds a map from a table of C functions with their names and argument counts.
`nox_register_module` makes a value (usually such a map) importable by name.
`src/lib_gc.c` is a whole module written this way, on the public header alone.

From then on the map is closed.
Every script shares it, so neither a script nor `nox_set_field` can change it, and reading a name it does not have is an error.
`nox_set_constant` does the same for a global: scripts can read it but not assign to it or declare it again.
That is how the library keeps `print` from being replaced by one script for the next.

Modules written in Nox come from `NoxConfig.load`, which decides what `import name;` loads.
It is given the name after `import`, pushes the module’s source as a string and returns `true`.
`import folder.name;` hands it `"folder.name"` whole, so the host decides what the dots mean.
Without a loader nothing can be imported, so an embedded VM never touches the file system unless you let it.

A module is loaded once, and every later `import` gets the same value.
`nox_forget_module` drops it, so the next `import` asks the loader again.
That is how a game reloads a script that changed on disk while it runs.
It forgets the module, then runs the script that imports it again.
Whoever still holds the old module keeps it.

## Lists and maps

The functions are `nox_new_list`, `nox_new_map`, `nox_append`, `nox_insert`, `nox_remove`, `nox_get_index`, `nox_set_index`, `nox_get_field`, `nox_set_field` and `nox_len`.
`nox_next` iterates either in order.
`nox_new_range` makes what `range` does.
They return `false` on a bad container or key instead of raising an error.

## Garbage collector

It is incremental: a collection is cut into small steps that run as the script allocates.
So the program never stops for a whole collection.
Nothing needs to be done for it to work.
A host with a rhythm of its own can drive it, and scripts reach the same controls through the `gc` module.

| Function | Does |
| --- | --- |
| `nox_gc_stop` | Turns the automatic steps off. |
| `nox_gc_step(vm, kilobytes)` | Does a slice when there is time to spare; it returns `true` when a cycle has finished. |
| `nox_gc_start` | Hands control back. |
| `nox_gc_collect` | Runs a full collection. |
| `nox_gc_bytes` | Tells how much memory the VM’s objects use. |
| `nox_gc_tune(vm, pause, stepMultiplier)` | Trades memory for work. |

With `nox_gc_tune` the heap may grow to `pause` percent of what survived the last cycle before the next one starts (200 by default).
The collector works at `stepMultiplier` percent of the speed of allocation (400 by default).

## Fibers

`nox_new_fiber` makes a fiber from a script function.
`nox_call` resumes it with at most one argument; the result is what it yielded or returned.
`nox_fiber_done` tells whether it has finished.
A game can keep a fiber per entity and resume each one every frame.

A C function suspends the fiber it was called in with `return nox_yield(vm);`.
The value on top of the stack is yielded.
The value the fiber is resumed with becomes the result of the call in the script.
That is how a host writes functions that wait.
`wait(2)` yields the two seconds to the host, which resumes the fiber when they have passed.

It only works in a function a script in a fiber called directly, and is an error of kind `fiber` anywhere else.

## Debugging

`nox_set_debug(vm, true)` has scripts compiled with marks in them.
`nox_set_hook` has a function of the host called at those marks:

| Mark | When |
| --- | --- |
| `NOX_HOOK_CALL` | A script function has been entered. |
| `NOX_HOOK_LINE` | A statement is about to run, or a loop goes around. |
| `NOX_HOOK_RETURN` | A function is about to return. |

Inside the hook, `nox_get_frame(vm, level, &frame)` tells the name, module and line of each function that is running, innermost first.
`nox_get_local(vm, level, index)` pushes the variables in scope there one by one and returns their names; `nox_set_local` changes one.
That is what a debugger (breakpoints, stepping, watching variables), a profiler or a coverage tool is built from.

Only scripts compiled in debug mode report anything, and only they pay for it.
A mark is one instruction, so they run a little slower, hook or not.
Everything else runs exactly as it does without the feature.
A hook must not run scripts; it stops one with `nox_interrupt`.

## The collector in a game loop

Left alone, the collector takes its steps whenever the script allocates.
A game may rather pay for collection at a moment of its own choosing, after the frame is drawn.
It stops the collector and steps it by hand:

```c
nox_gc_stop(vm);

while (running) {
  update(vm);            // Calls into scripts; nothing is collected here.
  render();
  nox_gc_step(vm, 64);   // A slice of collection, sized like 64 KB of allocation.
}
```

The steps have to keep up with what the scripts allocate per frame, or the heap grows.
`nox_gc_bytes` shows whether they do.
A larger step, or several while there is time left in the frame, catches up.

A native function that stores a value inside a userdata of its own does not need to tell the collector anything.
Userdata hold no Nox values.
Everything else goes through the API, which does the bookkeeping.
