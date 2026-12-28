/*
 * nox.h - the public C API of the Nox scripting language.
 *
 * This is the only header an embedding application needs. Everything under
 * src/ is internal and may change between versions.
 *
 * The API is built around a value stack, like Lua's. Every native function
 * and every host call sees its own window of that stack:
 *
 *   - positive indices count from the bottom of the window: inside a native
 *     function, 1 is the first argument;
 *   - negative indices count from the top: -1 is the last pushed value.
 *
 * Errors never longjmp. A native function reports one with nox_error() (or a
 * failed nox_check*() call); the error is raised as soon as the native
 * returns. This keeps the API safe to use from C++ and easy to reason about.
 */
#ifndef nox_h
#define nox_h

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NOX_VERSION_MAJOR  0
#define NOX_VERSION_MINOR  115
#define NOX_VERSION_PATCH  0
#define NOX_VERSION_STRING "0.115.0"

/* An independent Nox virtual machine. Several can live in one process. */
typedef struct NoxVM NoxVM;

/* A reference to a value that C code holds on to; see nox_ref(). */
typedef struct NoxHandle NoxHandle;

/* The outcome of compiling or running code. */
typedef enum NoxResult {
    NOX_OK,
    NOX_SYNTAX_ERROR,
    NOX_RUNTIME_ERROR
} NoxResult;

/* The types of values. */
typedef enum NoxType {
    NOX_TYPE_NONE = -1, /* An index with no value at it. */
    NOX_TYPE_NIL,
    NOX_TYPE_BOOL,
    NOX_TYPE_NUMBER,
    NOX_TYPE_STRING,
    NOX_TYPE_FUNCTION,
    NOX_TYPE_USERDATA,
    NOX_TYPE_LIST,
    NOX_TYPE_MAP,
    NOX_TYPE_FIBER,
    NOX_TYPE_RANGE,
    NOX_TYPE_ERROR /* What a script's try ... else block catches. */
} NoxType;

/* What an error callback is being told about. */
typedef enum NoxErrorType {
    NOX_ERROR_SYNTAX,  /* A compile error: [line] is where it is, [chunk]
                          the script or module being compiled. */
    NOX_ERROR_RUNTIME, /* A runtime error message; trace lines follow.
                          [chunk] is the kind of the error ("type",
                          "arity", ...). */
    NOX_ERROR_TRACE,   /* One line of the stack trace, innermost first:
                          [chunk] is the function, [line] the line and
                          [message] the script or module the function is
                          in. [line] is 0 for a function written in C,
                          which has only its name, and -1 for a "frames
                          omitted" note, which is all in [message]. */
    NOX_ERROR_WARNING  /* Something nox_check found that looks like a
                          mistake; [chunk] and [line] as for a compile
                          error. Nothing else reports one. */
} NoxErrorType;

/*
 * A native function. Its arguments are at indices 1..argc. It returns the
 * number of results it left on top of the stack: 0 (the call evaluates to
 * nil) or 1. To fail, return nox_error(vm, ...).
 */
typedef int (*NoxCFunction)(NoxVM *vm, int argc);

/* Called when a garbage-collected userdata is freed. */
typedef void (*NoxFinalizer)(void *data);

/*
 * Allocator: like realloc, and newSize 0 means free. Must return NULL only on
 * failure.
 */
typedef void *(*NoxReallocFn)(void *memory, size_t newSize, void *userData);

/* Output of print(). */
typedef void (*NoxWriteFn)(NoxVM *vm, const char *text);

/* Error reporting. [chunk] is the chunk or function name, may be NULL. */
typedef void (*NoxErrorFn)(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message);

/* Finds the source of a module for `import name;`. Push the source as a
   string and return true, or return false if there is no such module. A
   module runs once; later imports reuse the value it returned. For
   `import folder.name;` [name] is the whole path, "folder.name", at most 255
   characters of letters, digits, underscores and dots: what the dots mean
   (folders, usually) is up to the loader. */
typedef bool (*NoxLoadFn)(NoxVM *vm, const char *name);

/* Called when the VM cannot go on: the allocator has no memory left and the
   VM's own reserve is used up too (see docs/embedding-runtime.md). It must not
   return; the VM and everything in it must not be touched again. */
typedef void (*NoxFatalFn)(NoxVM *vm, const char *message);

typedef struct NoxConfig {
    NoxReallocFn reallocate; /* Default: realloc/free. */
    NoxWriteFn write;        /* Default: writes to stdout. */
    NoxErrorFn error;        /* Default: writes to stderr. */
    void *userData;          /* Passed to reallocate; see nox_get_userdata. */
    NoxLoadFn load;          /* Default: NULL, so nothing can be imported. */
    size_t maxHeap;          /* Most bytes scripts may keep; default 0: no limit. */
    NoxFatalFn fatal;        /* Default: NULL, which prints and calls abort(). */
} NoxConfig;

/* The text the default error callback writes for an error, a line with its
   end, as snprintf writes it into [out]: an error callback of the host's
   that shows errors elsewhere words them the same. */
