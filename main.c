#include "vm.h"

static char *readFile(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "Could not open file '%s'.\n", path);
        exit(74);
    }

    fseek(file, 0L, SEEK_END);
    size_t fileSize = ftell(file);
    rewind(file);

    char *buffer = (char *)malloc(fileSize + 1);
    if (buffer == NULL) {
        fprintf(stderr, "Not enough memory to read '%s'.\n", path);
        exit(74);
    }

    size_t bytesRead = fread(buffer, sizeof(char), fileSize, file);
    if (bytesRead < fileSize) {
        fprintf(stderr, "Could not read file '%s'.\n", path);
        exit(74);
    }

    buffer[bytesRead] = '\0';

    fclose(file);
    return buffer;
}

static void runFile(VM *vm, const char *path) {
    char *source = readFile(path);
    EvalResult result = eval(vm, "script", source);
    free(source);

    if (result == EVAL_SYNTAX_ERROR)
        exit(65);
    if (result == EVAL_RUNTIME_ERROR)
        exit(70);
}

static void repl(VM *vm) {
    char line[1024];

    for (;;) {
        printf("x> ");

        if (!fgets(line, sizeof(line), stdin)) {
            printf("\n");
            break;
        }

        eval(vm, "repl", line);
    }
}

static Value printNative(int argCount, Value *args) {
    printValue(args[0]);
    printf("\n");
    return NIL_VAL;
}

int main(int argc, const char *argv[]) {
    VM vm;
    initVM(&vm);

    defineNative(&vm, "print", printNative, 1);

    if (argc == 1) {
        printf("%s 0.7.0 Copyright (c) 2020-2021 Aerobird98\n", argv[0]);
        repl(&vm);
    } else if (argc == 2) {
        runFile(&vm, argv[1]);
    } else {
        fprintf(stderr, "%s\n", "Too many arguments.");
        exit(64);
    }

    freeVM(&vm);

    return 0;
}
