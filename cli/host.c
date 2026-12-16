#include "host.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
