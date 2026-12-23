#include "debug.h"

// Where a listing goes: to the standard output, or into a buffer when there
// is one (the unit tests read it there). [used] never passes [size] - 1.
typedef struct {
    VM *vm;
    char *buffer;
    size_t size;
    size_t used;
} Listing;

static void emit(Listing *out, const char *format, ...) {
    char text[512];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);

    if (out->buffer == NULL) {
        fputs(text, stdout);
        return;
    }
    size_t length = strlen(text);
    if (length > out->size - 1 - out->used) {
        length = out->size - 1 - out->used;
    }
    memcpy(out->buffer + out->used, text, length);
    out->used += length;
    out->buffer[out->used] = '\0';
}

static int simpleInstruction(Listing *out, const char *identifier, int offset) {
    emit(out, "%-16s\n", identifier);
    return offset + 1;
}

static int byteInstruction(Listing *out, const char *identifier, Chunk *chunk, int offset) {
    uint8_t slot = chunk->code.values[offset + 1];
    emit(out, "%-16s %4d\n", identifier, slot);
    return offset + 2;
}

// An instruction on a local variable's slot, shown with the variable's name.
static int localInstruction(Listing *out, const char *identifier, Chunk *chunk, int offset) {
    uint8_t slot = chunk->code.values[offset + 1];
    ObjString *name = noxLocalName(chunk, slot, offset);
    if (name != NULL) {
        emit(out, "%-16s %4d '%s'\n", identifier, slot, name->chars);
    } else {
        emit(out, "%-16s %4d\n", identifier, slot);
    }
    return offset + 2;
}

static int upvalueInstruction(Listing *out, const char *identifier, Chunk *chunk, int offset) {
    uint8_t index = chunk->code.values[offset + 1];
    ObjString *name = noxUpvalueName(chunk, index);
    if (name != NULL) {
        emit(out, "%-16s %4d '%s'\n", identifier, index, name->chars);
    } else {
        emit(out, "%-16s %4d\n", identifier, index);
    }
    return offset + 2;
}

static int constantInstruction(Listing *out, const char *identifier, Chunk *chunk, int offset) {
    uint16_t constant = (uint16_t)((chunk->code.values[offset + 1] << 8) | chunk->code.values[offset + 2]);
    emit(out, "%-16s %5d '%s'\n", identifier, constant, noxCString(out->vm, noxStringifyValue(out->vm, chunk->constants.values[constant])));
    return offset + 3;
}

static int globalInstruction(Listing *out, const char *identifier, Chunk *chunk, int offset) {
    uint16_t slot = (uint16_t)((chunk->code.values[offset + 1] << 8) | chunk->code.values[offset + 2]);
    emit(out, "%-16s %5d '%s'\n", identifier, slot, AS_STRING(out->vm->globalNames.values[slot])->chars);
    return offset + 3;
}

static int jumpInstruction(Listing *out, const char *identifier, int sign, Chunk *chunk, int offset) {
    uint16_t jump = (uint16_t)(chunk->code.values[offset + 1] << 8);
    jump |= chunk->code.values[offset + 2];
    emit(out, "%-16s %4d -> %d\n", identifier, offset, offset + 3 + sign * jump);
    return offset + 3;
}

static int closureInstruction(Listing *out, const char *identifier, Chunk *chunk, int offset) {
    offset++;
    uint16_t constant = (uint16_t)((chunk->code.values[offset] << 8) | chunk->code.values[offset + 1]);
    offset += 2;
    emit(out, "%-16s %5d '%s'\n", identifier, constant, noxCString(out->vm, noxStringifyValue(out->vm, chunk->constants.values[constant])));

    ObjFunction *function = AS_FUNCTION(chunk->constants.values[constant]);

    for (int j = 0; j < function->upvalueCount; j++) {
        int isLocal = chunk->code.values[offset++];
        int index = chunk->code.values[offset++];
        emit(out, "%04d    | %-16s %4d %s\n", offset - 2, "", index, isLocal ? "local" : "upvalue");
    }

    return offset;
}

