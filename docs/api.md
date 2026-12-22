# The C API

Every function, type and constant of `include/nox.h`, by subject.
The header's own comments are the last word on each; [embedding.md](embedding.md) explains how the pieces are used together.

Three rules hold everywhere:

- **The stack.**
  Values are passed on a stack.
  Each native function and each host call sees its own window of it.
  Positive indices count from the bottom (in a native function, 1 is the first argument).
  Negative ones count from the top (-1 is the value pushed last).
  Twenty pushes are always safe; ask `nox_check_stack` for more.
- **Errors never `longjmp`.**
  A native function reports an error with `nox_error` or a failed `nox_check_*` and returns; the error is raised then.
  Functions of the API that can fail say so with their result.
- **Nothing is global.**
  All state is in the `NoxVM`.
  Several can live in one process, each used by one thread at a time, and different VMs may run in different threads at once.
  Only `nox_interrupt` may be called from another thread.
  The C locale the host sets (`setlocale`) does not change how scripts read and write numbers: always with a `.`.

## Contents

- [Version](#version)
- [Types](#types)
- [The VM](#the-vm)
- [Libraries and modules](#libraries-and-modules)
- [Running code](#running-code)
- [Keeping scripts in check](#keeping-scripts-in-check)
- [The stack](#the-stack)
- [Pushing values](#pushing-values)
- [Inspecting and reading values](#inspecting-and-reading-values)
- [Lists, maps and ranges](#lists-maps-and-ranges)
- [Functions written in C](#functions-written-in-c)
- [Errors](#errors)
- [Userdata](#userdata)
- [Parents](#parents)
- [Fibers](#fibers)
- [Globals](#globals)
- [Handles](#handles)
- [Debugging](#debugging)
- [The garbage collector](#the-garbage-collector)

## Version

| Name | Meaning |
| --- | --- |
| `NOX_VERSION_MAJOR`, `NOX_VERSION_MINOR`, `NOX_VERSION_PATCH` | The three numbers of the version. |
| `NOX_VERSION_STRING` | The same as text, such as `"1.2.3"`. |

What a change of each number means is in [CONTRIBUTING.md](../CONTRIBUTING.md#version-numbers); what changed in each version is in [CHANGELOG.md](../CHANGELOG.md).

## Types

| Type | Meaning |
| --- | --- |
| `NoxVM` | A virtual machine. |
| `NoxHandle` | A value C code holds on to; see [Handles](#handles). |
| `NoxResult` | `NOX_OK`, `NOX_SYNTAX_ERROR` or `NOX_RUNTIME_ERROR`: how compiling or running ended. |
| `NoxType` | The type of a value: `NOX_TYPE_NIL`, `_BOOL`, `_NUMBER`, `_STRING`, `_FUNCTION`, `_USERDATA`, `_LIST`, `_MAP`, `_FIBER`, `_RANGE`, `_ERROR`, and `NOX_TYPE_NONE` for an index with no value at it. Classes and objects are maps. |
| `NoxErrorType` | What the error callback is told about: `NOX_ERROR_SYNTAX`, `NOX_ERROR_RUNTIME`, `NOX_ERROR_TRACE` (one line of a stack trace) or `NOX_ERROR_WARNING` (a finding of `nox_check`, with the chunk and line of a syntax error). |
| `NoxCFunction` | `int f(NoxVM *vm, int argc)`: a function written in C. Arguments are at 1..`argc`; it returns how many results it left on top of the stack, 0 or 1. |
| `NoxFunction` | One entry of a library table: `name`, `function`, `min`, `max` (arguments). |
| `NoxFinalizer` | `void f(void *data)`: called when a userdata is freed. |
| `NoxReallocFn` | `void *f(void *memory, size_t newSize, void *userData)`: the allocator; like `realloc`, and a size of 0 frees. |
| `NoxWriteFn` | `void f(NoxVM *vm, const char *text)`: where `print` writes. |
| `NoxErrorFn` | `void f(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message)`: where errors are reported. |
| `NoxLoadFn` | `bool f(NoxVM *vm, const char *name)`: finds the source of a module for `import`; pushes it as a string and returns true. |
| `NoxFatalFn` | `void f(NoxVM *vm, const char *message)`: the last resort when memory is gone; must not return. |
| `NoxHookFn` | `void f(NoxVM *vm, int event, int line)`: the debugging hook. |
| `NoxFileFn` | `const char *f(NoxVM *vm, const char *module, void *data)`: the file of a module, for `nox_profile_coverage` and `nox_profile_lines`; `NULL` names it by the module. |
| `NoxDebugIO` | What the debugger talks through: `read` (`bool f(NoxVM *vm, char *line, size_t size, void *data)`, a line of commands; false when there are no more), `write` (`void f(NoxVM *vm, const char *text, void *data)`, what it says; `NULL` for `nox_print`), their `data`, and `poll` (`bool f(NoxVM *vm, void *data)`, or `NULL`): asked every thousand lines or so while the script runs on whether to pause it there, as an editor's pause button does. |
| `NoxName` | What `nox_check_names` tells of a name: its `kind` (`NoxNameKind`: `NOX_NAME_VARIABLE`, `NOX_NAME_FIELD` of a module, `NOX_NAME_MODULE`, the path of an import); `chunk`, `line`, `offset` and `length` (bytes) of where it is; `declChunk`, `declOffset`, `declLength` of where what it stands for is declared (`declChunk` NULL: nowhere in the program, as for a built-in); `module`, the module an import binds it to, a path names, or a field is of (or NULL); `scopeEnd`, for the declaration of a local variable the byte offset where its scope ends, else -1; `fixed`, true for a declaration that cannot be renamed alone (`import shapes;`). A declaration is told as a name that stands for itself. |
| `NoxNameFn` | `void f(NoxVM *vm, const NoxName *name, void *data)`: given each name by `nox_check_names`. |
| `NoxSymbol` | What `nox_outline` tells of a declaration: its `kind` (`NoxSymbolKind`: `NOX_SYMBOL_FUNCTION`, `NOX_SYMBOL_CLASS`, `NOX_SYMBOL_METHOD`, `NOX_SYMBOL_FIELD`, `NOX_SYMBOL_VARIABLE`, `NOX_SYMBOL_CONSTANT`); `offset` and `length` (bytes) of its name; `start` and `end` (bytes) from its first word to its closing brace or semicolon; `parent`, the index of the class it is in, or -1. |
| `NoxSymbolFn` | `void f(NoxVM *vm, const NoxSymbol *symbol, int index, void *data)`: given each declaration by `nox_outline`, with its index. |
| `NoxReduceFn` | `bool f(const char *source, void *data)`: for `nox_reduce`, whether `source` fails as the one being reduced does. |
| `NoxBracketFn` | `void f(NoxVM *vm, int open, int close, void *data)`: given each pair of brackets by `nox_brackets`, by the byte offsets of the two. |
| `NoxFrame` | What `nox_get_frame` fills in: `function`, `module`, `line`, and `start`, the line the function starts on (0 for top-level code). |
| `NoxConfig` | The settings of a new VM: `reallocate`, `write`, `error`, `userData`, `load`, `maxHeap`, `fatal`. |

## The VM

| Function | What it does |
| --- | --- |
| `void nox_init_config(NoxConfig *config)` | Fills a config with the defaults. |
| `int nox_format_error(char *out, size_t size, NoxErrorType type, const char *chunk, int line, const char *message)` | The line the default error callback writes for an error, into `out` as `snprintf` would: for a callback that shows errors elsewhere. |
| `NoxVM *nox_new(const NoxConfig *config)` | Creates a VM; `NULL` config for the defaults. Returns `NULL` when there is no memory. |
| `void nox_free(NoxVM *vm)` | Destroys a VM and runs the finalizers of the userdata it still owns. |
| `void *nox_get_userdata(NoxVM *vm)` | The `userData` of the config. |
| `void nox_print(NoxVM *vm, const char *text)` | Writes through the config's `write`, as `print` does. |

## Libraries and modules

| Function | What it does |
| --- | --- |
| `void nox_open_libs(NoxVM *vm)` | Opens everything below. |
| `void nox_open_base(NoxVM *vm)` | `print`, `read` and `error` only. |
| `void nox_open_core(NoxVM *vm)` | The base functions and `type`, `str`, `num`, `assert`, `fiber`. |
| `void nox_open_math(NoxVM *vm)` | The `math` module. |
| `void nox_open_string(NoxVM *vm)` | The `string` module. |
| `void nox_open_list(NoxVM *vm)` | The `list` module. |
| `void nox_open_map(NoxVM *vm)` | The `map` module. |
| `void nox_open_gc(NoxVM *vm)` | The `gc` module. |
| `void nox_open_time(NoxVM *vm)` | The `time` module. |
| `void nox_open_utf8(NoxVM *vm)` | The `utf8` module. |
| `void nox_open_json(NoxVM *vm)` | The `json` module. |
| `void nox_open_serial(NoxVM *vm)` | The `serial` module. |
| `void nox_open_debug(NoxVM *vm)` | The `debug` module. |
| `void nox_open_io(NoxVM *vm)` | The `io` module (files). Not opened by `nox_open_libs`. |
| `void nox_open_os(NoxVM *vm)` | The `os` module (environment, commands). Not opened by `nox_open_libs`. |
| `void nox_new_library(NoxVM *vm, const char *name, const NoxFunction *functions)` | Pushes a map of the functions in a table that ends with a `NULL` name. |
| `NoxType nox_get_module(NoxVM *vm, const char *name)` | Pushes a module that was registered or imported (nil otherwise) and returns its type. |
| `bool nox_forget_module(NoxVM *vm, const char *name)` | Forgets a module, so the next `import` of it loads it again. False if there is none. |
| `void nox_register_module(NoxVM *vm, const char *name)` | Pops a value and makes it what `import name;` gives. A map registered so is closed to scripts. The modules `string`, `list`, `map` and `math` also hold the methods of those types. |

## Running code

| Function | What it does |
| --- | --- |
| `NoxResult nox_eval(NoxVM *vm, const char *name, const char *source)` | Compiles and runs a script. Globals stay between calls. |
| `NoxResult nox_load(NoxVM *vm, const char *name, const char *source)` | Compiles a script and pushes it as a function of no arguments, without running it. |
| `bool nox_check_names(NoxVM *vm, const char *name, const char *source, NoxNameFn fn, void *data)` | `nox_check`, and then `fn` is called for every name of every script it compiled (a variable, a field of an imported module, a module): where it is and where what it stands for is declared. What an editor needs to go to a declaration, find the uses of a name, or rename it (`nox --lsp`). |
| `bool nox_outline(NoxVM *vm, const char *source, NoxSymbolFn fn, void *data)` | Tells `fn` the declarations of a script at its top level and in its classes, in order, as an editor's outline shows them (`nox --lsp`). It reads the tokens only, so a script with a mistake has an outline too; false where the source cannot be read as tokens, after telling what came before. |
| `bool nox_brackets(NoxVM *vm, const char *source, NoxBracketFn fn, void *data)` | Tells `fn` each pair of brackets (`{ }`, `[ ]`, `( )`, not in strings or comments) as it closes, for an editor's folding (`nox --lsp`); a closing bracket closes the nearest open one of its kind. It reads the tokens only; false where the source cannot be read as tokens. |
| `bool nox_error_span(NoxVM *vm, int *offset, int *length)` | Inside the error callback, for a `NOX_ERROR_SYNTAX` or `NOX_ERROR_WARNING`: the byte offset in the chunk's source of the text the error is about, and its length (0 at the end of the source). False, with -1 and 0, for an error without such a place and outside a callback. For editors, which mark the word. |
| `bool nox_check(NoxVM *vm, const char *name, const char *source)` | Compiles a script and every module it imports, running none of them, and reports what looks like a mistake as `NOX_ERROR_WARNING`: a variable no one declares, a name a module does not have, a module that cannot be found, modules that import each other in a circle, a local variable, function or import nothing uses, code after a `return`, `break` or `continue`. Syntax errors are reported as usual. True if there was nothing to report. Open the libraries and register the modules first; the check declares the script's globals, so use a VM of its own for it. |
| `bool nox_format(NoxVM *vm, const char *source)` | Formats source the one way Nox code is written, as `nox -f` does: two spaces of indent per bracket (a statement that goes on over more lines gets two more levels on the lines after its first), one space or none between tokens by what they are, comments at the ends of neighbouring lines lined up, at most one empty line in a row. Line breaks stay where they were, and the result is checked to have the same tokens as the source. Pushes the result and returns true; pushes a message (`line N: ...`) and returns false if the source cannot be read as tokens. |
| `bool nox_reduce(NoxVM *vm, const char *source, NoxReduceFn fails, void *data)` | The smallest source that `fails` still says fails, as `nox -R` makes it for a bug report: lines are taken out, then tokens, in ever smaller chunks, then a few tokens at every place and pairs of brackets around what they hold, while `fails` says true (delta debugging). Pushes it and returns true; false, pushing nothing, if `source` itself does not fail. `fails` runs each try, thousands for a long script: in a VM of its own with a step limit, usually. |
| `NoxResult nox_call(NoxVM *vm, int argc)` | Calls the function under the `argc` arguments on top; they are replaced by its one result. On an error they are removed and the error has been reported. |
| `NoxType nox_get_error(NoxVM *vm)` | Pushes the error of the host's last failed `nox_call` or `nox_eval` (nil if there was none) and returns its type. Read `kind`, `message`, `value`, `line` and `trace` with `nox_get_field`. |

## Keeping scripts in check

Each of these ends the running script with an error no `try` catches; the VM stays usable.

| Function | What it does |
| --- | --- |
| `void nox_interrupt(NoxVM *vm)` | Stops the script that runs, or the next one, with an error of kind `"interrupt"`. Safe from another thread or a signal handler. |
| `void nox_set_step_limit(NoxVM *vm, long steps)` | Gives each host call that many loop iterations and calls; 0 is no limit. |
| `NoxConfig.maxHeap` | The most bytes scripts may keep; crossing it is an error of kind `"memory"`. |
| `NoxConfig.fatal` | Called when even the VM's reserve of memory is gone. |

## The stack

| Function | What it does |
| --- | --- |
| `int nox_get_top(NoxVM *vm)` | How many values the window holds. |
| `void nox_set_top(NoxVM *vm, int index)` | Grows the window with nils or shrinks it. |
| `void nox_pop(NoxVM *vm, int count)` | Removes values from the top. |
| `bool nox_check_stack(NoxVM *vm, int extra)` | Makes room for that many more pushes; false when there is no memory. |
| `void nox_push_value(NoxVM *vm, int index)` | Pushes a copy of a value. |

## Pushing values

| Function | What it does |
| --- | --- |
| `void nox_push_nil(NoxVM *vm)` | Pushes nil. |
| `void nox_push_bool(NoxVM *vm, bool value)` | Pushes true or false. |
| `void nox_push_number(NoxVM *vm, double value)` | Pushes a number. |
| `void nox_push_string(NoxVM *vm, const char *chars)` | Pushes a copy of a C string. |
| `void nox_push_lstring(NoxVM *vm, const char *chars, size_t length)` | Pushes a copy of bytes, which may hold zeros. |
| `void nox_push_cfunction(NoxVM *vm, NoxCFunction function, const char *name)` | Pushes a C function. |
| `void nox_push_cclosure(NoxVM *vm, NoxCFunction function, const char *name, int count)` | Pushes a C function that carries `count` values of its own, popped from the stack. |
| `void nox_new_list(NoxVM *vm)` | Pushes an empty list. |
| `void nox_new_map(NoxVM *vm)` | Pushes an empty map. |
| `bool nox_new_range(NoxVM *vm, double start, double end, double step)` | Pushes a range, as `range()` makes; false for a step of zero or NaN. |
| `void *nox_new_userdata(NoxVM *vm, size_t size, const char *tag, NoxFinalizer finalizer)` | Pushes a userdata and returns its memory. |
| `bool nox_new_fiber(NoxVM *vm, int index)` | Pushes a fiber that runs the script function at `index`. |

## Inspecting and reading values

| Function | What it does |
| --- | --- |
| `NoxType nox_type(NoxVM *vm, int index)` | The type of a value. |
| `const char *nox_type_name(NoxType type)` | The name of a type. |
| `bool nox_is_nil`, `nox_is_bool`, `nox_is_number`, `nox_is_string`, `nox_is_function`, `nox_is_userdata`, `nox_is_list`, `nox_is_map`, `nox_is_fiber`, `nox_is_error` `(NoxVM *vm, int index)` | Whether a value is of that type. |
| `bool nox_to_bool(NoxVM *vm, int index)` | Truthiness: only nil and false are false. |
| `double nox_to_number(NoxVM *vm, int index)` | The number, or 0. |
| `const char *nox_to_string(NoxVM *vm, int index, size_t *length)` | The string, or `NULL`. It lives as long as the value does. |
| `void *nox_to_userdata(NoxVM *vm, int index)` | The memory of a userdata, or `NULL`. |
| `const char *nox_stringify(NoxVM *vm, int index, size_t *length)` | Pushes any value's string form, as `print` shows it, and returns it. |
| `int nox_len(NoxVM *vm, int index)` | The length of a string, list or map; -1 for anything else. |

## Lists, maps and ranges

Lists are indexed from 0, negative indexes count from the end; maps take any key but nil and NaN, and storing nil removes a key.
None of these raise errors: they return false, pushing nil where they would push.

| Function | What it does |
| --- | --- |
| `bool nox_get_index(NoxVM *vm, int index)` | Pops a key and pushes `container[key]`. |
| `bool nox_set_index(NoxVM *vm, int index)` | Pops a value, then a key, and stores `container[key] = value`. |
| `NoxType nox_get_field(NoxVM *vm, int index, const char *name)` | Pushes `container[name]` and returns its type. |
| `bool nox_set_field(NoxVM *vm, int index, const char *name)` | Pops a value into `container[name]`. |
| `bool nox_append(NoxVM *vm, int index)` | Pops a value onto the end of a list. |
| `bool nox_insert(NoxVM *vm, int index, int position)` | Pops a value into a list at a position. |
| `bool nox_remove(NoxVM *vm, int index, int position)` | Takes an item out of a list and pushes it. |
| `bool nox_next(NoxVM *vm, int index)` | Iterates: pops a key (nil to start) and pushes the next key and value; false at the end. |

## Functions written in C

| Function | What it does |
| --- | --- |
| `void nox_register(NoxVM *vm, const char *name, NoxCFunction function)` | Makes a C function a global. |
| `bool nox_set_arity(NoxVM *vm, int index, int min, int max)` | Says how many arguments a C function takes; -1 for any number. |
| `void nox_push_upvalue(NoxVM *vm, int index)` | Pushes one of the running C function's own values, counted from 1. |
| `bool nox_set_upvalue(NoxVM *vm, int index)` | Pops a value into one of them. |
| `double nox_check_number(NoxVM *vm, int arg)` | The number argument, or an error and 0. |
| `int nox_check_integer(NoxVM *vm, int arg)` | A number without a fraction that fits an `int`. |
| `const char *nox_check_string(NoxVM *vm, int arg, size_t *length)` | The string argument, or an error and `NULL`. |
| `void *nox_check_userdata(NoxVM *vm, int arg, const char *tag)` | A userdata argument of that tag, or an error and `NULL`. |
| `void *nox_test_userdata(NoxVM *vm, int index, const char *tag)` | The memory of a userdata of that tag, or `NULL` without an error: for a function that takes more than one kind of value. |
| `double nox_opt_number(NoxVM *vm, int arg, double fallback)` | A number argument that may be left out. |
| `int nox_opt_integer(NoxVM *vm, int arg, int fallback)` | An integer argument that may be left out. |
| `bool nox_has_error(NoxVM *vm)` | Whether an error waits for the function to return. |
| `int nox_yield(NoxVM *vm)` | Suspends the fiber the function was called in, yielding the top value: `return nox_yield(vm);`. |

## Errors

| Function | What it does |
| --- | --- |
| `int nox_error(NoxVM *vm, const char *format, ...)` | Reports an error of kind `"error"`; returns 0, so `return nox_error(vm, ...);`. |
| `int nox_error_kind(NoxVM *vm, const char *kind, const char *format, ...)` | The same with a kind of the host's own. |
| `int nox_raise(NoxVM *vm)` | Raises the value on top: an error value as it is, anything else as the `value` of a new error. |
| `int nox_raise_kind(NoxVM *vm, const char *kind)` | The same with a kind. |
| `void nox_set_report(NoxVM *vm, bool on)` | With it on, every error that no `try` catches is written down where it is raised, before the functions unwind: kind, message and the variables of each function running, as JSON (see `nox -r` in [building](tools.md#what-a-failure-saw)). Off frees the last one. |
| `const char *nox_error_report(NoxVM *vm)` | The report of the last such error, or `NULL`; valid until the next one. |

## Userdata

| Function | What it does |
| --- | --- |
| `bool nox_set_userdata_fields(NoxVM *vm, const char *tag)` | Pops a map and makes it the shared fields (the functions, usually) of every userdata of a tag. A function named after an operator (`+`, `-`, `*`, `/`, `unary -`, `==`, `<`, `<=`) gives it a meaning for the type; `clone`, `save` and `load` let `clone` and `serial` copy and write it (see the standard library). |
| `void nox_set_userdata_access(NoxVM *vm, const char *tag, NoxCFunction get, NoxCFunction set)` | Functions called when a script reads a field the shared ones do not have, or assigns to one. |

## Parents

| Function | What it does |
| --- | --- |
| `bool nox_set_parent(NoxVM *vm, int index)` | Pops a map or nil and makes it the parent of a map: where reads of missing keys go on. |
| `NoxType nox_get_parent(NoxVM *vm, int index)` | Pushes the parent of a map, or nil. |

## Fibers

| Function | What it does |
| --- | --- |
| `bool nox_new_fiber(NoxVM *vm, int index)` | Pushes a fiber of a script function. Resume it with `nox_call`. |
| `bool nox_fiber_done(NoxVM *vm, int index)` | Whether a fiber has finished. |
| `int nox_yield(NoxVM *vm)` | See [Functions written in C](#functions-written-in-c). |

## Globals

| Function | What it does |
| --- | --- |
| `NoxType nox_get_global(NoxVM *vm, const char *name)` | Pushes a global (nil if there is none) and returns its type. |
| `void nox_set_global(NoxVM *vm, const char *name)` | Pops a value into a global. |
| `void nox_set_constant(NoxVM *vm, const char *name)` | Makes a global a constant for scripts, as the library's functions are. |

## Handles

| Function | What it does |
| --- | --- |
| `NoxHandle *nox_ref(NoxVM *vm, int index)` | Keeps a value alive and reachable from C. |
| `void nox_push_ref(NoxVM *vm, NoxHandle *handle)` | Pushes the value of a handle. |
| `void nox_unref(NoxVM *vm, NoxHandle *handle)` | Lets it go. |

## Debugging

Only scripts compiled in debug mode report events; the others run exactly as they do without a hook.

| Function | What it does |
| --- | --- |
| `void nox_set_debug(NoxVM *vm, bool on)` | Debug mode: scripts compiled while it is on carry the marks the hook is called at. |
| `void nox_set_hook(NoxVM *vm, NoxHookFn hook, int mask)` | Has a function called for `NOX_HOOK_CALL`, `NOX_HOOK_LINE`, `NOX_HOOK_RETURN` and `NOX_HOOK_ERROR` (an error no `try` catches, before the stack unwinds); `NULL` or 0 removes it. |
| `bool nox_get_frame(NoxVM *vm, int level, NoxFrame *frame)` | Describes a running function; level 0 is the innermost. |
| `const char *nox_get_local(NoxVM *vm, int level, int index)` | Pushes a local variable of it and returns its name; `NULL` when there are no more. |
| `bool nox_set_local(NoxVM *vm, int level, int index)` | Pops a value into a local variable. |
| `size_t nox_where(NoxVM *vm, char *out, size_t size)` | The functions running, innermost first, a line each (`heal (game:10), line 12`), as `debug.trace()` gives them, into `out`, cut to fit; returns the length. It allocates nothing and uses no stdio, so a crash handler (a signal handler) can tell which line of the scripts a crash in C came from; `nox` prints it when it crashes. |
| `bool nox_profile_start(NoxVM *vm)` | Turns debug mode on and measures where the time of the scripts loaded after it goes; it takes the place of any hook. False if it already runs. |
| `bool nox_debug_attach(NoxVM *vm, const NoxDebugIO *io)` | Turns debug mode on and attaches the debugger: it stops at the first line, at breakpoints, at `debug.break()` and at errors no `try` catches, reads commands and says what it finds through `io`. `NULL` detaches it. False if one is attached or a profile runs. |
| `bool nox_debug_watch(NoxVM *vm, int level, const char *expression)` | Pushes the value of a watch expression in function `level` (`hero.hp`, `items[1]`, `#items < 3`; nothing is called, so a hook may use it); false with the reason pushed when it cannot be worked out. |
| `bool nox_profile_coverage(NoxVM *vm, NoxFileFn fileOf, void *data)` | Pushes the coverage of the profile so far in LCOV's tracefile format: every line that can run of the scripts loaded since the start, with how often it ran. False if none runs. |
| `bool nox_profile_lines(NoxVM *vm, NoxFileFn fileOf, void *data)` | Pushes the time of every line of the profile so far as JSON, `{"seconds": S, "files": {FILE: [[LINE, RUNS, SECONDS], ...]}}` (S: all the time in the scripts; SECONDS: the line's own), files named as for `nox_profile_coverage`: for an editor to show beside the lines. False if none runs. |
| `bool nox_profile_stop(NoxVM *vm, int rows)` | Ends it, puts debug mode back and pushes the report as a string: the `rows` functions and lines that took the most time (20 for 0). False, pushing nothing, if none runs. |

## The garbage collector

| Function | What it does |
| --- | --- |
| `void nox_gc_collect(NoxVM *vm)` | A full collection. |
| `bool nox_gc_step(NoxVM *vm, int kilobytes)` | A slice of collection; true when it finished a cycle. |
| `void nox_gc_stop(NoxVM *vm)` | Turns automatic collection off. |
| `void nox_gc_start(NoxVM *vm)` | Turns it on again. |
| `size_t nox_gc_bytes(NoxVM *vm)` | The bytes the VM's objects use now. |
| `void nox_gc_tune(NoxVM *vm, int pause, int stepMultiplier)` | How large the heap may grow before a cycle and how fast the collector works, in percent; 0 keeps a setting. |
