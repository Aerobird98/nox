#include "vm.h"

static char *readFile(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "Could not open file '%s'.\n", path);
        exit(74);  // EX_IOERR
    }

    fseek(file, 0L, SEEK_END);
    size_t fileSize = ftell(file);
    rewind(file);

    char *buffer = (char *)malloc(fileSize + 1);
    if (buffer == NULL) {
        fprintf(stderr, "Not enough memory to read file '%s'.\n", path);
        exit(74);  // EX_IOERR
    }

    size_t bytesRead = fread(buffer, sizeof(char), fileSize, file);
    if (bytesRead < fileSize) {
        fprintf(stderr, "Could not read file '%s'.\n", path);
        exit(74);  // EX_IOERR
    }

    buffer[bytesRead] = '\0';

    fclose(file);
    return buffer;
}

static EvalResult runFile(VM *vm, const char *path) {
    char *source = readFile(path);
    if (source == NULL) {
        fprintf(stderr, "Could not find file '%s'.\n", path);
        exit(66);  // EX_NOINPUT
    }

    EvalResult result = eval(vm, "script", source);
    free(source);

    return result;
}

static EvalResult repl(VM *vm) {
    char line[1024];

    for (;;) {
        printf("x> ");

        if (!fgets(line, sizeof(line), stdin)) {
            printf("\n");
            break;
        }

        eval(vm, "repl", line);
    }

    return EVAL_OK;
}

static Value printNative(VM *vm, int argCount, Value *args) {
    if (argCount != 1) {
        return NIL_VAL;
    }

    printf("%s\n", stringifyValue(vm, args[0])->chars);
    return OBJ_VAL(stringifyValue(vm, args[0]));
}

static Value readNative(VM *vm, int argCount, Value *args) {
    char buffer[1024];
    if (!fgets(buffer, sizeof(buffer), stdin)) {
        printf("\n");
    }
    return OBJ_VAL(copyString(vm, buffer, (int)strlen(buffer) - 1));
}

int main(int argc, const char *argv[]) {
    EvalResult result = EVAL_OK;

    VM vm;
    initVM(&vm);

    defineNative(&vm, "print", printNative);
    defineNative(&vm, "read", readNative);

    if (argc == 1) {
        printf("%s 0.10.0 Copyright (c) 2020-2022 Aerobird98\n", argv[0]);
        result = repl(&vm);
    }

    if (argc == 2) {
        result = runFile(&vm, argv[1]);
    }

    freeVM(&vm);

    if (argc > 2) {
        fprintf(stderr, "%s\n", "Too many arguments.");
        return 64;  // EX_USAGE
    }

    if (result == EVAL_OK) {
        return 0;  // EX_OK
    }

    if (result == EVAL_SYNTAX_ERROR) {
        return 65;  // EX_DATAERR
    }

    if (result == EVAL_RUNTIME_ERROR) {
        return 70;  // EX_SOFTWARE
    }

    return 0;  // EX_OK
}
