#include "debug.h"

static int simpleInstruction(VM *vm, const char *identifier, int offset) {
    printf("%-16s\n", identifier);
    return offset + 1;
}

static int byteInstruction(VM *vm, const char *identifier, Chunk *chunk, int offset) {
    uint8_t slot = chunk->code.values[offset + 1];
    printf("%-16s %4d\n", identifier, slot);
    return offset + 2;
}

// An instruction on a local variable's slot, shown with the variable's name.
static int localInstruction(VM *vm, const char *identifier, Chunk *chunk, int offset) {
    uint8_t slot = chunk->code.values[offset + 1];
    ObjString *name = noxLocalName(chunk, slot, offset);
    if (name != NULL) {
        printf("%-16s %4d '%s'\n", identifier, slot, name->chars);
    } else {
        printf("%-16s %4d\n", identifier, slot);
    }
    return offset + 2;
}

static int upvalueInstruction(VM *vm, const char *identifier, Chunk *chunk, int offset) {
    uint8_t index = chunk->code.values[offset + 1];
    ObjString *name = noxUpvalueName(chunk, index);
    if (name != NULL) {
        printf("%-16s %4d '%s'\n", identifier, index, name->chars);
    } else {
        printf("%-16s %4d\n", identifier, index);
    }
    return offset + 2;
}

static int constantInstruction(VM *vm, const char *identifier, Chunk *chunk, int offset) {
    uint16_t constant = (uint16_t)((chunk->code.values[offset + 1] << 8) | chunk->code.values[offset + 2]);
    printf("%-16s %5d '%s'\n", identifier, constant, noxCString(vm, noxStringifyValue(vm, chunk->constants.values[constant])));
    return offset + 3;
}

static int globalInstruction(VM *vm, const char *identifier, Chunk *chunk, int offset) {
    uint16_t slot = (uint16_t)((chunk->code.values[offset + 1] << 8) | chunk->code.values[offset + 2]);
    printf("%-16s %5d '%s'\n", identifier, slot, AS_STRING(vm->globalNames.values[slot])->chars);
    return offset + 3;
}

static int jumpInstruction(VM *vm, const char *identifier, int sign, Chunk *chunk, int offset) {
    uint16_t jump = (uint16_t)(chunk->code.values[offset + 1] << 8);
    jump |= chunk->code.values[offset + 2];
    printf("%-16s %4d -> %d\n", identifier, offset, offset + 3 + sign * jump);
    return offset + 3;
}

static int closureInstruction(VM *vm, const char *identifier, Chunk *chunk, int offset) {
    offset++;
    uint16_t constant = (uint16_t)((chunk->code.values[offset] << 8) | chunk->code.values[offset + 1]);
    offset += 2;
    printf("%-16s %5d '%s'\n", identifier, constant, noxCString(vm, noxStringifyValue(vm, chunk->constants.values[constant])));

    ObjFunction *function = AS_FUNCTION(chunk->constants.values[constant]);

    for (int j = 0; j < function->upvalueCount; j++) {
        int isLocal = chunk->code.values[offset++];
        int index = chunk->code.values[offset++];
        printf("%04d    | %-16s %4d %s\n", offset - 2, "", index, isLocal ? "local" : "upvalue");
    }

    return offset;
}

