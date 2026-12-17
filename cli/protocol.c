/* See protocol.h. */

#include "protocol.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
    #include <fcntl.h>
    #include <io.h>
#endif

static void outOfMemory(void) {
    fprintf(stderr, "nox: out of memory\n");
    exit(70);
}

void *grow(void *items, int *capacity, int count, size_t size) {
    if (count < *capacity) {
        return items;
    }
    *capacity = *capacity < 8 ? 8 : *capacity * 2;
    void *grown = realloc(items, (size_t)*capacity * size);
    if (grown == NULL) {
        outOfMemory();
    }
    return grown;
}

char *copyText(const char *text, size_t length) {
    char *copy = (char *)malloc(length + 1);
    if (copy == NULL) {
        outOfMemory();
    }
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

bool samePath(const char *a, const char *b) {
    for (; *a != '\0' && *b != '\0'; a++, b++) {
        char x = *a == '\\' ? '/' : *a;
        char y = *b == '\\' ? '/' : *b;
#ifdef _WIN32
        x = (char)tolower((unsigned char)x);
        y = (char)tolower((unsigned char)y);
#endif
        if (x != y) {
            return false;
        }
    }
    return *a == *b;
}

void openChannel(Channel *channel, NoxVM *vm) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    channel->vm = vm;
    nox_get_module(vm, "json");
    nox_get_field(vm, -1, "decode");
    channel->decode = nox_ref(vm, -1);
    nox_get_field(vm, -2, "encode");
    channel->encode = nox_ref(vm, -1);
    nox_pop(vm, 3);
}

void closeChannel(Channel *channel) {
    nox_unref(channel->vm, channel->decode);
    nox_unref(channel->vm, channel->encode);
}

static bool startsWithNoCase(const char *text, const char *prefix) {
    for (; *prefix != '\0'; text++, prefix++) {
        if (tolower((unsigned char)*text) != tolower((unsigned char)*prefix)) {
            return false;
        }
    }
    return true;
}

char *readMessage(void) {
    long length = -1;
    char line[512];
    for (;;) {
        if (fgets(line, sizeof(line), stdin) == NULL) {
            return NULL;
        }
        if (line[0] == '\r' || line[0] == '\n') {
            if (length >= 0) {
                break;
            }
            continue;
        }
        if (startsWithNoCase(line, "Content-Length:")) {
            length = strtol(line + 15, NULL, 10);
        }
    }
    char *body = (char *)malloc((size_t)length + 1);
    if (body == NULL || fread(body, 1, (size_t)length, stdin) != (size_t)length) {
        free(body);
        return NULL;
    }
    body[length] = '\0';
    return body;
}

bool decodeMessage(const Channel *channel, const char *body) {
    NoxVM *vm = channel->vm;
    nox_push_ref(vm, channel->decode);
    nox_push_string(vm, body);
    if (nox_call(vm, 1) != NOX_OK) {
        nox_pop(vm, 1);  // The error.
        return false;
    }
    if (!nox_is_map(vm, -1)) {
        nox_pop(vm, 1);
        return false;
    }
    return true;
}

char *encodeTop(const Channel *channel) {
    NoxVM *vm = channel->vm;
    if (nox_type(vm, -1) == NOX_TYPE_NIL) {
        nox_pop(vm, 1);
        return copyText("null", 4);
    }
    nox_push_ref(vm, channel->encode);
    nox_push_value(vm, -2);
    char *text = NULL;
    if (nox_call(vm, 1) == NOX_OK) {
        size_t length = 0;
        const char *chars = nox_to_string(vm, -1, &length);
        text = copyText(chars != NULL ? chars : "null", chars != NULL ? length : 4);
        nox_pop(vm, 1);
    } else {
        text = copyText("null", 4);
    }
    nox_pop(vm, 1);
    return text;
}

void sendText(const char *body) {
    fprintf(stdout, "Content-Length: %zu\r\n\r\n%s", strlen(body), body);
    fflush(stdout);
}

char *stringField(NoxVM *vm, int index, const char *key) {
    char *text = NULL;
    if (nox_get_field(vm, index, key) == NOX_TYPE_STRING) {
        size_t length = 0;
        const char *chars = nox_to_string(vm, -1, &length);
        text = copyText(chars, length);
    }
    nox_pop(vm, 1);
    return text;
}

char **stringsField(NoxVM *vm, int index, const char *key, int *count) {
    *count = 0;
    char **strings = NULL;
    if (nox_get_field(vm, index, key) == NOX_TYPE_LIST) {
        int length = (int)nox_len(vm, -1);
        strings = (char **)calloc((size_t)length + 1, sizeof(char *));
        if (strings == NULL) {
            outOfMemory();
        }
        for (int i = 0; i < length; i++) {
            nox_push_number(vm, i);
            nox_get_index(vm, -2);
            size_t size = 0;
            const char *text = nox_stringify(vm, -1, &size);
            strings[(*count)++] = copyText(text, size);
            nox_pop(vm, 2);  // The item and its text.
        }
    }
    nox_pop(vm, 1);
    return strings;
}

void freeStrings(char **strings, int count) {
    for (int i = 0; i < count; i++) {
        free(strings[i]);
    }
    free(strings);
}

int numberField(NoxVM *vm, int index, const char *key) {
    int number = nox_get_field(vm, index, key) == NOX_TYPE_NUMBER ? (int)nox_to_number(vm, -1) : -1;
    nox_pop(vm, 1);
    return number;
}

void setString(NoxVM *vm, const char *key, const char *value) {
    nox_push_string(vm, value);
    nox_set_field(vm, -2, key);
}

void setNumber(NoxVM *vm, const char *key, double value) {
    nox_push_number(vm, value);
    nox_set_field(vm, -2, key);
}