int nox_format_error(char *out, size_t size, NoxErrorType type, const char *chunk, int line, const char *message);

/* Fill [config] with the defaults. */
void nox_init_config(NoxConfig *config);

/* Create a VM. [config] may be NULL for the defaults. NULL if out of memory. */
NoxVM *nox_new(const NoxConfig *config);

/* Destroy a VM, running the finalizers of every userdata it still owns. */
void nox_free(NoxVM *vm);

/* The config's userData. */
void *nox_get_userdata(NoxVM *vm);

/* Write [text] through the configured write callback (what print uses). */
void nox_print(NoxVM *vm, const char *text);

/* Define the base library: print(...), read() and error(value). */
void nox_open_base(NoxVM *vm);
/* The base library plus type, str, num, assert, fiber, clone and same, and
   the modules math, string, list, map, gc, time, utf8, json and serial
   (scripts load them with `import math;` etc.). */
void nox_open_libs(NoxVM *vm);
/* The parts nox_open_libs is made of, for a host that wants only some:
   nox_open_core opens the base functions and type, str, num, assert,
   fiber, clone and same; each of the others registers one module. A script
   that imports a module the host left out gets the error of a module that is
   not there. */
void nox_open_core(NoxVM *vm);
void nox_open_math(NoxVM *vm);
void nox_open_string(NoxVM *vm);
void nox_open_list(NoxVM *vm);
void nox_open_map(NoxVM *vm);
void nox_open_gc(NoxVM *vm);
void nox_open_time(NoxVM *vm);
void nox_open_utf8(NoxVM *vm);
void nox_open_json(NoxVM *vm);
void nox_open_serial(NoxVM *vm);
void nox_open_debug(NoxVM *vm);
/* Two modules nox_open_libs leaves out, because they reach outside the VM:
   io reads, writes, removes and renames files by name, and os reads the
   environment and runs commands. A host that trusts its scripts with that
   opens them itself, as the `nox` command does. os.args is an empty list
   for the host to fill with the arguments the program was given:
   nox_get_module(vm, "os"), nox_get_field(vm, -1, "args"), nox_append. */
void nox_open_io(NoxVM *vm);
void nox_open_os(NoxVM *vm);
/* One function of a library: its name, the C function and how many
   arguments it takes (see nox_set_arity; a max of -1 is any number). */
typedef struct NoxFunction {
    const char *name;
    NoxCFunction function;
    int min;
    int max;
} NoxFunction;
/* Push a new map holding [functions], a table ended by an entry whose name
   is NULL. Errors name each function "name.function". Add anything else
   the module has (constants, say) and hand it to nox_register_module: this
   is how the built-in modules are made (src/lib_math.c is a short one). */
void nox_new_library(NoxVM *vm, const char *name, const NoxFunction *functions);
/* Pop a value and make it importable as module [name]: `import name;`
   then gives it without asking the loader. The modules named string, list,
   map and math also hold the methods of those types (math: of numbers):
   `"abc"->upper()` calls the `upper` of the module registered as string.
   A map registered this way is closed from then on: every script shares
   it, so nothing can be assigned to it (nox_set_field included) and
   reading a key it does not have is an error. */
void nox_register_module(NoxVM *vm, const char *name);
/* Push the module [name] and return its type: what was registered under the
   name or what a script that imported it got. Pushes nil, without asking
   the loader, for a module that is neither. For the host to call a
   module's functions or read what it holds. */
NoxType nox_get_module(NoxVM *vm, const char *name);
/* Forget the module [name], so that the next `import name;` asks the loader
   again and runs what it gives: how a host reloads a script that changed
   on disk while the program runs. Whoever imported the module before keeps
   the value they got; run those scripts again for them to see the new one.
   False if there is no such module. */
bool nox_forget_module(NoxVM *vm, const char *name);

/*
 * Compile and run [source]. [name] identifies the chunk in error messages.
 * Globals persist between calls on the same VM.
 */
NoxResult nox_eval(NoxVM *vm, const char *name, const char *source);

/*
 * Compile [source] without running it and push it as a function that takes
 * no arguments; nox_call then runs it and gives the value the script
 * returned (nil if none). On a syntax error, which is reported as usual,
 * nothing is pushed.
 */
NoxResult nox_load(NoxVM *vm, const char *name, const char *source);

/*
 * Look for mistakes in [source] and in every module it imports (asking the
 * loader for each), running none of them. Syntax errors are reported as
 * usual, and as NOX_ERROR_WARNING what would only fail, or do nothing,
 * when it ran: a variable no one declares, a name a module does not have,
 * a module that cannot be found, modules that import each other in a
 * circle, a local variable, function or import nothing uses, code after a
 * return, break or continue, `value->name()` where nothing of the program
 * has a `name`. Returns true if there was nothing to report. Open the libraries
 * and register the modules the program runs with first: they are what a
 * script is checked against. The check declares the script's global names
 * in the VM, so a VM is best used for checking or for running, not both.
 * The names a script gives values under stay with the VM as well: of a
 * program in several scripts (its tests, say), check the main one first,
 * so that the others are held to the names of all of it.
 */
