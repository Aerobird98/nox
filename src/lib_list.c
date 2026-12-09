/* The list module: adding, removing, finding, sorting and joining the items of
   lists; also the methods of lists (`items->push(1)`).

   Uses the inside of the VM (lib.h): sorting and copying work on the
   items in place, where the public API would move each one through the
   stack. */

#include <limits.h>
#include <math.h>
#include <string.h>

#include "lib.h"

// push(list, value, ...): appends and returns the list.
static int listPush(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    if (!noxLibListRoom(vm, list, argc - 1)) {
        return 0;
    }
    for (int i = 2; i <= argc; i++) {
        noxWriteValueArray(vm, &list->items, noxLibArgument(vm, i));
    }
    nox_push_value(vm, 1);
    return 1;
}

// pop(list): removes and returns the last item (nil when empty).
static int listPop(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    if (list->items.count == 0) {
        nox_push_nil(vm);
        return 1;
    }
    noxLibPushValue(vm, list->items.values[--list->items.count]);
    return 1;
}

// insert(list, position, value): inserts before position (#list appends).
static int listInsert(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    int position;
    if (list == NULL || !noxLibCheckInteger(vm, 2, &position)) {
        return 0;
    }
    int count = list->items.count;
    int given = position;
    if (position < 0) {
        position += count;
    }
    if (position < 0 || position > count) {
        return nox_error_kind(vm, "index", "List index %d out of bounds (length %d)", given, count);
    }

    if (!noxLibListRoom(vm, list, 1)) {
        return 0;
    }
    noxWriteValueArray(vm, &list->items, NIL_VAL);  // Make room.
    Value *values = list->items.values;
    memmove(values + position + 1, values + position, sizeof(Value) * (count - position));
    noxBarrier(vm, noxLibArgument(vm, 3));
    values[position] = noxLibArgument(vm, 3);  // Items only moved toward the end.
    nox_push_value(vm, 1);
    return 1;
}

// remove(list, position): removes and returns the item at position.
static int listRemove(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    int position;
    if (list == NULL || !noxLibCheckInteger(vm, 2, &position)) {
        return 0;
    }
    int count = list->items.count;
    int given = position;
    if (position < 0) {
        position += count;
    }
    if (position < 0 || position >= count) {
        return nox_error_kind(vm, "index", "List index %d out of bounds (length %d)", given, count);
    }

    Value *values = list->items.values;
    noxLibPushValue(vm, values[position]);
    memmove(values + position, values + position + 1, sizeof(Value) * (count - position - 1));
    list->items.count--;
    noxListReordered(list);
    return 1;
}

// concat(a, b): a new list with the items of both.
static int listConcat(NoxVM *vm, int argc) {
    ObjList *a = noxLibCheckList(vm, 1);
    ObjList *b = noxLibCheckList(vm, 2);
    if (a == NULL || b == NULL) {
        return 0;
    }
    nox_new_list(vm);
    ObjList *result = AS_LIST(vm->stackTop[-1]);
    int countA = a->items.count, countB = b->items.count;
    if ((int64_t)countA + countB > INT_MAX) {
        return nox_error_kind(vm, "overflow", "Resulting list too large");
    }
    if (!noxLibListRoom(vm, result, countA + countB)) {
        return 0;
    }
    for (int i = 0; i < countA; i++) {
        noxWriteValueArray(vm, &result->items, a->items.values[i]);
    }
    for (int i = 0; i < countB; i++) {
        noxWriteValueArray(vm, &result->items, b->items.values[i]);
    }
    return 1;
}

// clear(list) takes every item out and returns the list.
static int listClear(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    list->items.count = 0;
    noxListReordered(list);
    nox_push_value(vm, 1);
    return 1;
}

static int listReverse(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    Value *values = list->items.values;
    for (int i = 0, j = list->items.count - 1; i < j; i++, j--) {
        Value swap = values[i];
        values[i] = values[j];
        values[j] = swap;
    }
    noxListReordered(list);
    nox_push_value(vm, 1);
    return 1;
}

// index(list, value): the position of the first equal item, or nil.
static int listIndex(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    int index = noxFindInList(vm, list, noxLibArgument(vm, 2));
    if (index == -2) {
        return 0;
    }
    if (index < 0) {
        nox_push_nil(vm);
    } else {
        nox_push_number(vm, index);
    }
    return 1;
}

