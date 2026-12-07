#include "memory.h"

#include "compiler.h"
#include "object.h"
#include "table.h"
#include "vm.h"

#ifdef DEBUG
    #include "debug.h"
#endif

void *noxReallocate(VM *vm, void *pointer, size_t oldSize, size_t newSize) {
    vm->bytesAllocated += newSize - oldSize;

    if (newSize > oldSize) {
        bool collected = false;
#ifdef NOX_STRESS_GC
        noxCollectGarbage(vm);
        collected = true;
#else
        if (vm->bytesAllocated > vm->nextGC) {
            noxCollectGarbage(vm);
            collected = true;
        }
#endif
        // Over the host's limit even after collecting: the allocation still
        // goes through, and the script is stopped with an "Out of memory"
        // error at its next loop iteration or call.
        size_t maxHeap = vm->config.maxHeap;
        if (maxHeap != 0 && vm->bytesAllocated > maxHeap && !vm->heapExceeded) {
            if (!collected) {
                noxCollectGarbage(vm);
            }
            if (vm->bytesAllocated > maxHeap) {
                vm->heapExceeded = true;
                vm->poll = 0;
            }
        }
    }

    void *result = vm->config.reallocate(pointer, newSize, vm->config.userData);
    if (result == NULL && newSize > 0) {
        // The allocator has nothing left: free what garbage there is and try
        // once more before giving up.
        noxCollectGarbage(vm);
        result = noxRawReallocate(vm, pointer, newSize);
    }
    return result;
}

void *noxRawReallocate(VM *vm, void *pointer, size_t newSize) {
    void *result = vm->config.reallocate(pointer, newSize, vm->config.userData);
    if (result == NULL && newSize > 0) {
        // There is no way to continue safely without the memory.
        fprintf(stderr, "Out of memory.\n");
        abort();
    }

    return result;
}

/* Garbage collector: a simple tri-color mark-sweep collector. */

void noxMarkObject(VM *vm, Obj *object) {
    if (object == NULL || object->isMarked) {
        return;
    }

    object->isMarked = true;

    // The gray stack is allocated with the system allocator directly, so
    // growing it never triggers a nested collection.
    if (vm->grayCapacity < vm->grayCount + 1) {
        vm->grayCapacity = GROW_CAPACITY(vm->grayCapacity);
        vm->grayStack = (Obj **)noxRawReallocate(vm, vm->grayStack, sizeof(Obj *) * vm->grayCapacity);
    }

    vm->grayStack[vm->grayCount++] = object;
}

void noxMarkValue(VM *vm, Value value) {
    if (IS_OBJ(value)) {
        noxMarkObject(vm, AS_OBJ(value));
    }
}

static void markArray(VM *vm, ValueArray *array) {
    for (int i = 0; i < array->count; i++) {
        noxMarkValue(vm, array->values[i]);
    }
}

static void markTable(VM *vm, Table *table) {
    for (int i = 0; i < table->capacity; i++) {
        Field *field = &table->fields[i];
        noxMarkObject(vm, (Obj *)field->key);
        noxMarkValue(vm, field->value);
    }
}

static void markExecState(VM *vm, ExecState *state) {
    for (Value *slot = state->stack; slot < state->stackTop; slot++) {
        noxMarkValue(vm, *slot);
    }
    for (int i = 0; i < state->frameCount; i++) {
        noxMarkObject(vm, (Obj *)state->frames[i].closure);
        noxMarkObject(vm, (Obj *)state->frames[i].module);
    }
    for (ObjUpvalue *upvalue = state->upvalues; upvalue != NULL; upvalue = upvalue->next) {
        noxMarkObject(vm, (Obj *)upvalue);
    }
}