bool nox_check(NoxVM *vm, const char *name, const char *source);

/* Formats [source] the one way Nox code is written (nox -f): two spaces
 * of indent per bracket (a statement that goes on over more lines gets two
 * more levels on the lines after its first), one space or none between tokens by what they are,
 * comments at the ends of neighbouring lines lined up, at most one empty
 * line in a row. Line breaks stay where they were, and the tokens are
 * checked to be the same as before. Lines end as the source's first line
 * does: with "\r\n" (Windows) or "\n". Pushes the result and returns true;
 * pushes a message ("line N: ...") and returns false if the source cannot
 * be read as tokens (an unterminated string, a stray character).
 */
bool nox_format(NoxVM *vm, const char *source);

/*
 * The smallest source that still fails as [source] does, for a bug report
 * or a test: [fails] runs a source (in a VM of its own, usually) and says
 * whether it fails the same way. Lines are taken out first, then tokens,
 * in ever smaller chunks, then a few tokens at every place and pairs of
 * brackets around what they hold, while [fails] still says true (delta
 * debugging). `nox -R` makes it.
 * Pushes the result and returns true; returns false and pushes nothing if
 * [source] itself does not fail. [fails] may be called thousands of times,
 * so it should stop a script that runs away (nox_set_step_limit).
 */
typedef bool (*NoxReduceFn)(const char *source, void *data);
bool nox_reduce(NoxVM *vm, const char *source, NoxReduceFn fails, void *data);

/* What a declaration of nox_outline is. */
typedef enum {
    NOX_SYMBOL_FUNCTION,  /* fun name() at the top level */
    NOX_SYMBOL_CLASS,
    NOX_SYMBOL_METHOD,    /* fun name() in a class, an operator's too */
    NOX_SYMBOL_FIELD,     /* var name in a class */
    NOX_SYMBOL_VARIABLE,  /* var name at the top level */
    NOX_SYMBOL_CONSTANT   /* def name at the top level */
} NoxSymbolKind;

/* A declaration of a script: its name (bytes [offset], [length]), the
   bytes from its first word to its end ([start], [end]: the closing brace,
   or the semicolon), and the index of the class it is in among those told
   before it (-1 at the top level). */
typedef struct NoxSymbol {
    NoxSymbolKind kind;
    int offset;
    int length;
    int start;
    int end;
    int parent;
} NoxSymbol;

typedef void (*NoxSymbolFn)(NoxVM *vm, const NoxSymbol *symbol, int index, void *data);

/* Tells [fn] the declarations of [source] at its top level and in its
 * classes, in order, as an editor's outline shows them: it reads the
 * tokens only, so a script with a mistake has an outline too. Returns
 * false where the source cannot be read as tokens (what was told before
 * stays told).
 */
bool nox_outline(NoxVM *vm, const char *source, NoxSymbolFn fn, void *data);

typedef void (*NoxBracketFn)(NoxVM *vm, int open, int close, void *data);

/* Tells [fn] each pair of brackets of [source] ({ }, [ ] and ( ), not
 * those inside strings or comments) by the bytes of the two, as each
 * closes: for an editor's folding. A closing bracket closes the nearest
 * open one of its kind; one with none open is passed over. Like
 * nox_outline it reads the tokens
 * only, and returns false where the source cannot be read as tokens. */
bool nox_brackets(NoxVM *vm, const char *source, NoxBracketFn fn, void *data);

/* What a name of nox_check_names is. */
typedef enum {
    NOX_NAME_VARIABLE,  /* A variable, or a parameter. */
    NOX_NAME_FIELD,     /* A field of a module: `shapes.area`, or the key of
                           the map a module returns. */
    NOX_NAME_MODULE     /* The path of an import. */
} NoxNameKind;

/*
 * A name in a checked script, as nox_check_names tells it: in the chunk
 * [chunk] (named as the error callback names it), at byte [offset] for
 * [length] bytes, on [line]; and the variable or module field it stands
 * for, declared in [declChunk] at [declOffset] for [declLength] bytes.
 * declChunk is NULL when the program declares it nowhere (a built-in, a
 * field of a module the host provides, or a mistake). A declaration is
 * told too, as a name that stands for itself.
 *
 * [module] is the chunk name of the module the name is bound to by an
 * import, the module a path names, or the module a field is of; else NULL.
 * [fixed] says a declaration cannot be renamed by changing just its text:
 * the name of `import shapes;` is also the module's. [scopeEnd] is, for
 * the declaration of a local variable, the byte offset where it goes out
 * of scope; -1 for any other name. [alone] says the name is the key and the
 * value of a map at once, `[= area]`: as what a module returns it is told
 * twice, as the variable and as the field.
 */
typedef struct NoxName {
    NoxNameKind kind;
    const char *chunk;
    int line;
    int offset;
    int length;
    const char *declChunk;
    int declOffset;
    int declLength;
    const char *module;
    bool fixed;
    int scopeEnd;
    bool alone;
} NoxName;

