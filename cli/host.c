#ifndef _WIN32
    // For select under -std=c99.
    #define _DEFAULT_SOURCE
    #define _DARWIN_C_SOURCE
#endif

#include "host.h"

#ifdef _WIN32
    #include <windows.h>
#else
    #include <sys/select.h>
    #include <unistd.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool inputWaiting(int milliseconds) {
#ifdef _WIN32
    // A pipe (an editor's) tells how much waits; a console is waited on.
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD waiting = 0;
    if (PeekNamedPipe(input, NULL, 0, NULL, &waiting, NULL)) {
        if (waiting == 0 && milliseconds > 0) {
            Sleep((DWORD)milliseconds);
            return PeekNamedPipe(input, NULL, 0, NULL, &waiting, NULL) && waiting > 0;
        }
        return waiting > 0;
    }
    return WaitForSingleObject(input, (DWORD)milliseconds) == WAIT_OBJECT_0;
#else
    fd_set set;
    FD_ZERO(&set);
    FD_SET(STDIN_FILENO, &set);
    struct timeval timeout;
    timeout.tv_sec = milliseconds / 1000;
    timeout.tv_usec = (milliseconds % 1000) * 1000;
    return select(STDIN_FILENO + 1, &set, NULL, NULL, &timeout) > 0;
#endif
}

char *tryReadFile(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }

    // Read in pieces and grow: the size of a pipe or a device cannot be
    // asked for in advance.
    size_t capacity = 4096;
    size_t length = 0;
    char *buffer = (char *)malloc(capacity);
    while (buffer != NULL) {
        length += fread(buffer + length, sizeof(char), capacity - length - 1, file);
        if (length < capacity - 1) {
            break;
        }
        capacity *= 2;
        char *grown = (char *)realloc(buffer, capacity);
        if (grown == NULL) {
            free(buffer);
        }
        buffer = grown;
    }
    if (buffer == NULL) {
        fprintf(stderr, "Not enough memory to read file '%s'.\n", path);
        exit(74);  // EX_IOERR
    }
    if (ferror(file)) {
        fprintf(stderr, "Could not read file '%s'.\n", path);
        exit(74);  // EX_IOERR
    }

    buffer[length] = '\0';

    fclose(file);
    return buffer;
}

void folderOf(const char *path, char *out, size_t size) {
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    if (backslash != NULL && (slash == NULL || backslash > slash)) {
        slash = backslash;
    }

    size_t length = slash != NULL ? (size_t)(slash - path + 1) : 0;
    if (length >= size) {
        length = 0;
    }
    memcpy(out, path, length);
    out[length] = '\0';
}

bool modulePath(const char *folder, const char *name, char *out, size_t size) {
    size_t start = strlen(folder);
    // A folder named without its last slash gets one.
    const char *slash = start > 0 && folder[start - 1] != '/' && folder[start - 1] != '\\' ? "/" : "";
    int written = snprintf(out, size, "%s%s%s.nox", folder, slash, name);
    start += strlen(slash);
    if (written < 0 || (size_t)written >= size) {
        return false;
    }
    // The dots of the name are folders; the one of ".nox" is not.
    for (size_t i = start; out[i + 4] != '\0'; i++) {
        if (out[i] == '.') {
            out[i] = '/';
        }
    }
    return true;
}

void scriptName(const char *path, char *name, size_t size) {
    const char *start = path;
    for (const char *c = path; *c != '\0'; c++) {
        if (*c == '/' || *c == '\\') {
            start = c + 1;
        }
    }
    size_t length = strlen(start);
    if (length > 4 && strcmp(start + length - 4, ".nox") == 0) {
        length -= 4;
    }
    if (length == 0 || length >= size) {
        snprintf(name, size, "script");
        return;
    }
    memcpy(name, start, length);
    name[length] = '\0';
}

void openLibraries(NoxVM *vm) {
    nox_open_libs(vm);
    nox_open_io(vm);
    nox_open_os(vm);
}

// Modules are looked up next to the main script (or in the current directory
// for the REPL): `import name;` loads `name.nox` from there, and
// `import folder.name;` loads `folder/name.nox`.
static char moduleDirectory[4096] = "";

void setModuleDirectory(const char *scriptPath) {
    folderOf(scriptPath, moduleDirectory, sizeof(moduleDirectory));
}

const char *moduleFolder(void) {
    return moduleDirectory;
}

bool moduleFile(const char *name, char *out, size_t size) {
    return modulePath(moduleDirectory, name, out, size);
}

bool programFile(const char *module, const char *mainName, const char *mainPath, char *out, size_t size) {
    if (strcmp(module, mainName) == 0) {
        snprintf(out, size, "%s", mainPath);
        return strlen(mainPath) < size;
    }
    return moduleFile(module, out, size);
}

bool loadModule(NoxVM *vm, const char *name) {
    char path[NOX_PATH_MAX];
    char *source = moduleFile(name, path, sizeof(path)) ? tryReadFile(path) : NULL;
    if (source == NULL) {
        return false;
    }

    nox_push_string(vm, source);
    free(source);
    return true;
}

// What the command ends with after the script [source] has run: the
// script's own answer if it returned a number from its top level (`return
// 3;`), otherwise 0, or the code of the kind of failure.
bool loadTyped(NoxVM *vm, const char *name, const char *text, bool *echo, bool *trying) {
    static const char *const READINGS[] = {"return %s\n;", "%s\n;", "%s"};
    enum { READINGS_COUNT = sizeof(READINGS) / sizeof(READINGS[0]) };
    size_t size = strlen(text) + sizeof("return \n;");
    char *source = (char *)malloc(size);
    if (source == NULL) {
        fprintf(stderr, "Not enough memory to read the input.\n");
        exit(74);  // EX_IOERR
    }

    bool loaded = false;
    for (int i = 0; i < READINGS_COUNT && !loaded; i++) {
        snprintf(source, size, READINGS[i], text);
        *echo = i == 0;
        *trying = i < READINGS_COUNT - 1;
        loaded = nox_load(vm, name, source) == NOX_OK;
    }
    *trying = false;
    free(source);
    return loaded;
}

int runSource(NoxVM *vm, const char *name, const char *source) {
    NoxResult result = nox_load(vm, name, source);
    if (result == NOX_OK) {
        result = nox_call(vm, 0);
    }
    switch (result) {
        case NOX_SYNTAX_ERROR:
            return 65;  // EX_DATAERR
        case NOX_RUNTIME_ERROR:
            return 70;  // EX_SOFTWARE
        default:
            break;
    }
    int code = 0;
    if (nox_is_number(vm, -1)) {
        double number = nox_to_number(vm, -1);
        code = number >= 0 && number <= 255 ? (int)number : 1;
    }
    nox_pop(vm, 1);
    return code;
}

// Puts what follows the script on the command line into os.args.
void setArguments(NoxVM *vm, int count, const char *arguments[]) {
    nox_get_module(vm, "os");
    nox_get_field(vm, -1, "args");
    for (int i = 0; i < count; i++) {
        nox_push_string(vm, arguments[i]);
        nox_append(vm, -2);
    }
    nox_pop(vm, 2);
}
