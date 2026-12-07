/*
 * nox.h - the public C API of the Nox scripting language.
 *
 * This is the only header an embedding application needs. Everything under
 * src/ is internal and may change between versions.
 */
#ifndef nox_h
#define nox_h

#ifdef __cplusplus
extern "C" {
#endif

#define NOX_VERSION_MAJOR  0
#define NOX_VERSION_MINOR  10
#define NOX_VERSION_PATCH  0
#define NOX_VERSION_STRING "0.10.0"

/* An independent Nox virtual machine. Several can live in one process. */
typedef struct NoxVM NoxVM;

/* The outcome of running a piece of source code. */
typedef enum NoxResult {
    NOX_OK,
    NOX_SYNTAX_ERROR,
    NOX_RUNTIME_ERROR
} NoxResult;

/* Create a new VM. Returns NULL if memory could not be allocated. */
NoxVM *nox_new(void);

/* Destroy a VM and free every object it owns. */
void nox_free(NoxVM *vm);

/*
 * Compile and run [source] in [vm]. [name] identifies the chunk in error
 * messages (for example the file name, or "repl"). Globals persist between
 * calls on the same VM.
 */
NoxResult nox_eval(NoxVM *vm, const char *name, const char *source);

/* Define the base library globals: print(value) and read(). */
void nox_open_base(NoxVM *vm);

#ifdef __cplusplus
}
#endif

#endif
