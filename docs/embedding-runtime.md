# Memory, limits and debugging

For whoever embeds Nox: how an application keeps scripts within limits, manages their memory and debugs them.
[Embedding Nox](embedding.md) is the page to read first, and [The C API](api.md) lists every name.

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
