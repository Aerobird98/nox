// A fuzz target for the whole pipeline: the input is compiled and run as a
// script in a fresh VM, with the limits an application would set for code it
// does not trust. Nothing a script contains may crash the host, leak, or run
// forever, so any sanitizer report or timeout here is a bug in Nox.
//
// With libFuzzer (see `make fuzz`):
//     clang -fsanitize=fuzzer,address,undefined ... fuzz/fuzz.c libnox.a
// Without it, define NOX_FUZZ_STANDALONE for a main() that runs the files it
// is given, or mutates them on its own:
//     fuzz-nox FILE...                  run each file once
//     fuzz-nox -n COUNT [-s SEED] FILE...   run COUNT mutations of the files
// The standalone program writes each input to fuzz-last.nox before running
// it, so the one that crashed is there afterwards.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nox.h"

#ifdef __cplusplus
extern "C" {
#endif
int LLVMFuzzerInitialize(int *argc, char ***argv);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
#ifdef __cplusplus
}
#endif

static void discardOutput(NoxVM *vm, const char *text) {
    (void)vm;
    (void)text;
}

static void discardError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    (void)vm;
    (void)type;
    (void)chunk;
    (void)line;
    (void)message;
}

// Looks at the function and its first variable, as a debugger would.
static void lookAround(NoxVM *vm, int event, int line) {
    NoxFrame frame;
    (void)event;
    (void)line;
    if (nox_get_frame(vm, 0, &frame) && nox_get_local(vm, 0, 0) != NULL) {
        nox_pop(vm, 1);
    }
}

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc;
    (void)argv;
    // read() must not wait for a keyboard.
    if (freopen("/dev/null", "r", stdin) == NULL) {
        fclose(stdin);
    }
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    // The API takes a C string: the script ends at its first zero byte.
    char *source = (char *)malloc(size + 1);
    if (source == NULL) return 0;
    memcpy(source, data, size);
    source[size] = '\0';

    NoxConfig config;
    nox_init_config(&config);
    config.write = discardOutput;
    config.error = discardError;
    // Small limits: a loop that makes an ever longer string copies it on
    // every turn, and with room for long ones a single input ran past the
    // fuzzer's own timeout under the sanitizers.
    config.maxHeap = 8 * 1024 * 1024;

    NoxVM *vm = nox_new(&config);
    if (vm != NULL) {
        nox_open_libs(vm);
        nox_set_step_limit(vm, 20000);
        // Half of the scripts are compiled for debugging and report
        // everything to a hook.
        if (size % 2 == 1) {
            nox_set_debug(vm, true);
            nox_set_hook(vm, lookAround, NOX_HOOK_CALL | NOX_HOOK_RETURN | NOX_HOOK_LINE);
        }
        nox_eval(vm, "fuzz", source);
        nox_free(vm);
    }

    free(source);
    return 0;
}

#ifdef NOX_FUZZ_STANDALONE

typedef struct {
    char *data;
    size_t size;
} Input;

static uint64_t randomState = 0x9e3779b97f4a7c15ULL;

static uint32_t randomNext(void) {
    randomState ^= randomState << 13;
    randomState ^= randomState >> 7;
    randomState ^= randomState << 17;
    return (uint32_t)(randomState >> 16);
}

static size_t randomBelow(size_t n) {
    return n == 0 ? 0 : (size_t)(randomNext() % n);
}

// Pieces of the language to drop into a script: a random byte almost always
// ends at the lexer, a token gets as far as the compiler and the VM.
static const char *const pieces[] = {
    "and", "break", "class", "continue", "def", "else", "false", "for", "fun", "if", "import", "in",
    "is", "match", "nil", "not", "or", "return", "true", "try", "defer", "defer {", "var", "yield", "self", "init",
    "(", ")", "{", "}", "[", "]", ",", ";", ".", "..", "->", ":", "=", "==", "!=", "<", "<=", ">",
    ">=", "+", "-", "*", "/", "%", "\\", "**", "#", "~", "&", "|", "^", "<<", ">>", "+=", "..=",
    "\"", "\"%(", ")\"", "\\x", "\\u{", "0", "1", "-1", "0x7fffffff", "1e308", "1e-320", "0.5",
    "9007199254740993", "math.nan", "math.inf", "print", "error", "range", "type", "str", "num",
    "assert", "fiber", "done", "math", "string", "list", "map", "gc", "gc.collect()", "gc.step(1)", "time", "time.clock()", "utf8", "utf8.len(", "utf8.sub(", "utf8.chars(", "utf8.char(", "json", "json.encode(", "json.decode(", "\"[1, {\\\"a\\\": null}]\"", "time.format(\"%Y\", 0)",
    "list.sort", "list.push", "list.pop", "list.insert", "list.remove", "list.concat", "list.copy",
    "map.keys", "map.values", "map.remove", "map.copy", "string.rep", "string.split", "string.join",
    "string.replace", "string.find", "string.char", "string.byte", "string.format", "[=]", "[]",
    "[:]", "[0]", "[-1]", "fun() { }", "fun(a) { return a; }", "fiber(fun() { yield 1; })",
    "try { ", " } else e { ", "class A { var x; fun init(self) { } } ", "for i in range(3) { ",
    " x ", " a ", " e ", " i ", "\n",
};