static void blackenObject(VM *vm, Obj *object) {
    switch (object->type) {
        case OBJ_STRING: {
            // A view keeps the buffer's owner alive.
            noxMarkObject(vm, (Obj *)((ObjString *)object)->owner);
            break;
        }
        case OBJ_NATIVE: {
            noxMarkObject(vm, (Obj *)((ObjNative *)object)->identifier);
            break;
        }
        case OBJ_FUNCTION: {
            ObjFunction *function = (ObjFunction *)object;
            noxMarkObject(vm, (Obj *)function->identifier);
            markArray(vm, &function->chunk.constants);
            markArray(vm, &function->chunk.upvalueNames);
            for (int i = 0; i < function->chunk.localCount; i++) {
                noxMarkObject(vm, (Obj *)function->chunk.locals[i].name);
            }
            break;
        }
        case OBJ_UPVALUE: {
            noxMarkValue(vm, ((ObjUpvalue *)object)->closed);
            noxMarkObject(vm, (Obj *)((ObjUpvalue *)object)->fiber);
            break;
        }
        case OBJ_USERDATA:
        case OBJ_RANGE: {
            break;
        }
        case OBJ_ERROR: {
            ObjError *error = (ObjError *)object;
            noxMarkObject(vm, (Obj *)error->kind);
            noxMarkObject(vm, (Obj *)error->message);
            noxMarkValue(vm, error->value);
            for (int i = 0; i < error->frameCount; i++) {
                noxMarkObject(vm, (Obj *)error->frames[i].function);
            }
            break;
        }
        case OBJ_FIBER: {
            ObjFiber *fiber = (ObjFiber *)object;
            noxMarkObject(vm, (Obj *)fiber->closure);
            noxMarkObject(vm, (Obj *)fiber->caller);
            // The running fiber's state lives in the VM, marked as a root.
            if (fiber != vm->fiber) {
                markExecState(vm, &fiber->state);
            }
            break;
        }
        case OBJ_LIST: {
            markArray(vm, &((ObjList *)object)->items);
            break;
        }
        case OBJ_MAP: {
            ObjMap *map = (ObjMap *)object;
            for (int i = 0; i < map->entryCount; i++) {
                noxMarkValue(vm, map->entries[i].key);
                noxMarkValue(vm, map->entries[i].value);
            }
            break;
        }
        case OBJ_CLOSURE: {
            ObjClosure *closure = (ObjClosure *)object;
            noxMarkObject(vm, (Obj *)closure->function);
            for (int i = 0; i < closure->upvalueCount; i++) {
                noxMarkObject(vm, (Obj *)closure->upvalues[i]);
            }
            break;
        }
    }
}

static void markRoots(VM *vm) {
    for (Value *slot = vm->stack; slot < vm->stackTop; slot++) {
        noxMarkValue(vm, *slot);
    }

    for (int i = 0; i < vm->frameCount; i++) {
        noxMarkObject(vm, (Obj *)vm->frames[i].closure);
        noxMarkObject(vm, (Obj *)vm->frames[i].module);
    }

    for (ObjUpvalue *upvalue = vm->upvalues; upvalue != NULL; upvalue = upvalue->next) {
        noxMarkObject(vm, (Obj *)upvalue);
    }

    // While a fiber runs, the main state waits in mainState; the fibers
    // waiting in between are reached through the running one's caller.
    if (vm->fiber != NULL) {
        noxMarkObject(vm, (Obj *)vm->fiber);
        markExecState(vm, &vm->mainState);
    }

    for (NoxHandle *handle = vm->handles; handle != NULL; handle = handle->next) {
        noxMarkValue(vm, handle->value);
    }

    noxMarkValue(vm, vm->errorValue);
    noxMarkValue(vm, vm->lastError);
    for (int i = 0; i < NOX_ERROR_ROOTS; i++) {
        noxMarkValue(vm, vm->errorRoots[i]);
    }
    markTable(vm, &vm->globals);
    markArray(vm, &vm->globalValues);
    markArray(vm, &vm->globalNames);
    markTable(vm, &vm->modules);
    noxMarkCompilerRoots(vm);
}

static void traceReferences(VM *vm) {
    while (vm->grayCount > 0) {
        Obj *object = vm->grayStack[--vm->grayCount];
        blackenObject(vm, object);
    }
}

// Interned strings are weak references: drop the ones nothing else uses.
static void removeWhiteStrings(Table *table) {
    for (int i = 0; i < table->capacity; i++) {
        Field *field = &table->fields[i];
        if (field->key != NULL && !field->key->obj.isMarked) {
            noxTableDel(table, field->key);
        }
    }
}

static void sweep(VM *vm) {
    Obj *previous = NULL;
    Obj *object = vm->objects;

    while (object != NULL) {
        if (object->isMarked) {
            object->isMarked = false;
            previous = object;
            object = object->next;
        } else {
            Obj *unreached = object;
            object = object->next;

            if (previous != NULL) {
                previous->next = object;
            } else {
                vm->objects = object;
            }

            noxFreeObject(vm, unreached);
        }
    }
}

void noxCollectGarbage(VM *vm) {
    markRoots(vm);
    traceReferences(vm);
    removeWhiteStrings(&vm->strings);
    sweep(vm);

    vm->nextGC = vm->bytesAllocated * GC_HEAP_GROW_FACTOR;
    if (vm->nextGC < GC_MIN_HEAP) {
        vm->nextGC = GC_MIN_HEAP;
    }
}