typedef void (*NoxNameFn)(NoxVM *vm, const NoxName *name, void *data);

/*
 * nox_check, and once it is done, [fn] is called for every name of every
 * script it compiled: what an editor needs to go to where a name is
 * declared, find where it is used, or rename it. Only names it can tell
 * for sure are told: a variable, a field of an imported module, a module.
 */
bool nox_check_names(NoxVM *vm, const char *name, const char *source, NoxNameFn fn, void *data);

/*
 * Inside the error callback for a NOX_ERROR_SYNTAX or NOX_ERROR_WARNING:
 * where in the source of the chunk the error is, as the byte offset of
 * the text it is about and its length in bytes (0 at the end of the
 * source). False, and both -1 and 0, for an error that has no such place,
 * for every other kind of error, and outside the callback. For editors, which mark the word.
 */
bool nox_error_span(NoxVM *vm, int *offset, int *length);

/*
 * Call the function at index -(argc + 1) with the [argc] values above it.
 * On success they are replaced by the single result. On error the error has
 * already been reported, they are removed, and when the caller is itself a
 * native function the error propagates once it returns.
 */
NoxResult nox_call(NoxVM *vm, int argc);

/*
 * Push the error that made the host's last nox_call or nox_eval return
 * NOX_RUNTIME_ERROR, and return its type: NOX_TYPE_ERROR, or NOX_TYPE_NIL
 * (pushing nil) when that call succeeded or failed to compile. Read its
 * kind, message, value, line and trace with nox_get_field. To handle errors
 * here only, give NoxConfig.error a function that does nothing.
 */
NoxType nox_get_error(NoxVM *vm);

/*
 * The report of an error: with nox_set_report on, every error that no try
 * catches is written down where it is raised, before the functions unwind,
 * as one line of JSON text:
 *   {"nox": "0.115.0", "kind": KIND, "message": MESSAGE,
 *    "frames": [{"function": F, "module": M, "line": L,
 *                "locals": {NAME: VALUE, ...}}, ...]}
 * the innermost function first, each local variable in scope at its line
 * with its value in string form (cut to 200 bytes). nox_error_report gives
 * the report of the last such error, or NULL when there was none since
 * reporting was turned on; it stays valid until the next one. What a host
 * keeps of a failure (a crash report, a proof) can hold it, so the values
 * the variables had are there where no debugger was.
 */
void nox_set_report(NoxVM *vm, bool on);
const char *nox_error_report(NoxVM *vm);

/*
 * Keeping scripts in check. Each of these stops the running script with an
 * error that no try block catches; the host's nox_call or nox_eval returns
 * NOX_RUNTIME_ERROR and the VM stays usable. The script is stopped at its
 * next loop iteration or call (give or take a thousand), so not while it is
 * inside a native function.
 *
 * nox_interrupt stops the script that is running, or the next one to run,
 * with an error of kind "interrupt". It only sets a flag, so it may be
 * called from another thread or a signal handler.
 *
 * nox_set_step_limit gives every nox_call and nox_eval the host makes that
 * many steps (loop iterations and calls) before it is stopped with an error
 * of kind "interrupt"; 0 means no limit.
 *
 * NoxConfig.maxHeap limits the memory scripts keep alive. When a garbage
 * collection cannot bring the heap under it, the script is stopped with an
 * error of kind "memory". The limit is soft: a small allocation that
 * crosses it still happens.
 *
 * Running out of memory for real, when NoxConfig.reallocate returns NULL,
 * ends the same way: the VM keeps a block of 64 KB in reserve, gives it back
 * to the allocator and stops the script with an error of kind "memory". The
 * reserve is taken again before the next call runs; while it cannot be had,
 * nox_call and nox_eval fail with that error (or a syntax error) at once,
 * until the host frees memory or lets go of what the scripts hold.
 *
 * One large allocation that there is no memory for, or that would cross
 * maxHeap (a long string, a list or a map that grows), fails before it is
 * made, with an error of kind "memory" that a try block can catch like any
 * other.
 *
 * NoxConfig.fatal is the last resort, for when the reserve is used up as
 * well (the host's own C code allocating through the API can do that, or a
 * script with no loop and no call in it). It must not return.
 */
void nox_interrupt(NoxVM *vm);
void nox_set_step_limit(NoxVM *vm, long steps);

/* Stack. */
int nox_get_top(NoxVM *vm);             /* Number of values in the window. */
void nox_set_top(NoxVM *vm, int index); /* Grow (with nils) or shrink. */
void nox_pop(NoxVM *vm, int count);
bool nox_check_stack(NoxVM *vm, int extra); /* Room for [extra] more pushes. */
void nox_push_value(NoxVM *vm, int index);  /* Push a copy. */