static int disassembleInstruction(Listing *out, Chunk *chunk, int offset) {
    emit(out, "%04d ", offset);
    int line = noxChunkLine(chunk, offset);
    if (offset > 0 && line == noxChunkLine(chunk, offset - 1)) {
        emit(out, "   | ");
    } else {
        emit(out, "%4d ", line);
    }

    uint8_t instruction = chunk->code.values[offset];
    switch (instruction) {
        case OP_CONSTANT: {
            return constantInstruction(out, "OP_CONSTANT", chunk, offset);
        }
        case OP_NIL: {
            return simpleInstruction(out, "OP_NIL", offset);
        }
        case OP_TRUE: {
            return simpleInstruction(out, "OP_TRUE", offset);
        }
        case OP_FALSE: {
            return simpleInstruction(out, "OP_FALSE", offset);
        }
        case OP_POP: {
            return simpleInstruction(out, "OP_POP", offset);
        }
        case OP_GET_LOCAL: {
            return localInstruction(out, "OP_GET_LOCAL", chunk, offset);
        }
        case OP_SET_LOCAL: {
            return localInstruction(out, "OP_SET_LOCAL", chunk, offset);
        }
        case OP_GET_UPVALUE: {
            return upvalueInstruction(out, "OP_GET_UPVALUE", chunk, offset);
        }
        case OP_SET_UPVALUE: {
            return upvalueInstruction(out, "OP_SET_UPVALUE", chunk, offset);
        }
        case OP_CLOSE_UPVALUE: {
            return simpleInstruction(out, "OP_CLOSE_UPVALUE", offset);
        }
        case OP_GET_GLOBAL: {
            return globalInstruction(out, "OP_GET_GLOBAL", chunk, offset);
        }
        case OP_DEFINE_GLOBAL: {
            return globalInstruction(out, "OP_DEFINE_GLOBAL", chunk, offset);
        }
        case OP_SET_GLOBAL: {
            return globalInstruction(out, "OP_SET_GLOBAL", chunk, offset);
        }
        case OP_EQUAL: {
            return simpleInstruction(out, "OP_EQUAL", offset);
        }
        case OP_NOT_EQUAL: {
            return simpleInstruction(out, "OP_NOT_EQUAL", offset);
        }
        case OP_GREATER: {
            return simpleInstruction(out, "OP_GREATER", offset);
        }
        case OP_GREATER_EQUAL: {
            return simpleInstruction(out, "OP_GREATER_EQUAL", offset);
        }
        case OP_LESS: {
            return simpleInstruction(out, "OP_LESS", offset);
        }
        case OP_LESS_EQUAL: {
            return simpleInstruction(out, "OP_LESS_EQUAL", offset);
        }
        case OP_ADD: {
            return simpleInstruction(out, "OP_ADD", offset);
        }
        case OP_SUBTRACT: {
            return simpleInstruction(out, "OP_SUBTRACT", offset);
        }
        case OP_MULTIPLY: {
            return simpleInstruction(out, "OP_MULTIPLY", offset);
        }
        case OP_DIVIDE: {
            return simpleInstruction(out, "OP_DIVIDE", offset);
        }
        case OP_MODULO: {
            return simpleInstruction(out, "OP_MODULO", offset);
        }
        case OP_INT_DIVIDE: {
            return simpleInstruction(out, "OP_INT_DIVIDE", offset);
        }
        case OP_POWER: {
            return simpleInstruction(out, "OP_POWER", offset);
        }
        case OP_BIT_AND: {
            return simpleInstruction(out, "OP_BIT_AND", offset);
        }
        case OP_BIT_OR: {
            return simpleInstruction(out, "OP_BIT_OR", offset);
        }
        case OP_BIT_XOR: {
            return simpleInstruction(out, "OP_BIT_XOR", offset);
        }
        case OP_SHIFT_LEFT: {
            return simpleInstruction(out, "OP_SHIFT_LEFT", offset);
        }
        case OP_SHIFT_RIGHT: {
            return simpleInstruction(out, "OP_SHIFT_RIGHT", offset);
        }
        case OP_BIT_NOT: {
            return simpleInstruction(out, "OP_BIT_NOT", offset);
        }
        case OP_NEW_LIST: {
            return simpleInstruction(out, "OP_NEW_LIST", offset);
        }
        case OP_LIST_APPEND: {
            return simpleInstruction(out, "OP_LIST_APPEND", offset);
        }
        case OP_NEW_MAP: {
            return simpleInstruction(out, "OP_NEW_MAP", offset);
        }
        case OP_MAP_INSERT: {
            return simpleInstruction(out, "OP_MAP_INSERT", offset);
        }
        case OP_GET_INDEX: {
            return simpleInstruction(out, "OP_GET_INDEX", offset);
        }
        case OP_SLICE: {
            return simpleInstruction(out, "OP_SLICE", offset);
        }
        case OP_SET_INDEX: {
            return simpleInstruction(out, "OP_SET_INDEX", offset);
        }
        case OP_FOR_ITER: {
            uint8_t slot = chunk->code.values[offset + 1];
            uint8_t names = chunk->code.values[offset + 2];
            uint16_t jump = (uint16_t)((chunk->code.values[offset + 3] << 8) | chunk->code.values[offset + 4]);
            emit(out, "%-16s %4d %d -> %d\n", "OP_FOR_ITER", slot, names, offset + 5 + jump);
            return offset + 5;
        }
        case OP_IMPORT: {
            return constantInstruction(out, "OP_IMPORT", chunk, offset);
        }
        case OP_TRY: {
            return jumpInstruction(out, "OP_TRY", 1, chunk, offset);
        }
        case OP_END_TRY: {
            return simpleInstruction(out, "OP_END_TRY", offset);
        }
        case OP_RAISE: {
            return simpleInstruction(out, "OP_RAISE", offset);
        }
        case OP_YIELD: {
            return simpleInstruction(out, "OP_YIELD", offset);
        }
        case OP_UNPACK: {
            return byteInstruction(out, "OP_UNPACK", chunk, offset);
        }
        case OP_DUP2: {
            return simpleInstruction(out, "OP_DUP2", offset);
        }
        case OP_NOT: {
            return simpleInstruction(out, "OP_NOT", offset);
        }
        case OP_NEGATE: {
            return simpleInstruction(out, "OP_NEGATE", offset);
        }
        case OP_CONCAT: {
            return simpleInstruction(out, "OP_CONCAT", offset);
        }
        case OP_STRINGIFY: {
            return simpleInstruction(out, "OP_STRINGIFY", offset);
        }
        case OP_FORMAT: {
            uint8_t flags = chunk->code.values[offset + 1];
            emit(out, "%-16s %s%s%d", "OP_FORMAT", (flags & NOX_FORMAT_LEFT) ? "-" : "", (flags & NOX_FORMAT_ZERO) ? "0" : "", chunk->code.values[offset + 2]);
            if (flags & NOX_FORMAT_PRECISION) {
                emit(out, ".%d", chunk->code.values[offset + 3]);
            }
            emit(out, "\n");
            return offset + 4;
        }
        case OP_LENGTH: {
            return simpleInstruction(out, "OP_LENGTH", offset);
        }
        case OP_JUMP: {
            return jumpInstruction(out, "OP_JUMP", 1, chunk, offset);
        }
        case OP_ADD_CONST: {
            return constantInstruction(out, "OP_ADD_CONST", chunk, offset);
        }
        case OP_SUBTRACT_CONST: {
            return constantInstruction(out, "OP_SUBTRACT_CONST", chunk, offset);
        }
        case OP_MULTIPLY_CONST: {
            return constantInstruction(out, "OP_MULTIPLY_CONST", chunk, offset);
        }
        case OP_LESS_CONST: {
            return constantInstruction(out, "OP_LESS_CONST", chunk, offset);
        }
        case OP_LESS_EQUAL_CONST: {
            return constantInstruction(out, "OP_LESS_EQUAL_CONST", chunk, offset);
        }
        case OP_GREATER_CONST: {
            return constantInstruction(out, "OP_GREATER_CONST", chunk, offset);
        }
        case OP_GREATER_EQUAL_CONST: {
            return constantInstruction(out, "OP_GREATER_EQUAL_CONST", chunk, offset);
        }
        case OP_SET_LOCAL_POP: {
            return localInstruction(out, "OP_SET_LOCAL_POP", chunk, offset);
        }
        case OP_SET_UPVALUE_POP: {
            return upvalueInstruction(out, "OP_SET_UPVALUE_POP", chunk, offset);
        }
        case OP_SET_GLOBAL_POP: {
            return globalInstruction(out, "OP_SET_GLOBAL_POP", chunk, offset);
        }
        case OP_JUMP_IF_FALSE: {
            return jumpInstruction(out, "OP_JUMP_IF_FALSE", 1, chunk, offset);
        }
        case OP_JUMP_IF_GIVEN: {
            return jumpInstruction(out, "OP_JUMP_IF_GIVEN", 1, chunk, offset);
        }
        case OP_AND: {
            return jumpInstruction(out, "OP_AND", 1, chunk, offset);
        }
        case OP_OR: {
            return jumpInstruction(out, "OP_OR", 1, chunk, offset);
        }
        case OP_LOOP: {
            return jumpInstruction(out, "OP_LOOP", -1, chunk, offset);
        }
        case OP_CLASS: {
            return constantInstruction(out, "OP_CLASS", chunk, offset);
        }
        case OP_CLASS_METHOD: {
            return constantInstruction(out, "OP_CLASS_METHOD", chunk, offset);
        }
        case OP_CLASS_FIELD: {
            return constantInstruction(out, "OP_CLASS_FIELD", chunk, offset);
        }
        case OP_INHERIT: {
            return simpleInstruction(out, "OP_INHERIT", offset);
        }
        case OP_CLASS_INITIALIZER: {
            return simpleInstruction(out, "OP_CLASS_INITIALIZER", offset);
        }
        case OP_FIELDS_END: {
            return simpleInstruction(out, "OP_FIELDS_END", offset);
        }
        case OP_HOOK: {
            return byteInstruction(out, "OP_HOOK", chunk, offset);
        }
        case OP_IS: {
            return simpleInstruction(out, "OP_IS", offset);
        }
        case OP_IN: {
            return simpleInstruction(out, "OP_IN", offset);
        }
        case OP_METHOD: {
            return constantInstruction(out, "OP_METHOD", chunk, offset);
        }
        case OP_METHOD_GUARDED: {
            return constantInstruction(out, "OP_METHOD_GUARDED", chunk, offset);
        }
        case OP_DUP: {
            return simpleInstruction(out, "OP_DUP", offset);
        }
        case OP_GET_FIELD: {
            return constantInstruction(out, "OP_GET_FIELD", chunk, offset);
        }
        case OP_SET_FIELD: {
            return constantInstruction(out, "OP_SET_FIELD", chunk, offset);
        }
        case OP_GET_GUARDED: {
            return simpleInstruction(out, "OP_GET_GUARDED", offset);
        }
        case OP_SET_GUARDED: {
            return simpleInstruction(out, "OP_SET_GUARDED", offset);
        }
        case OP_CALL: {
            return byteInstruction(out, "OP_CALL", chunk, offset);
        }
        case OP_RETURN: {
            return simpleInstruction(out, "OP_RETURN", offset);
        }
        case OP_CLOSURE: {
            return closureInstruction(out, "OP_CLOSURE", chunk, offset);
        }
        default: {
            emit(out, "Unknown opcode %d\n", instruction);
            return offset + 1;
        }
    }
}