int noxDisassembleInstruction(VM *vm, Chunk *chunk, int offset) {
    printf("%04d ", offset);
    if (offset > 0 && chunk->lines.values[offset] == chunk->lines.values[offset - 1]) {
        printf("   | ");
    } else {
        printf("%4d ", chunk->lines.values[offset]);
    }

    uint8_t instruction = chunk->code.values[offset];
    switch (instruction) {
        case OP_CONSTANT: {
            return constantInstruction(vm, "OP_CONSTANT", chunk, offset);
        }
        case OP_NIL: {
            return simpleInstruction(vm, "OP_NIL", offset);
        }
        case OP_TRUE: {
            return simpleInstruction(vm, "OP_TRUE", offset);
        }
        case OP_FALSE: {
            return simpleInstruction(vm, "OP_FALSE", offset);
        }
        case OP_POP: {
            return simpleInstruction(vm, "OP_POP", offset);
        }
        case OP_GET_LOCAL: {
            return localInstruction(vm, "OP_GET_LOCAL", chunk, offset);
        }
        case OP_SET_LOCAL: {
            return localInstruction(vm, "OP_SET_LOCAL", chunk, offset);
        }
        case OP_GET_UPVALUE: {
            return upvalueInstruction(vm, "OP_GET_UPVALUE", chunk, offset);
        }
        case OP_SET_UPVALUE: {
            return upvalueInstruction(vm, "OP_SET_UPVALUE", chunk, offset);
        }
        case OP_CLOSE_UPVALUE: {
            return simpleInstruction(vm, "OP_CLOSE_UPVALUE", offset);
        }
        case OP_GET_GLOBAL: {
            return globalInstruction(vm, "OP_GET_GLOBAL", chunk, offset);
        }
        case OP_DEFINE_GLOBAL: {
            return globalInstruction(vm, "OP_DEFINE_GLOBAL", chunk, offset);
        }
        case OP_SET_GLOBAL: {
            return globalInstruction(vm, "OP_SET_GLOBAL", chunk, offset);
        }
        case OP_EQUAL: {
            return simpleInstruction(vm, "OP_EQUAL", offset);
        }
        case OP_NOT_EQUAL: {
            return simpleInstruction(vm, "OP_NOT_EQUAL", offset);
        }
        case OP_GREATER: {
            return simpleInstruction(vm, "OP_GREATER", offset);
        }
        case OP_GREATER_EQUAL: {
            return simpleInstruction(vm, "OP_GREATER_EQUAL", offset);
        }
        case OP_LESS: {
            return simpleInstruction(vm, "OP_LESS", offset);
        }
        case OP_LESS_EQUAL: {
            return simpleInstruction(vm, "OP_LESS_EQUAL", offset);
        }
        case OP_ADD: {
            return simpleInstruction(vm, "OP_ADD", offset);
        }
        case OP_SUBTRACT: {
            return simpleInstruction(vm, "OP_SUBTRACT", offset);
        }
        case OP_MULTIPLY: {
            return simpleInstruction(vm, "OP_MULTIPLY", offset);
        }
        case OP_DIVIDE: {
            return simpleInstruction(vm, "OP_DIVIDE", offset);
        }
        case OP_MODULO: {
            return simpleInstruction(vm, "OP_MODULO", offset);
        }
        case OP_INT_DIVIDE: {
            return simpleInstruction(vm, "OP_INT_DIVIDE", offset);
        }
        case OP_POWER: {
            return simpleInstruction(vm, "OP_POWER", offset);
        }
        case OP_BIT_AND: {
            return simpleInstruction(vm, "OP_BIT_AND", offset);
        }
        case OP_BIT_OR: {
            return simpleInstruction(vm, "OP_BIT_OR", offset);
        }
        case OP_BIT_XOR: {
            return simpleInstruction(vm, "OP_BIT_XOR", offset);
        }
        case OP_SHIFT_LEFT: {
            return simpleInstruction(vm, "OP_SHIFT_LEFT", offset);
        }
        case OP_SHIFT_RIGHT: {
            return simpleInstruction(vm, "OP_SHIFT_RIGHT", offset);
        }
        case OP_BIT_NOT: {
            return simpleInstruction(vm, "OP_BIT_NOT", offset);
        }
        case OP_NEW_LIST: {
            return simpleInstruction(vm, "OP_NEW_LIST", offset);
        }
        case OP_LIST_APPEND: {
            return simpleInstruction(vm, "OP_LIST_APPEND", offset);
        }
        case OP_NEW_MAP: {
            return simpleInstruction(vm, "OP_NEW_MAP", offset);
        }
        case OP_MAP_INSERT: {
            return simpleInstruction(vm, "OP_MAP_INSERT", offset);
        }
        case OP_GET_INDEX: {
            return simpleInstruction(vm, "OP_GET_INDEX", offset);
        }
        case OP_SLICE: {
            return simpleInstruction(vm, "OP_SLICE", offset);
        }
        case OP_SET_INDEX: {
            return simpleInstruction(vm, "OP_SET_INDEX", offset);
        }
        case OP_FOR_ITER: {
            uint8_t slot = chunk->code.values[offset + 1];
            uint8_t names = chunk->code.values[offset + 2];
            uint16_t jump = (uint16_t)((chunk->code.values[offset + 3] << 8) | chunk->code.values[offset + 4]);
            printf("%-16s %4d %d -> %d\n", "OP_FOR_ITER", slot, names, offset + 5 + jump);
            return offset + 5;
        }
        case OP_IMPORT: {
            return constantInstruction(vm, "OP_IMPORT", chunk, offset);
        }
        case OP_TRY: {
            return jumpInstruction(vm, "OP_TRY", 1, chunk, offset);
        }
        case OP_END_TRY: {
            return simpleInstruction(vm, "OP_END_TRY", offset);
        }
        case OP_YIELD: {
            return simpleInstruction(vm, "OP_YIELD", offset);
        }
        case OP_UNPACK: {
            return byteInstruction(vm, "OP_UNPACK", chunk, offset);
        }
        case OP_DUP2: {
            return simpleInstruction(vm, "OP_DUP2", offset);
        }
        case OP_NOT: {
            return simpleInstruction(vm, "OP_NOT", offset);
        }
        case OP_NEGATE: {
            return simpleInstruction(vm, "OP_NEGATE", offset);
        }
        case OP_CONCAT: {
            return simpleInstruction(vm, "OP_CONCAT", offset);
        }
        case OP_STRINGIFY: {
            return simpleInstruction(vm, "OP_STRINGIFY", offset);
        }
        case OP_FORMAT: {
            uint8_t flags = chunk->code.values[offset + 1];
            printf("%-16s %s%s%d", "OP_FORMAT", (flags & NOX_FORMAT_LEFT) ? "-" : "", (flags & NOX_FORMAT_ZERO) ? "0" : "", chunk->code.values[offset + 2]);
            if (flags & NOX_FORMAT_PRECISION) {
                printf(".%d", chunk->code.values[offset + 3]);
            }
            printf("\n");
            return offset + 4;
        }
        case OP_LENGTH: {
            return simpleInstruction(vm, "OP_LENGTH", offset);
        }
        case OP_JUMP: {
            return jumpInstruction(vm, "OP_JUMP", 1, chunk, offset);
        }
        case OP_ADD_CONST: {
            return constantInstruction(vm, "OP_ADD_CONST", chunk, offset);
        }
        case OP_SUBTRACT_CONST: {
            return constantInstruction(vm, "OP_SUBTRACT_CONST", chunk, offset);
        }
        case OP_MULTIPLY_CONST: {
            return constantInstruction(vm, "OP_MULTIPLY_CONST", chunk, offset);
        }
        case OP_LESS_CONST: {
            return constantInstruction(vm, "OP_LESS_CONST", chunk, offset);
        }
        case OP_LESS_EQUAL_CONST: {
            return constantInstruction(vm, "OP_LESS_EQUAL_CONST", chunk, offset);
        }
        case OP_GREATER_CONST: {
            return constantInstruction(vm, "OP_GREATER_CONST", chunk, offset);
        }
        case OP_GREATER_EQUAL_CONST: {
            return constantInstruction(vm, "OP_GREATER_EQUAL_CONST", chunk, offset);
        }
        case OP_SET_LOCAL_POP: {
            return localInstruction(vm, "OP_SET_LOCAL_POP", chunk, offset);
        }
        case OP_SET_UPVALUE_POP: {
            return upvalueInstruction(vm, "OP_SET_UPVALUE_POP", chunk, offset);
        }
        case OP_SET_GLOBAL_POP: {
            return globalInstruction(vm, "OP_SET_GLOBAL_POP", chunk, offset);
        }
        case OP_JUMP_IF_FALSE: {
            return jumpInstruction(vm, "OP_JUMP_IF_FALSE", 1, chunk, offset);
        }
        case OP_AND: {
            return jumpInstruction(vm, "OP_AND", 1, chunk, offset);
        }
        case OP_OR: {
            return jumpInstruction(vm, "OP_OR", 1, chunk, offset);
        }
        case OP_LOOP: {
            return jumpInstruction(vm, "OP_LOOP", -1, chunk, offset);
        }
        case OP_CLASS: {
            return constantInstruction(vm, "OP_CLASS", chunk, offset);
        }
        case OP_CLASS_METHOD: {
            return constantInstruction(vm, "OP_CLASS_METHOD", chunk, offset);
        }
        case OP_CLASS_FIELD: {
            return constantInstruction(vm, "OP_CLASS_FIELD", chunk, offset);
        }
        case OP_INHERIT: {
            return simpleInstruction(vm, "OP_INHERIT", offset);
        }
        case OP_CLASS_INITIALIZER: {
            return simpleInstruction(vm, "OP_CLASS_INITIALIZER", offset);
        }
        case OP_FIELDS_END: {
            return simpleInstruction(vm, "OP_FIELDS_END", offset);
        }
        case OP_HOOK: {
            return byteInstruction(vm, "OP_HOOK", chunk, offset);
        }
        case OP_IS: {
            return simpleInstruction(vm, "OP_IS", offset);
        }
        case OP_IN: {
            return simpleInstruction(vm, "OP_IN", offset);
        }
        case OP_METHOD: {
            return constantInstruction(vm, "OP_METHOD", chunk, offset);
        }
        case OP_METHOD_GUARDED: {
            return constantInstruction(vm, "OP_METHOD_GUARDED", chunk, offset);
        }
        case OP_DUP: {
            return simpleInstruction(vm, "OP_DUP", offset);
        }
        case OP_GET_FIELD: {
            return constantInstruction(vm, "OP_GET_FIELD", chunk, offset);
        }
        case OP_SET_FIELD: {
            return constantInstruction(vm, "OP_SET_FIELD", chunk, offset);
        }
        case OP_GET_GUARDED: {
            return simpleInstruction(vm, "OP_GET_GUARDED", offset);
        }
        case OP_SET_GUARDED: {
            return simpleInstruction(vm, "OP_SET_GUARDED", offset);
        }
        case OP_CALL: {
            return byteInstruction(vm, "OP_CALL", chunk, offset);
        }
        case OP_RETURN: {
            return simpleInstruction(vm, "OP_RETURN", offset);
        }
        case OP_CLOSURE: {
            return closureInstruction(vm, "OP_CLOSURE", chunk, offset);
        }
        default: {
            printf("Unknown opcode %d\n", instruction);
            return offset + 1;
        }
    }
}

void noxDisassembleChunk(VM *vm, Chunk *chunk, const char *identifier) {
    printf("=== %s ===\n", identifier);

    for (int offset = 0; offset < chunk->code.count;) {
        offset = noxDisassembleInstruction(vm, chunk, offset);
    }
}

void noxPrintStack(VM *vm) {
    for (Value *slot = vm->stack; slot < vm->stackTop; slot++) {
        printf("[ %s ]", noxCString(vm, noxStringifyValue(vm, *slot)));
    }
    printf("\n");
}
