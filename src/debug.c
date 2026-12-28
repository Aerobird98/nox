#include "debug.h"

// A number of one byte, with the name of the variable it stands for, if
// that is known.
static void listSlot(TextBuffer *text, int slot, ObjString *name) {
    if (name != NULL) {
        noxTextFormat(text, " %4d '%s'", slot, name->chars);
    } else {
        noxTextFormat(text, " %4d", slot);
    }
}

// A constant, as C sees its text: up to a zero byte in it.
static void listConstant(TextBuffer *text, Value value) {
    ObjString *string = noxStringifyValue(text->vm, value);
    if (string != NULL) {
        noxPush(text->vm, OBJ_VAL(string));
        noxTextFormat(text, " '%s'", noxCString(text->vm, string));
        noxPop(text->vm);
    }
}

// Each instruction is shown by what follows it in the code (Operands).
static int listInstruction(TextBuffer *text, Chunk *chunk, int offset) {
    noxTextFormat(text, "%04d ", offset);
    int line = noxChunkLine(chunk, offset);
    if (offset > 0 && line == noxChunkLine(chunk, offset - 1)) {
        noxTextPut(text, "   | ");
    } else {
        noxTextFormat(text, "%4d ", line);
    }

    uint8_t *code = chunk->code.values + offset;
    if (code[0] >= OP_COUNT) {
        noxTextFormat(text, "Unknown opcode %d\n", code[0]);
        return offset + 1;
    }

    const OpInfo *info = &noxOpInfo[code[0]];
    int next = noxNextInstruction(chunk, offset);
    int wide = next >= offset + 3 ? (code[1] << 8) | code[2] : 0;
    noxTextFormat(text, "%-16s", info->name);
    switch (info->operands) {
        case OPERANDS_NONE:
            break;
        case OPERANDS_BYTE:
            listSlot(text, code[1], NULL);
            break;
        case OPERANDS_LOCAL:
            listSlot(text, code[1], noxLocalName(chunk, code[1], offset));
            break;
        case OPERANDS_UPVALUE:
            listSlot(text, code[1], noxUpvalueName(chunk, code[1]));
            break;
        case OPERANDS_CONSTANT:
        case OPERANDS_CLOSURE:
            noxTextFormat(text, " %5d", wide);
            listConstant(text, chunk->constants.values[wide]);
            break;
        case OPERANDS_GLOBAL:
            noxTextFormat(text, " %5d '%s'", wide, text->vm->globalInfo.values[wide].name->chars);
            break;
        case OPERANDS_JUMP:
        case OPERANDS_LOOP:
            noxTextFormat(text, " %4d -> %d", offset, noxJumpTarget(chunk, offset));
            break;
        case OPERANDS_ITERATE:
            noxTextFormat(text, " %4d %d -> %d", code[1], code[2], noxJumpTarget(chunk, offset));
            break;
        case OPERANDS_FORMAT:
            noxTextFormat(text, " %s%s%d", (code[1] & NOX_FORMAT_LEFT) ? "-" : "", (code[1] & NOX_FORMAT_ZERO) ? "0" : "", code[2]);
            if (code[1] & NOX_FORMAT_PRECISION) {
                noxTextFormat(text, ".%d", code[3]);
            }
            break;
        case OPERANDS_SPREAD:
            noxTextFormat(text, " %4d %02x%02x%02x%02x", code[1], code[2], code[3], code[4], code[5]);
            break;
    }
    noxTextPut(text, "\n");

    if (info->operands == OPERANDS_CLOSURE) {
        // Each upvalue it closes over, on a line of its own.
        for (int at = offset + 3; at < next; at += 2) {
            const char *from = chunk->code.values[at] ? "local" : "upvalue";
            noxTextFormat(text, "%04d    | %-16s %4d %s\n", at, "", chunk->code.values[at + 1], from);
        }
    }
    return next;
}

// Prints a text and lets it go.
static void printText(TextBuffer *text) {
    ObjString *string = noxTextEnd(text);
    fputs(string != NULL ? string->chars : "", stdout);
}

int noxDisassembleInstruction(VM *vm, Chunk *chunk, int offset) {
    TextBuffer text = noxTextStart(vm);
    int next = listInstruction(&text, chunk, offset);
    printText(&text);
    return next;
}

ObjString *noxListChunk(VM *vm, Chunk *chunk) {
    TextBuffer text = noxTextStart(vm);
    for (int offset = 0; offset < chunk->code.count;) {
        offset = listInstruction(&text, chunk, offset);
    }
    return noxTextEnd(&text);
}

void noxDisassembleChunk(VM *vm, Chunk *chunk, const char *identifier) {
    printf("=== %s ===\n", identifier);
    for (int offset = 0; offset < chunk->code.count;) {
        offset = noxDisassembleInstruction(vm, chunk, offset);
    }
}

void noxPrintStack(VM *vm) {
    TextBuffer text = noxTextStart(vm);
    for (Value *slot = vm->exec.stack; slot < vm->exec.stackTop; slot++) {
        noxTextPut(&text, "[ ");
        noxTextAppendValue(&text, *slot);
        noxTextPut(&text, " ]");
    }
    noxTextPut(&text, "\n");
    printText(&text);
}

#ifdef NOX_ASSERTS
void noxAssertFailed(const char *condition, const char *file, int line) {
    fprintf(stderr, "%s:%d: internal check failed: %s\n", file, line, condition);
    fflush(stderr);
    abort();
}
#endif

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
        int target = noxJumpTarget(chunk, offset);

        switch (op) {
            case OP_CALL:
            case OP_CALL_SPREAD: {
                // The callee and its arguments become the result.
                int arguments = code[offset + 1];
                sound = depth > arguments && reach(&check, offset, next, depth - arguments);
                break;
            }
            case OP_UNPACK: {
                sound = reach(&check, offset, next, depth - 1 + code[offset + 1]);
                break;
            }
            case OP_JUMP:
            case OP_LOOP: {
                sound = reach(&check, offset, target, depth);
                break;
            }
            case OP_JUMP_IF_FALSE:
            case OP_JUMP_IF_GIVEN: {
                sound = reach(&check, offset, next, depth - 1) && reach(&check, offset, target, depth - 1);
                break;
            }
            case OP_AND:
            case OP_OR: {
                sound = reach(&check, offset, next, depth) && reach(&check, offset, target, depth);
                break;
            }
            case OP_TRY: {
                // The handler starts with the stack as it is here and the
                // error on top.
                sound = reach(&check, offset, next, depth) && reach(&check, offset, target, depth + 1);
                break;
            }
            case OP_FOR_ITER: {
                sound = reach(&check, offset, next, depth + code[offset + 2]) && reach(&check, offset, target, depth);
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
                sound = reach(&check, offset, next, depth + noxOpInfo[op].effect);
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