/* Pushing. Up to 20 pushes are always safe; use nox_check_stack for more. */
void nox_push_nil(NoxVM *vm);
void nox_push_bool(NoxVM *vm, bool value);
void nox_push_number(NoxVM *vm, double value);
void nox_push_string(NoxVM *vm, const char *chars);
void nox_push_lstring(NoxVM *vm, const char *chars, size_t length);
void nox_push_cfunction(NoxVM *vm, NoxCFunction function, const char *name);
/* Push a C function that carries [count] values of its own, popped from the
   stack: the first one pushed is the first. While the function runs it reads
   them with nox_push_upvalue and replaces them with nox_set_upvalue, by
   number from 1. This is how a function finds its data (a pointer in a
   userdata, a counter, a callback) without a global. */
void nox_push_cclosure(NoxVM *vm, NoxCFunction function, const char *name, int count);
/* Push value [index] of the running C function (nil if it has none there). */
void nox_push_upvalue(NoxVM *vm, int index);
/* Pop a value into value [index] of the running C function. False, with the
   value still popped, if it has none there. */
bool nox_set_upvalue(NoxVM *vm, int index);
/* Say how many arguments the C function at [index] takes: from [min] to
   [max], a [max] of -1 being any number. A call with another count is an
   error of kind "arity" raised before the function runs, as for a function
   written in Nox. Functions take any number until told otherwise. False if
   the value is not a C function. */
bool nox_set_arity(NoxVM *vm, int index, int min, int max);
/* Push a new userdata of [size] bytes and return its memory. [tag] names the
   type (compared with strcmp by nox_check_userdata) and must outlive it. */
void *nox_new_userdata(NoxVM *vm, size_t size, const char *tag, NoxFinalizer finalizer);
/* Pops a map (or nil) and makes it the parent of the map at [index]: a
   read of a key that map does not have goes on to its parent, and to the
   parent of that. Assignments always go to the map itself, and its length
   and iteration only see its own keys. This is how many objects share
   their functions: `enemy->hit(1)` finds `hit` in the parent and passes
   `enemy`. The map given to nox_set_userdata_fields can have a parent too,
   so a userdata type can inherit from another. False, and nothing changes,
   if either value is of the wrong type, if the parent would be its own
   ancestor, or if the chain would be longer than 64. */
bool nox_set_parent(NoxVM *vm, int index);
/* Pushes the parent of the map at [index], or nil. */
NoxType nox_get_parent(NoxVM *vm, int index);
/* Pop a map and make it the fields of every userdata tagged [tag], those
   that exist already too: `sprite.name` and `sprite[key]` read from the map
   and give nil for a key it does not have. Usually it holds the functions
   of the type, called as `sprite.move(sprite, 1, 0)`. A script cannot
   assign to the shared fields through a userdata. A function stored there
   under the name of an operator gives it a meaning for the type, as in a
   class: "+", "-", "*", "/", "<" and "<=" are called with both operands
   when the left one is such a userdata (`a > b` asks `b < a`), "unary -"
   with the one, and "==" with two different userdata of this tag, which
   are not equal without it. Functions named clone, save and load let the
   base function clone and the serial module copy and write a userdata
   (docs/stdlib.md). [tag] must outlive the VM. False if the value
   is not a map. */
bool nox_set_userdata_fields(NoxVM *vm, const char *tag);
/* What each userdata tagged [tag] holds by itself, like the x of a sprite.
   When a script reads a field the shared fields do not have, [get] is
   called with the userdata and the key as its arguments and returns the
   value (or nothing, for nil; or raises an error for a name it does not
   know). When a script assigns to any field, [set] is called with the
   userdata, the key and the value. Either may be NULL: without [get] such
   a field reads as nil, without [set] assigning is an error. A userdata
   whose tag has neither fields nor a get function cannot be indexed.
   nox_get_index and nox_get_field, the host's own reads, only look at the
   shared fields. */
void nox_set_userdata_access(NoxVM *vm, const char *tag, NoxCFunction get, NoxCFunction set);

/* Inspecting. */
NoxType nox_type(NoxVM *vm, int index);
const char *nox_type_name(NoxType type);
bool nox_is_nil(NoxVM *vm, int index);
bool nox_is_bool(NoxVM *vm, int index);
bool nox_is_number(NoxVM *vm, int index);
bool nox_is_string(NoxVM *vm, int index);
bool nox_is_function(NoxVM *vm, int index);
bool nox_is_userdata(NoxVM *vm, int index);
bool nox_is_list(NoxVM *vm, int index);
bool nox_is_map(NoxVM *vm, int index);
bool nox_is_fiber(NoxVM *vm, int index);
bool nox_is_error(NoxVM *vm, int index);

/* Reading. Each returns a zero value when the type does not match. */
bool nox_to_bool(NoxVM *vm, int index); /* Truthiness: only nil and false are false. */
double nox_to_number(NoxVM *vm, int index);
const char *nox_to_string(NoxVM *vm, int index, size_t *length); /* NULL if not a string. */
void *nox_to_userdata(NoxVM *vm, int index);
/* Push the string form of any value (as print shows it) and return it. When
   there is no memory for it the string is empty, and a native function that
   asked raises an error of kind "memory" when it returns. */
const char *nox_stringify(NoxVM *vm, int index, size_t *length);