int noxDisassembleInstruction(VM *vm, Chunk *chunk, int offset) {
    Listing out = {vm, NULL, 0, 0};
    return disassembleInstruction(&out, chunk, offset);
}

void noxDisassembleChunk(VM *vm, Chunk *chunk, const char *identifier) {
    printf("=== %s ===\n", identifier);

    for (int offset = 0; offset < chunk->code.count;) {
        offset = noxDisassembleInstruction(vm, chunk, offset);
    }
}

void noxListChunk(VM *vm, Chunk *chunk, char *buffer, size_t size) {
    Listing out = {vm, buffer, size, 0};
    buffer[0] = '\0';

    for (int offset = 0; offset < chunk->code.count;) {
        offset = disassembleInstruction(&out, chunk, offset);
    }
}

void noxPrintStack(VM *vm) {
    for (Value *slot = vm->stack; slot < vm->stackTop; slot++) {
        printf("[ %s ]", noxCString(vm, noxStringifyValue(vm, *slot)));
    }
    printf("\n");
}

#ifdef NOX_ASSERTS
void noxAssertFailed(const char *condition, const char *file, int line) {
    fprintf(stderr, "%s:%d: internal check failed: %s\n", file, line, condition);
    fflush(stderr);
    abort();
}
#endif

// How many values each instruction pushes or pops, as the compiler counts.
static const int verifyEffects[] = {
#define X(name, effect) effect,
    NOX_OPCODES(X)
#undef X
};

