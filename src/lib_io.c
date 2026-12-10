/* The io module: whole files, read and written by name. Not one of the
   libraries nox_open_libs opens: a host gives its scripts the file system
   by calling nox_open_io. Written on the public API, like a module an
   application adds, except for reading: the public API has no way to
   build a long string piece by piece that minds the memory limits, so
   read() fills a buffer of the VM's own and hands it over as the string. */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
    #define _POSIX_C_SOURCE 200112L  // For strerror_r, under -std=c99.
#endif

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "nox.h"
#include "lib.h"

// The path in argument [arg], or NULL with an error reported.
static const char *checkPath(NoxVM *vm, int arg) {
    size_t length = 0;
    const char *path = nox_check_string(vm, arg, &length);
    if (path == NULL) {
        return NULL;
    }
    if (strlen(path) != length) {
        nox_error_kind(vm, "value", "A path cannot contain a zero byte");
        return NULL;
    }
    return path;
}

// The message for [error], written into [buffer] if it needs to be. Not
// with strerror(): it may keep the message in one buffer for all threads.
static const char *errorMessage(int error, char *buffer, size_t size) {
    if (error == 0) {
        return "unknown error";
    }
#if defined(_WIN32)
    return strerror_s(buffer, size, error) == 0 ? buffer : "unknown error";
#elif defined(_GNU_SOURCE) && (defined(__GLIBC__) || defined(__ANDROID__))
    return strerror_r(error, buffer, size);  // The GNU one, which returns the message.
#else
    return strerror_r(error, buffer, size) == 0 ? buffer : "unknown error";
#endif
}

static int ioError(NoxVM *vm, const char *what, const char *path) {
    char buffer[256];
    const char *message = errorMessage(errno, buffer, sizeof(buffer));
    return nox_error_kind(vm, "io", "Cannot %s '%s': %s", what, path, message);
}

// Pushes everything in the file at [path] as a string. False, with an
// error reported, if that cannot be done.
static bool pushContents(NoxVM *vm, const char *path) {
    errno = 0;
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        ioError(vm, "open", path);
        return false;
    }

    // Not by asking for the size first: a pipe or a device has none.
    size_t capacity = 0;
    size_t length = 0;
    char *chars = NULL;
    for (;;) {
        if (length + 1 >= capacity) {
            size_t grown = capacity == 0 ? 4096 : capacity * 2;
            if (grown > (size_t)NOX_MAX_STRING + 1) {
                grown = (size_t)NOX_MAX_STRING + 1;
            }
            if (grown == capacity) {
                FREE_ARRAY(vm, char, chars, capacity);
                fclose(file);
                nox_error_kind(vm, "overflow", "File too large for a string: '%s'", path);
                return false;
            }
            if (!noxLibRoom(vm, grown)) {
                FREE_ARRAY(vm, char, chars, capacity);
                fclose(file);
                return false;
            }
            chars = GROW_ARRAY(vm, char, chars, capacity, grown);
            capacity = grown;
        }
        size_t count = fread(chars + length, 1, capacity - 1 - length, file);
        length += count;
        // A short read is the end of the file or an error: nothing more.
        if (feof(file) || ferror(file)) {
            break;
        }
    }

    bool failed = ferror(file) != 0;
    if (failed) {
        ioError(vm, "read", path);
    }
    fclose(file);
    if (failed) {
        FREE_ARRAY(vm, char, chars, capacity);
        return false;
    }

    chars = GROW_ARRAY(vm, char, chars, capacity, length + 1);
    chars[length] = '\0';
    noxLibPushValue(vm, OBJ_VAL(noxTakeString(vm, chars, (int)length)));
    return true;
}

// read(path) is the whole file as a string, byte for byte.
static int ioRead(NoxVM *vm, int argc) {
    (void)argc;
    const char *path = checkPath(vm, 1);
    return path != NULL && pushContents(vm, path) ? 1 : 0;
}

// lines(path) is the file as a list of its lines, without the line ends
// (of either kind). A last line that does not end is a line too.
static int ioLines(NoxVM *vm, int argc) {
    (void)argc;
    const char *path = checkPath(vm, 1);
    if (path == NULL || !pushContents(vm, path)) {
        return 0;
    }
    size_t length = 0;
    const char *chars = nox_to_string(vm, -1, &length);
    nox_new_list(vm);
    size_t start = 0;
    for (size_t i = 0; i <= length; i++) {
        if (i < length && chars[i] != '\n') {
            continue;
        }
        if (i == length && start == length) {
            break;  // Nothing after the last line end.
        }
        size_t end = i > start && chars[i - 1] == '\r' ? i - 1 : i;
        nox_push_lstring(vm, chars + start, end - start);
        if (!nox_append(vm, -2)) {
            return nox_error_kind(vm, "memory", "Out of memory");
        }
        start = i + 1;
    }
    return 1;
}

static int writeFile(NoxVM *vm, const char *mode) {
    const char *path = checkPath(vm, 1);
    size_t length = 0;
    const char *text = nox_check_string(vm, 2, &length);
    if (path == NULL || text == NULL) {
        return 0;
    }
    errno = 0;
    FILE *file = fopen(path, mode);
    if (file == NULL) {
        return ioError(vm, "open", path);
    }
    // The error of the first call that failed: a close that works may
    // still change errno.
    bool failed = fwrite(text, 1, length, file) != length;
    int error = failed ? errno : 0;
    if (fclose(file) != 0 && !failed) {
        failed = true;
        error = errno;
    }
    if (failed) {
        errno = error;
        return ioError(vm, "write", path);
    }
    return 0;
}

// write(path, text) makes the file hold exactly [text], whether it was
// there or not.
static int ioWrite(NoxVM *vm, int argc) {
    (void)argc;
    return writeFile(vm, "wb");
}

// append(path, text) adds [text] to the end of the file, making it if it
// is not there.
static int ioAppend(NoxVM *vm, int argc) {
    (void)argc;
    return writeFile(vm, "ab");
}

// exists(path): whether there is a file there that can be read.
static int ioExists(NoxVM *vm, int argc) {
    (void)argc;
    const char *path = checkPath(vm, 1);
    if (path == NULL) {
        return 0;
    }
    FILE *file = fopen(path, "rb");
    if (file != NULL) {
        fclose(file);
    }
    nox_push_bool(vm, file != NULL);
    return 1;
}

static int ioRemove(NoxVM *vm, int argc) {
    (void)argc;
    const char *path = checkPath(vm, 1);
    if (path == NULL) {
        return 0;
    }
    errno = 0;
    return remove(path) != 0 ? ioError(vm, "remove", path) : 0;
}

// rename(from, to) gives a file another name, which can be in another
// folder. Whether it may take the place of a file that is there already
// depends on the system.
static int ioRename(NoxVM *vm, int argc) {
    (void)argc;
    const char *from = checkPath(vm, 1);
    const char *to = checkPath(vm, 2);
    if (from == NULL || to == NULL) {
        return 0;
    }
    errno = 0;
    return rename(from, to) != 0 ? ioError(vm, "rename", from) : 0;
}

static const NoxFunction ioFunctions[] = {
    {"read", ioRead, 1, 1},     {"lines", ioLines, 1, 1},   {"write", ioWrite, 2, 2},   {"append", ioAppend, 2, 2},
    {"exists", ioExists, 1, 1}, {"remove", ioRemove, 1, 1}, {"rename", ioRename, 2, 2}, {NULL, NULL, 0, 0},
};

void nox_open_io(NoxVM *vm) {
    nox_new_library(vm, "io", ioFunctions);
    nox_register_module(vm, "io");
}
