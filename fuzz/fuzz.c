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
//     fuzz-nox -n COUNT [-s SEED] [-d DICT] FILE...
//                                       run COUNT mutations of the files,
//                                       with the pieces of the dictionary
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

static void ignoreSymbol(NoxVM *vm, const NoxSymbol *symbol, int index, void *data) {
    (void)vm, (void)symbol, (void)index, (void)data;
}

// Every pair of brackets is an opening and its own closing one, in order.
static void checkBracket(NoxVM *vm, int open, int close, void *data) {
    const char *source = (const char *)data;
    (void)vm;
    if (open < 0 || close <= open) abort();
    char a = source[open], b = source[close];
    if (!((a == '{' && b == '}') || (a == '[' && b == ']') || (a == '(' && b == ')'))) abort();
}

// The formatter keeps the tokens (it refuses only what is no tokens) and
// leaves what it wrote as it is.
static void checkFormat(NoxVM *vm, const char *source) {
    bool formatted = nox_format(vm, source);
    const char *text = nox_to_string(vm, -1, NULL);
    if (!formatted) {
        if (text == NULL || strstr(text, "a bug in it") != NULL) abort();
    } else {
        if (!nox_format(vm, text) || strcmp(nox_to_string(vm, -1, NULL), text) != 0) abort();
        nox_pop(vm, 1);
    }
    nox_pop(vm, 1);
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
        checkFormat(vm, source);
        nox_outline(vm, source, ignoreSymbol, NULL);
        nox_brackets(vm, source, checkBracket, (void *)source);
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

// Pieces of the language to drop into a script, read from a libFuzzer
// dictionary (fuzz/nox.dict) so that both fuzzers use the same ones.
static char **pieces = NULL;
static size_t pieceTotal = 0;

static size_t pieceCount(void) {
    return pieceTotal;
}

static int hexDigit(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Reads the "..." entries of a dictionary, one per line, with the \\, \"
// and \xNN escapes libFuzzer knows. Lines starting with # are comments, and
// a name before the quote (name="...") is allowed and ignored.
static bool readDictionary(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    char line[1024];
    size_t capacity = 0;
    while (fgets(line, sizeof(line), file) != NULL) {
        const char *at = line;
        while (*at == ' ' || *at == '\t') at++;
        if (*at == '#' || *at == '\n' || *at == '\0') continue;
        at = strchr(at, '"');
        if (at == NULL) continue;
        at++;
        char *piece = (char *)malloc(strlen(at) + 1);
        if (piece == NULL) exit(2);
        size_t length = 0;
        while (*at != '"' && *at != '\0') {
            if (*at == '\\' && at[1] == 'x' && hexDigit(at[2]) >= 0 && hexDigit(at[3]) >= 0) {
                piece[length++] = (char)(hexDigit(at[2]) * 16 + hexDigit(at[3]));
                at += 4;
            } else if (*at == '\\' && at[1] != '\0') {
                piece[length++] = at[1];
                at += 2;
            } else {
                piece[length++] = *at++;
            }
        }
        piece[length] = '\0';
        if (pieceTotal == capacity) {
            capacity = capacity == 0 ? 256 : capacity * 2;
            pieces = (char **)realloc(pieces, sizeof(char *) * capacity);
            if (pieces == NULL) exit(2);
        }
        pieces[pieceTotal++] = piece;
    }
    fclose(file);
    return pieceTotal > 0;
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
                if (pieceCount() == 0) break;
                const char *piece = pieces[randomBelow(pieceCount())];
                splice(input, at, 0, piece, strlen(piece));
                break;
            }
            case 3: {  // Replace a stretch with a piece.
                if (pieceCount() == 0) break;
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
        } else if (strcmp(argv[first], "-d") == 0) {
            if (!readDictionary(argv[first + 1])) {
                fprintf(stderr, "Cannot read the dictionary %s.\n", argv[first + 1]);
                return 66;
            }
        } else if (strcmp(argv[first], "-s") == 0) {
            randomState ^= (uint64_t)strtol(argv[first + 1], NULL, 10) * 0x2545f4914f6cdd1dULL;
        } else {
            break;
        }
        first += 2;
    }
    if (first >= argc) {
        fprintf(stderr, "Usage: %s [-n COUNT] [-s SEED] [-d DICT] FILE...\n", argv[0]);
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
    for (size_t i = 0; i < pieceTotal; i++) free(pieces[i]);
    free(pieces);
    remove("fuzz-last.nox");
    printf("Fuzz: %ld mutations of %d scripts ran clean\n", count, corpusCount);
    return 0;
}

#endif