static int listCopy(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    nox_new_list(vm);
    ObjList *result = AS_LIST(vm->stackTop[-1]);
    if (!noxLibListRoom(vm, result, list->items.count)) {
        return 0;
    }
    for (int i = 0; i < list->items.count; i++) {
        noxWriteValueArray(vm, &result->items, list->items.values[i]);
    }
    return 1;
}

// Compares two items for sort: 1 when a sorts before b, 0 when not, -1 on an
// error (already reported). With a comparator (at API index 2), calls it.
static int lessThan(NoxVM *vm, Value a, Value b, bool hasComparator) {
    if (hasComparator) {
        nox_push_value(vm, 2);
        noxLibPushValue(vm, a);
        noxLibPushValue(vm, b);
        if (nox_call(vm, 2) != NOX_OK) {
            return -1;
        }
        bool less = nox_to_bool(vm, -1);
        nox_pop(vm, 1);
        return less ? 1 : 0;
    }

    if (IS_NUMBER(a) && IS_NUMBER(b)) {
        return AS_NUMBER(a) < AS_NUMBER(b) ? 1 : 0;
    }
    if (IS_STRING(a) && IS_STRING(b)) {
        ObjString *x = AS_STRING(a);
        ObjString *y = AS_STRING(b);
        int length = x->length < y->length ? x->length : y->length;
        int order = memcmp(x->chars, y->chars, length);
        return order < 0 || (order == 0 && x->length < y->length) ? 1 : 0;
    }

    // An object or a userdata is asked through the `<` of its type.
    int less = noxLessValues(vm, a, b);
    if (less != -2) {
        return less;
    }

    noxLibPushValue(vm, b);  // Merge sort asks whether the right one goes first.
    noxLibPushValue(vm, a);
    nox_error_kind(vm, "type", "Cannot compare %s with %s (pass a comparison function to sort)", noxKindName(vm, -2), noxKindName(vm, -1));
    return -1;
}

// Stable merge sort of [items] using [scratch]; both are lists kept on the
// stack, so the comparator may run arbitrary code (and collect garbage).
static bool mergeSort(NoxVM *vm, ObjList *items, ObjList *scratch, int low, int high, bool hasComparator) {
    if (high - low < 2) {
        return true;
    }
    int middle = low + (high - low) / 2;
    if (!mergeSort(vm, items, scratch, low, middle, hasComparator) || !mergeSort(vm, items, scratch, middle, high, hasComparator)) {
        return false;
    }

    int i = low, j = middle, k = low;
    while (i < middle && j < high) {
        // Take from the right only when it is strictly smaller: stable.
        int less = lessThan(vm, items->items.values[j], items->items.values[i], hasComparator);
        if (less < 0) {
            return false;
        }
        scratch->items.values[k++] = less ? items->items.values[j++] : items->items.values[i++];
    }
    while (i < middle) {
        scratch->items.values[k++] = items->items.values[i++];
    }
    while (j < high) {
        scratch->items.values[k++] = items->items.values[j++];
    }
    memcpy(items->items.values + low, scratch->items.values + low, sizeof(Value) * (high - low));
    noxListReordered(items);
    return true;
}

// sort(list, less): sorts in place, stably. Without `less`, numbers and
// strings sort in ascending order; `less(a, b)` returns whether a goes first.
static int listSort(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    bool hasComparator = argc >= 2 && !nox_is_nil(vm, 2);

    // Sort copies, so a comparator that changes the list cannot break the
    // sort; the result replaces the list's items at the end.
    int count = list->items.count;
    nox_new_list(vm);
    ObjList *items = AS_LIST(vm->stackTop[-1]);
    nox_new_list(vm);
    ObjList *scratch = AS_LIST(vm->stackTop[-1]);
    // Both copies at once; a list grown item by item may end up with twice
    // the capacity it needs.
    if (!noxLibRoom(vm, (size_t)count * 4 * sizeof(Value))) {
        return 0;
    }
    for (int i = 0; i < count; i++) {
        noxWriteValueArray(vm, &items->items, list->items.values[i]);
        noxWriteValueArray(vm, &scratch->items, NIL_VAL);
    }

    if (!mergeSort(vm, items, scratch, 0, count, hasComparator)) {
        return 0;
    }

    list->items.count = 0;
    for (int i = 0; i < count; i++) {
        noxWriteValueArray(vm, &list->items, items->items.values[i]);
    }
    nox_push_value(vm, 1);
    return 1;
}

