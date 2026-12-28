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
[Types for the host](embedding-types.md) goes on with objects and types of the application's own.
[Memory, limits and debugging](embedding-runtime.md) goes on with what keeps scripts in check.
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
`nox_check_type` asks whether one is a list, a map or of any other type, and reports the same.
`nox_opt_number` and `nox_opt_integer` take a fallback for an argument left out.

`nox_error_argument` reports in the same words what else is wrong with one: `Bad argument #2 to 'map.pick' (no such key)`.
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

## Handles

`nox_ref` keeps a value (for example a callback) alive from C until `nox_unref`.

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