/* Lists and maps. Lists are indexed from 0 and negative indexes count from
   the end; maps take any key but nil and NaN, and storing nil removes a key.
   Strings can be read by index too. None of these raise errors: they return
   false (pushing nil where they would push) on a bad container or key. */
void nox_new_list(NoxVM *vm);
void nox_new_map(NoxVM *vm);
/* Length of a string, list or map; -1 for anything else. */
int nox_len(NoxVM *vm, int index);
/* Pop a key and push container[key] (nil for a missing map key). */
bool nox_get_index(NoxVM *vm, int index);
/* Pop a value and then a key, and store container[key] = value. Storing at
   index #list appends. */
bool nox_set_index(NoxVM *vm, int index);
/* Push container[name] and return its type. */
NoxType nox_get_field(NoxVM *vm, int index, const char *name);
/* Pop a value and store it as container[name]. */
bool nox_set_field(NoxVM *vm, int index, const char *name);
/* Pop a value and append it to a list. False if it is not a list, or there
   is no memory for it to grow. */
bool nox_append(NoxVM *vm, int index);
/* Pop a value and put it into a list at [position], moving what was there
   and after it one place on. A negative position counts from the end and
   the length itself appends. False, with the value still popped, for a
   position outside the list or a value that is not a list. */
bool nox_insert(NoxVM *vm, int index, int position);
/* Take the item at [position] out of a list and push it; the items after
   it move one place back. Pushes nil and returns false if there is no such
   item. */
bool nox_remove(NoxVM *vm, int index, int position);
/* Iterate a list (by index) or a map (in insertion order): pop a key (start
   with nil) and push the next key and value. Returns false, pushing nothing,
   at the end. Do not add or remove map keys while iterating. */
bool nox_next(NoxVM *vm, int index);

/* Pushes the range of numbers start, start + step, ... up to but not
   including [end], which is what the script function range() makes, and
   returns true. A zero or NaN step pushes nothing and returns false. */
bool nox_new_range(NoxVM *vm, double start, double end, double step);

/* Fibers. nox_new_fiber pushes a fiber that runs the script function at
   [index] (one taking at most 1 argument) and returns true; otherwise it
   pushes nothing and returns false. Resume a fiber with nox_call: it takes at
   most 1 argument and gives back the value yielded or returned. */
bool nox_new_fiber(NoxVM *vm, int index);
bool nox_fiber_done(NoxVM *vm, int index); /* Finished: returned or failed. */

/* Argument checks for native functions: on a mismatch they report an error
   (raised when the native returns) and return a zero value: 0 or NULL. */
double nox_check_number(NoxVM *vm, int arg);
/* A number without a fraction that fits an int; 0 on a mismatch. */
int nox_check_integer(NoxVM *vm, int arg);
/* The same for an argument that may be left out or nil: [fallback] then. */
double nox_opt_number(NoxVM *vm, int arg, double fallback);
int nox_opt_integer(NoxVM *vm, int arg, int fallback);
/* Whether an error is waiting to be raised when the native returns: a check
   has failed or nox_error was called. For a native that would rather not
   go on with the zero values the checks gave it. */
bool nox_has_error(NoxVM *vm);
const char *nox_check_string(NoxVM *vm, int arg, size_t *length);
void *nox_check_userdata(NoxVM *vm, int arg, const char *tag);
/* The memory of the userdata at [index] if it is one of type [tag], else
   NULL, without reporting anything: for a native that takes more than one
   kind of value, such as an operator function. */
void *nox_test_userdata(NoxVM *vm, int index, const char *tag);

/* Report an error from a native function. Always returns 0, so a native can
   end with: return nox_error(vm, "..."); A script that catches it receives
   an error value whose `message` is the text and whose `kind` is "error". */
int nox_error(NoxVM *vm, const char *format, ...);
/* Like nox_error, with the error's [kind]: a short, stable word such as "io"
   that scripts branch on instead of the message text. The kinds the VM and
   the standard library use are listed in docs/language.md. */
int nox_error_kind(NoxVM *vm, const char *kind, const char *format, ...);
/* Like nox_error, for an argument the native cannot use, as the checks above
   say it: nox_error_argument(vm, 2, "%s has no such key", name) reports "Bad
   argument #2 to 'map.pick' (ages has no such key)", of the kind
   "argument". */
int nox_error_argument(NoxVM *vm, int arg, const char *format, ...);
/* Like nox_error, but raises the value on top of the stack (popped). An
   error value (one a script caught and passed along) is raised again as it
   is, keeping its kind and trace. Anything else becomes the `value` of a new
   error of kind "error" (or [kind]), whose message is the value's string
   form. Always returns 0. */
int nox_raise(NoxVM *vm);
int nox_raise_kind(NoxVM *vm, const char *kind);