static size_t pieceCount(void) {
    return sizeof(pieces) / sizeof(pieces[0]);
}

static void splice(Input *input, size_t at, size_t removed, const char *text, size_t length) {
    size_t tail = input->size - at - removed;
    char *data = (char *)malloc(at + length + tail + 1);
    if (data == NULL) exit(2);
    memcpy(data, input->data, at);
    memcpy(data + at, text, length);
    memcpy(data + at + length, input->data + at + removed, tail);
    free(input->data);
    input->data = data;
    input->size = at + length + tail;
}

static void mutate(Input *input, const Input *corpus, int corpusCount) {
    int rounds = 1 + (int)randomBelow(4);
    for (int i = 0; i < rounds; i++) {
        size_t at = randomBelow(input->size + 1);
        size_t rest = input->size - at;
        switch (randomBelow(6)) {
            case 0: {  // Remove a stretch.
                splice(input, at, randomBelow(rest < 24 ? rest + 1 : 24), "", 0);
                break;
            }
            case 1:
            case 2: {  // Insert a piece of the language.
                const char *piece = pieces[randomBelow(pieceCount())];
                splice(input, at, 0, piece, strlen(piece));
                break;
            }
            case 3: {  // Replace a stretch with a piece.
                const char *piece = pieces[randomBelow(pieceCount())];
                splice(input, at, randomBelow(rest < 8 ? rest + 1 : 8), piece, strlen(piece));
                break;
            }
            case 4: {  // Insert a stretch of another script.
                const Input *other = &corpus[randomBelow((size_t)corpusCount)];
                size_t from = randomBelow(other->size + 1);
                size_t length = randomBelow(other->size - from < 80 ? other->size - from + 1 : 80);
                char *copy = (char *)malloc(length + 1);
                if (copy == NULL) exit(2);
                memcpy(copy, other->data + from, length);
                splice(input, at, 0, copy, length);
                free(copy);
                break;
            }
            default: {  // Change one byte.
                if (input->size > 0) {
                    input->data[randomBelow(input->size)] = (char)randomNext();
                }
                break;
            }
        }
        if (input->size > 16 * 1024) break;
    }
}

static bool readInput(const char *path, Input *input) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    size_t capacity = 4096;
    input->data = (char *)malloc(capacity);
    input->size = 0;
    if (input->data == NULL) exit(2);
    for (;;) {
        size_t count = fread(input->data + input->size, 1, capacity - input->size, file);
        input->size += count;
        if (count == 0) break;
        if (input->size == capacity) {
            capacity *= 2;
            input->data = (char *)realloc(input->data, capacity);
            if (input->data == NULL) exit(2);
        }
    }
    fclose(file);
    return true;
}

static void run(const Input *input) {
    FILE *last = fopen("fuzz-last.nox", "wb");
    if (last != NULL) {
        fwrite(input->data, 1, input->size, last);
        fclose(last);
    }
    LLVMFuzzerTestOneInput((const uint8_t *)input->data, input->size);
}

int main(int argc, char **argv) {
    long count = 0;
    int first = 1;
    while (first + 1 < argc && argv[first][0] == '-') {
        if (strcmp(argv[first], "-n") == 0) {
            count = strtol(argv[first + 1], NULL, 10);
        } else if (strcmp(argv[first], "-s") == 0) {
            randomState ^= (uint64_t)strtol(argv[first + 1], NULL, 10) * 0x2545f4914f6cdd1dULL;
        } else {
            break;
        }
        first += 2;
    }
    if (first >= argc) {
        fprintf(stderr, "Usage: %s [-n COUNT] [-s SEED] FILE...\n", argv[0]);
        return 64;
    }

    LLVMFuzzerInitialize(&argc, &argv);

    int corpusCount = 0;
    Input *corpus = (Input *)malloc(sizeof(Input) * (size_t)(argc - first));
    if (corpus == NULL) return 2;
    for (int i = first; i < argc; i++) {
        if (readInput(argv[i], &corpus[corpusCount])) corpusCount++;
    }
    if (corpusCount == 0) {
        fprintf(stderr, "No input could be read.\n");
        return 66;
    }

    if (count == 0) {
        for (int i = 0; i < corpusCount; i++) run(&corpus[i]);
    }
    for (long i = 0; i < count; i++) {
        const Input *seed = &corpus[randomBelow((size_t)corpusCount)];
        Input input;
        input.size = seed->size;
        input.data = (char *)malloc(seed->size + 1);
        if (input.data == NULL) return 2;
        memcpy(input.data, seed->data, seed->size);
        mutate(&input, corpus, corpusCount);
        run(&input);
        free(input.data);
    }

    for (int i = 0; i < corpusCount; i++) free(corpus[i].data);
    free(corpus);
    remove("fuzz-last.nox");
    printf("Fuzz: %ld mutations of %d scripts ran clean\n", count, corpusCount);
    return 0;
}

#endif
