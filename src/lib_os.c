/* The os module: what a script may ask of the system it runs on. Not one
   of the libraries nox_open_libs opens: a host lets its scripts run
   commands by calling nox_open_os. Written on the public API alone, like
   a module an application adds. */

#include <stdlib.h>
#include <string.h>

#if defined(__unix__) || defined(__APPLE__)
    #include <sys/wait.h>
#endif

#include "nox.h"

// A string argument that C can take: one without a zero byte in it.
static const char *checkText(NoxVM *vm, int arg) {
    size_t length = 0;
    const char *text = nox_check_string(vm, arg, &length);
    if (text != NULL && strlen(text) != length) {
        nox_error_kind(vm, "value", "Argument %d cannot contain a zero byte", arg);
        return NULL;
    }
    return text;
}

// getenv(name) is the value of an environment variable, or nil.
static int osGetenv(NoxVM *vm, int argc) {
    (void)argc;
    const char *name = checkText(vm, 1);
    if (name == NULL) {
        return 0;
    }
    const char *value = getenv(name);
    if (value == NULL) {
        return 0;
    }
    nox_push_string(vm, value);
    return 1;
}

// execute(command) has the system's command interpreter run [command] and
// waits for it; the result is its exit code, 0 for success by custom.
static int osExecute(NoxVM *vm, int argc) {
    (void)argc;
    const char *command = checkText(vm, 1);
    if (command == NULL) {
        return 0;
    }
    // Not asked first with system(NULL): some C libraries (Android's)
    // refuse a null argument at compile time. Without a command
    // interpreter the call itself fails.
    int status = system(command);
    if (status == -1) {
        return nox_error_kind(vm, "io", "Cannot run the command");
    }
#if defined(__unix__) || defined(__APPLE__)
    // The status holds more than the code; a command that a signal ended
    // has none, and gets the shell's number for it.
    if (WIFEXITED(status)) {
        status = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        status = 128 + WTERMSIG(status);
    }
#endif
    nox_push_number(vm, status);
    return 1;
}

static const NoxFunction osFunctions[] = {
    {"getenv", osGetenv, 1, 1}, {"execute", osExecute, 1, 1}, {NULL, NULL, 0, 0},
};

void nox_open_os(NoxVM *vm) {
    nox_new_library(vm, "os", osFunctions);
#if defined(_WIN32)
    nox_push_string(vm, "windows");
#elif defined(__APPLE__)
    nox_push_string(vm, "macos");
#elif defined(__linux__)
    nox_push_string(vm, "linux");
#elif defined(__unix__)
    nox_push_string(vm, "unix");
#else
    nox_push_string(vm, "unknown");
#endif
    nox_set_field(vm, -2, "name");
    nox_new_list(vm);  // For the host to fill: the module is closed, the list is not.
    nox_set_field(vm, -2, "args");
    nox_register_module(vm, "os");
}