/* Suspend the fiber the native was called in, like `yield` in a script:
   `return nox_yield(vm);` yields the value on top of the stack to whoever
   resumed the fiber, and the fiber stops at the call of this native. The
   value it is resumed with becomes the result of that call; the native
   itself is not entered again. This is how a host writes functions that
   wait, such as wait(seconds): the native yields what it is waiting for and
   the host resumes the fiber when it has happened.
   It takes effect when the native returns (there is no longjmp), and only
   in a native that a script running in a fiber called directly: outside of
   any fiber, or in a function reached through nox_call from another native,
   the call fails with an error of kind "fiber". An error reported by the
   same native comes first. Always returns 1. */
int nox_yield(NoxVM *vm);

/* Debugging.
 *
 * nox_set_debug turns debug mode on or off: scripts compiled while it is
 * on carry marks, an instruction each, where a function has been entered,
 * where a statement starts or a loop goes around, and where a function is
 * about to return. They make those scripts a little larger and slower;
 * scripts compiled without it have none and run exactly as ever. Turn it
 * on before loading what is to be debugged.
 *
 * nox_set_hook has [hook] called at those marks, for the events in [mask]:
 * NOX_HOOK_CALL (the arguments are in place), NOX_HOOK_LINE and
 * NOX_HOOK_RETURN (the variables are still there). [line] is the line of
 * the function's head, of the statement, or of the return. NOX_HOOK_ERROR
 * is an error that no try block catches, raised at [line] (also in code
 * compiled without debug mode): the functions are all still there, and
 * nox_get_error pushes the error. An error the host stops the script
 * with (nox_interrupt, a step or heap limit) is not reported to it. A NULL hook or
 * a mask of 0 removes it; it may be set and removed at any time, also from
 * inside the hook or by a C function a script calls. Code compiled without
 * debug mode reports nothing, and neither do functions written in C.
 *
 * The hook may look around with the functions below and with the rest of
 * the API, on a stack window of its own, but it must not run scripts
 * (nox_call, nox_eval). To stop the script, call nox_interrupt: it stops
 * at once, at the mark of the hook or the next one. An error
 * that unwinds functions does not report their returns, and a fiber that
 * yields reports none either.
 *
 * nox_get_frame describes a function that is running: [level] 0 is the
 * innermost, 1 the one that called it, and so on through the fiber or the
 * main script that is running. It returns false when there is no such level.
 * The strings stay valid while the function is on the stack.
 *
 * nox_get_local pushes the value of a local variable of that function and
 * returns its name: [index] counts from 0 through the variables in scope at
 * the line being run, parameters first. It returns NULL and pushes nothing
 * when there are no more. nox_set_local pops a value into that variable
 * and returns false if there is none.
 */
#define NOX_HOOK_CALL   1
#define NOX_HOOK_RETURN 2
#define NOX_HOOK_LINE   4
#define NOX_HOOK_ERROR  8

typedef void (*NoxHookFn)(NoxVM *vm, int event, int line);

typedef struct NoxFrame {
    const char *function; /* Its name; the script's or module's for top-level code. */
    const char *module;   /* The script or module it was written in. */
    int line;             /* The line it is at. */
    int start;            /* The line its code starts at, 0 for top-level code:
                             with [function] and [module], it tells functions
                             of one name apart. */
} NoxFrame;

void nox_set_hook(NoxVM *vm, NoxHookFn hook, int mask);
void nox_set_debug(NoxVM *vm, bool on);
bool nox_get_frame(NoxVM *vm, int level, NoxFrame *frame);
const char *nox_get_local(NoxVM *vm, int level, int index);
bool nox_set_local(NoxVM *vm, int level, int index);

/*
 * Where the scripts are: the functions running, innermost first, a line
 * each ("top level of main, line 3", "heal (game:10), line 12"), into
 * [out], cut to fit and ended with a zero byte; returns its length. It
 * allocates nothing and calls no stdio, so a host's crash handler (a
 * signal handler) can tell which line of the scripts a crash in C came
 * from. debug.trace() gives the same text, and the `nox` program prints
 * it when it crashes.
 */
size_t nox_where(NoxVM *vm, char *out, size_t size);

/* Profiling: where the time of a script goes.
 *
 * nox_profile_start turns debug mode on and sets a hook of its own (it
 * takes the place of any other) that measures the time spent at every line
 * and in every function of the scripts loaded after it. Their own time is
 * a function's self time; its total time also counts the functions it
 * calls, looked at once a millisecond. Returns false if it already runs.
 *
 * nox_profile_stop ends it, puts debug mode back as it was and pushes the
 * report: a string with the [rows] functions and lines where the most time
 * went (20 when [rows] is 0 or less). Returns false and pushes nothing if
 * no profile runs.
 */
bool nox_profile_start(NoxVM *vm);
bool nox_profile_stop(NoxVM *vm, int rows);

/* The coverage of the profile so far, before nox_profile_stop: pushes, in
 * the tracefile format of LCOV (which editors and coverage tools read),
 * every line of the scripts loaded since nox_profile_start that can run,
 * with how often it ran; never is 0. A file is named by what [fileOf]
 * returns for the module (the script's or module's name, as errors name
 * it), or by the module itself when it is NULL or returns NULL. Returns
 * false and pushes nothing if no profile runs.
 */