typedef struct {
    int *depth;  // Values on the stack before each instruction; -1: not seen.
    int *work;   // Instructions whose successors are still to be looked at.
    int workCount;
    int count;
    int maxSlots;
    char *message;
    size_t size;
} StackCheck;

// A path reaches [offset] with [depth] values on the stack.
static bool reach(StackCheck *check, int from, int offset, int depth) {
    if (offset < 0 || offset >= check->count) {
        snprintf(check->message, check->size, "%04d: goes to %d, outside the code", from, offset);
        return false;
    }
    if (depth < 1 || depth > check->maxSlots) {
        snprintf(check->message, check->size, "%04d: leaves %d values on the stack (room for %d)", from, depth, check->maxSlots);
        return false;
    }
    if (check->depth[offset] < 0) {
        check->depth[offset] = depth;
        check->work[check->workCount++] = offset;
        return true;
    }
    if (check->depth[offset] != depth) {
        snprintf(check->message, check->size, "%04d: reached with %d values from %04d but %d from elsewhere", offset, depth, from,
                 check->depth[offset]);
        return false;
    }
    return true;
}

bool noxVerifyStack(ObjFunction *function, char *message, size_t size) {
    if (size > 0) {
        message[0] = '\0';
    }
    Chunk *chunk = &function->chunk;
    uint8_t *code = chunk->code.values;
    StackCheck check;
    check.count = chunk->code.count;
    check.maxSlots = function->maxSlots;
    check.message = message;
    check.size = size;
    check.workCount = 0;
    check.depth = (int *)malloc(sizeof(int) * (size_t)(check.count + 1));
    check.work = (int *)malloc(sizeof(int) * (size_t)(check.count + 1));
    if (check.depth == NULL || check.work == NULL) {
        free(check.depth);
        free(check.work);
        snprintf(message, size, "no memory for the check");
        return false;
    }
    for (int i = 0; i < check.count; i++) {
        check.depth[i] = -1;
    }

    // The function being called and its arguments are there from the start.
    bool sound = check.count > 0 && reach(&check, 0, 0, function->arity + 1);
    while (sound && check.workCount > 0) {
        int offset = check.work[--check.workCount];
        int depth = check.depth[offset];
        uint8_t op = code[offset];
        if (op >= OP_COUNT) {
            snprintf(message, size, "%04d: unknown instruction %d", offset, op);
            sound = false;
            break;
        }
        int next = noxNextInstruction(chunk, offset);
        if (next > check.count) {
            snprintf(message, size, "%04d: runs past the end of the code", offset);
            sound = false;
            break;
        }
        int jump = 0;
        if (op == OP_FOR_ITER) {
            jump = (code[offset + 3] << 8) | code[offset + 4];
        } else if (next == offset + 3) {
            jump = (code[offset + 1] << 8) | code[offset + 2];
        }

        switch (op) {
            case OP_CALL: {
                // The callee and its arguments become the result.
                int arguments = code[offset + 1];
                sound = depth > arguments && reach(&check, offset, next, depth - arguments);
                break;
            }
            case OP_UNPACK: {
                sound = reach(&check, offset, next, depth - 1 + code[offset + 1]);
                break;
            }
            case OP_JUMP: {
                sound = reach(&check, offset, next + jump, depth);
                break;
            }
            case OP_LOOP: {
                sound = reach(&check, offset, next - jump, depth);
                break;
            }
            case OP_JUMP_IF_FALSE:
            case OP_JUMP_IF_GIVEN: {
                sound = reach(&check, offset, next, depth - 1) && reach(&check, offset, next + jump, depth - 1);
                break;
            }
            case OP_AND:
            case OP_OR: {
                sound = reach(&check, offset, next, depth) && reach(&check, offset, next + jump, depth);
                break;
            }
            case OP_TRY: {
                // The handler starts with the stack as it is here and the
                // error on top.
                sound = reach(&check, offset, next, depth) && reach(&check, offset, next + jump, depth + 1);
                break;
            }
            case OP_FOR_ITER: {
                sound = reach(&check, offset, next, depth + code[offset + 2]) && reach(&check, offset, next + jump, depth);
                break;
            }
            case OP_RETURN:
            case OP_RAISE: {
                // Take the value on top, and the path ends.
                sound = depth >= 2;
                break;
            }
            case OP_FIELDS_END: {
                break;
            }
            default: {
                sound = reach(&check, offset, next, depth + verifyEffects[op]);
                break;
            }
        }
        if (!sound && message[0] == '\0') {
            snprintf(message, size, "%04d: finds %d values on the stack, too few", offset, depth);
        }
    }

    free(check.depth);
    free(check.work);
    return sound;
}