// join(list, separator): the string forms of the items, separated.
static int listJoin(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    size_t separatorLength = 0;
    const char *separator = argc >= 2 ? nox_check_string(vm, 2, &separatorLength) : "";
    if (vm->errorState != ERROR_NONE) {
        return 0;
    }

    int count = list->items.count;

    // A list of strings (the usual case) needs no conversions: measure it
    // and copy the parts straight into the result.
    bool allStrings = true;
    size_t total = 0;
    for (int i = 0; i < count; i++) {
        if (!IS_STRING(list->items.values[i])) {
            allStrings = false;
            break;
        }
        total += (size_t)AS_STRING(list->items.values[i])->length + (i > 0 ? separatorLength : 0);
    }
    if (allStrings) {
        if (total > INT_MAX) {
            return nox_error_kind(vm, "overflow", "List too long to join");
        }
        // The list and the separator are arguments, so they stay alive
        // if this allocation collects.
        if (!noxLibRoom(vm, total + 1)) {
            return 0;
        }
        char *joined = ALLOCATE_ARRAY(vm, char, total + 1);
        size_t end = 0;
        for (int i = 0; i < count; i++) {
            if (i > 0) {
                memcpy(joined + end, separator, separatorLength);
                end += separatorLength;
            }
            ObjString *part = AS_STRING(list->items.values[i]);
            memcpy(joined + end, part->chars, (size_t)part->length);
            end += (size_t)part->length;
        }
        joined[total] = '\0';
        noxLibPushValue(vm, OBJ_VAL(noxTakeString(vm, joined, (int)total)));
        return 1;
    }

    // Otherwise stringify every item first (each stays on the stack), then
    // copy.
    if (!nox_check_stack(vm, count + 2)) {
        return nox_error_kind(vm, "overflow", "List too long to join");
    }
    int first = nox_get_top(vm) + 1;
    size_t length = 0;
    for (int i = 0; i < count && i < list->items.count; i++) {
        noxLibPushValue(vm, list->items.values[i]);
        nox_stringify(vm, -1, NULL);
        vm->stackTop[-2] = vm->stackTop[-1];
        vm->stackTop--;
        length += (size_t)AS_STRING(vm->stackTop[-1])->length + (i > 0 ? separatorLength : 0);
    }
    int parts = nox_get_top(vm) - first + 1;

    if (length > INT_MAX) {
        return nox_error_kind(vm, "overflow", "List too long to join");
    }
    if (!noxLibRoom(vm, length + 1)) {
        return 0;
    }
    char *chars = ALLOCATE_ARRAY(vm, char, length + 1);
    size_t at = 0;
    for (int i = 0; i < parts; i++) {
        if (i > 0) {
            memcpy(chars + at, separator, separatorLength);
            at += separatorLength;
        }
        ObjString *part = AS_STRING(noxLibArgument(vm, first + i));
        memcpy(chars + at, part->chars, part->length);
        at += part->length;
    }
    chars[length] = '\0';

    ObjString *result = noxTakeString(vm, chars, (int)length);
    noxLibPushValue(vm, OBJ_VAL(result));
    return 1;
}

static const NoxFunction listFunctions[] = {
    {"push", listPush, 1, -1},
    {"pop", listPop, 1, 1},
    {"insert", listInsert, 3, 3},
    {"remove", listRemove, 2, 2},
    {"concat", listConcat, 2, 2},
    {"reverse", listReverse, 1, 1},
    {"index", listIndex, 2, 2},
    {"copy", listCopy, 1, 1},
    {"clear", listClear, 1, 1},
    {"sort", listSort, 1, 2},
    {"join", listJoin, 1, 2},
    {NULL, NULL, 0, 0},
};

void nox_open_list(NoxVM *vm) {
    nox_new_library(vm, "list", listFunctions);
    nox_register_module(vm, "list");
}