typedef const char *(*NoxFileFn)(NoxVM *vm, const char *module, void *data);
bool nox_profile_coverage(NoxVM *vm, NoxFileFn fileOf, void *data);

/* The time of every line of the profile so far, before nox_profile_stop,
 * for an editor to show beside the lines: pushes JSON text,
 * {"seconds": S, "files": {FILE: [[LINE, RUNS, SECONDS], ...], ...}}, S
 * being all the time spent in the scripts and SECONDS a line's own, the
 * files named as by nox_profile_coverage. Returns false and pushes nothing
 * if no profile runs.
 */
bool nox_profile_lines(NoxVM *vm, NoxFileFn fileOf, void *data);

/* The debugger: whoever debugs stops the script and looks around in it.
 *
 * nox_debug_attach turns debug mode on and attaches it; load the scripts
 * after it. It stops the script at the first line it runs, at breakpoints,
 * where a script calls debug.break() (which does nothing without a
 * debugger) and where an error that no try catches is raised, before the
 * functions unwind (nox_get_error gives the error while it is stopped
 * there), says where and calls [read] of [io] for a line of commands
 * (help lists them) until one lets the script go on. [read] puts the line
 * into [line], at most [size] bytes with the terminating zero, and returns
 * false when there are no more, which lets the script run on. What the
 * debugger says goes to [write], or through nox_print when it is NULL;
 * [data] is passed to both. A NULL [io] detaches the debugger and puts debug
 * mode back. Returns false if a debugger is attached already or a profile
 * runs: they share the hook, which the debugger takes while it has
 * something to stop at. [poll], when not NULL, is asked every thousand
 * lines or so while the script runs on whether to pause it: true stops it
 * there as a breakpoint would (an editor's pause button). The hook then
 * runs all the time, so the script is a little slower.
 */
typedef struct NoxDebugIO {
    bool (*read)(NoxVM *vm, char *line, size_t size, void *data);
    void (*write)(NoxVM *vm, const char *text, void *data);
    void *data;
    bool (*poll)(NoxVM *vm, void *data);
} NoxDebugIO;
bool nox_debug_attach(NoxVM *vm, const NoxDebugIO *io);

/* Pushes the value of a watch expression in function [level] (0: the
 * innermost), as the debugger's print and the conditions of its
 * breakpoints read them: names (a local, else a global), numbers,
 * strings, true, false, nil, `.field`, `[index]`, `#`, `-`, `not`, `+ - * /
 * %`, comparisons, `and` and `or`. Nothing is called, so a hook may use it.
 * False when it cannot be worked out, with the reason pushed instead. */
bool nox_debug_watch(NoxVM *vm, int level, const char *expression);

/* The garbage collector. It runs by itself, a little at a time as the script
   allocates, so the program never stops for a whole collection. A host with
   a rhythm of its own (a game with frames) can take the wheel: stop it and
   call nox_gc_step when there is time to spare. */

/* A full collection, start to finish: frees everything unreachable now. */
void nox_gc_collect(NoxVM *vm);
/* A slice of collection: as much as the script allocating [kilobytes] would
   have paid for (at least one small step). Starts a cycle if none is under
   way. Returns true when this finished a cycle. Works while stopped. */
bool nox_gc_step(NoxVM *vm, int kilobytes);
/* Turn automatic collection off and on again. While stopped the heap only
   grows unless the host calls nox_gc_step or nox_gc_collect. */
void nox_gc_stop(NoxVM *vm);
void nox_gc_start(NoxVM *vm);
/* The bytes of memory the VM's objects use right now. */
size_t nox_gc_bytes(NoxVM *vm);
/* Tuning, both in percent; 0 keeps a setting as it is. [pause] is how large
   the heap may grow, relative to what survived the last cycle, before the
   next cycle starts (200: twice as large). [stepMultiplier] is how fast the
   collector works relative to the allocation (400: four bytes looked at for
   every byte allocated); larger means shorter cycles made of longer steps. */
void nox_gc_tune(NoxVM *vm, int pause, int stepMultiplier);

/* Globals. nox_get_global pushes the value (nil if undefined) and returns its
   type; nox_set_global pops the top value into the global. */
NoxType nox_get_global(NoxVM *vm, const char *name);
void nox_set_global(NoxVM *vm, const char *name);
/* Make the global [name] a constant, as if declared with `def`: a script
   that assigns to it or declares it again does not compile. The host can
   still replace it with nox_set_global. The functions of the libraries are
   constants, so no script can take `print` away from the next one. */
void nox_set_constant(NoxVM *vm, const char *name);
/* Shorthand for nox_push_cfunction + nox_set_global. */
void nox_register(NoxVM *vm, const char *name, NoxCFunction function);

/* Handles keep a value alive and reachable from C until released. */
NoxHandle *nox_ref(NoxVM *vm, int index);
void nox_push_ref(NoxVM *vm, NoxHandle *handle);
void nox_unref(NoxVM *vm, NoxHandle *handle);

#ifdef __cplusplus
}
#endif

#endif
