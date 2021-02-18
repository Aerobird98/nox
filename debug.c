#include "debug.h"

#include "opcodes.h"

static int constantInstruction(const char *identifier, Chunk *chunk, int offset) {
    uint8_t constant = chunk->code.values[offset + 1];
    printf("%-16s %4d '", identifier, constant);
    printValue(chunk->constants.values[constant]);
    printf("'\n");
    return offset + 2;
}

static int simpleInstruction(const char *identifier, int offset) {
    printf("%-16s\n", identifier);
    return offset + 1;
}

static int byteInstruction(const char *identifier, Chunk *chunk, int offset) {
    uint8_t slot = chunk->code.values[offset + 1];
    printf("%-16s %4d\n", identifier, slot);
    return offset + 2;
}

static int jumpInstruction(const char *identifier, int sign, Chunk *chunk, int offset) {
    uint16_t jump = (uint16_t)(chunk->code.values[offset + 1] << 8);
    jump |= chunk->code.values[offset + 2];
    printf("%-16s %4d -> %d\n", identifier, offset, offset + 3 + sign * jump);
    return offset + 3;
}

int disassembleInstruction(Chunk *chunk, int offset) {
    printf("%04d ", offset);
    if (offset > 0 && chunk->lines.values[offset] == chunk->lines.values[offset - 1]) {
        printf("   | ");
    } else {
        printf("%4d ", chunk->lines.values[offset]);
    }

    uint8_t instruction = chunk->code.values[offset];
    switch (instruction) {
        case OP_CONSTANT: {
            return constantInstruction("OP_CONSTANT", chunk, offset);
        }
        case OP_NIL: {
            return simpleInstruction("OP_NIL", offset);
        }
        case OP_TRUE: {
            return simpleInstruction("OP_TRUE", offset);
        }
        case OP_FALSE: {
            return simpleInstruction("OP_FALSE", offset);
        }
        case OP_POP: {
            return simpleInstruction("OP_POP", offset);
        }
        case OP_GET_LOCAL: {
            return byteInstruction("OP_GET_LOCAL", chunk, offset);
        }
        case OP_SET_LOCAL: {
            return byteInstruction("OP_SET_LOCAL", chunk, offset);
        }
        case OP_GET_UPVALUE: {
            return byteInstruction("OP_GET_UPVALUE", chunk, offset);
        }
        case OP_SET_UPVALUE: {
            return byteInstruction("OP_SET_UPVALUE", chunk, offset);
        }
        case OP_CLOSE_UPVALUE: {
            return simpleInstruction("OP_CLOSE_UPVALUE", offset);
        }
        case OP_GET_GLOBAL: {
            return constantInstruction("OP_GET_GLOBAL", chunk, offset);
        }
        case OP_DEFINE_GLOBAL: {
            return constantInstruction("OP_DEFINE_GLOBAL", chunk, offset);
        }
        case OP_SET_GLOBAL: {
            return constantInstruction("OP_SET_GLOBAL", chunk, offset);
        }
        case OP_EQUAL: {
            return simpleInstruction("OP_EQUAL", offset);
        }
        case OP_NOT_EQUAL: {
            return simpleInstruction("OP_NOT_EQUAL", offset);
        }
        case OP_GREATER: {
            return simpleInstruction("OP_GREATER", offset);
        }
        case OP_GREATER_EQUAL: {
            return simpleInstruction("OP_GREATER_EQUAL", offset);
        }
        case OP_LESS: {
            return simpleInstruction("OP_LESS", offset);
        }
        case OP_LESS_EQUAL: {
            return simpleInstruction("OP_LESS_EQUAL", offset);
        }
        case OP_ADD: {
            return simpleInstruction("OP_ADD", offset);
        }
        case OP_SUBTRACT: {
            return simpleInstruction("OP_SUBTRACT", offset);
        }
        case OP_MULTIPLY: {
            return simpleInstruction("OP_MULTIPLY", offset);
        }
        case OP_DIVIDE: {
            return simpleInstruction("OP_DIVIDE", offset);
        }
        case OP_NOT: {
            return simpleInstruction("OP_NOT", offset);
        }
        case OP_NEGATE: {
            return simpleInstruction("OP_NEGATE", offset);
        }
        case OP_CONCAT: {
            return simpleInstruction("OP_CONCAT", offset);
        }
        case OP_JUMP: {
            return jumpInstruction("OP_JUMP", 1, chunk, offset);
        }
        case OP_AND: {
            return jumpInstruction("OP_AND", 1, chunk, offset);
        }
        case OP_OR: {
            return jumpInstruction("OP_OR", 1, chunk, offset);
        }
        case OP_LOOP: {
            return jumpInstruction("OP_LOOP", -1, chunk, offset);
        }
        case OP_CALL: {
            return byteInstruction("OP_CALL", chunk, offset);
        }
        case OP_RETURN: {
            return simpleInstruction("OP_RETURN", offset);
        }
        case OP_CLOSURE: {
            offset++;
            uint8_t constant = chunk->code.values[offset++];
            printf("%-16s %4d '", "OP_CLOSURE", constant);
            printValue(chunk->constants.values[constant]);
            printf("'\n");

            ObjFunction *function = AS_FUNCTION(chunk->constants.values[constant]);

            for (int j = 0; j < function->upvalueCount; j++) {
                int isLocal = chunk->code.values[offset++];
                int index = chunk->code.values[offset++];
                printf("%04d    |                     %d %s\n", offset - 2, index, isLocal ? "local" : "upvalue");
            }

            return offset;
        }
        default: {
            printf("Unknown opcode %d\n", instruction);
            return offset + 1;
        }
    }
}

void disassembleChunk(Chunk *chunk, const char *identifier) {
    printf("== %s ==\n", identifier);

    for (int offset = 0; offset < chunk->code.count;) {
        offset = disassembleInstruction(chunk, offset);
    }
}
