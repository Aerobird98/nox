/* The list module: adding, removing, finding, sorting and joining the items of
   lists; also the methods of lists (`items->push(1)`).

   Uses the inside of the VM (lib.h): sorting and copying work on the
   items in place, where the public API would move each one through the
   stack. */

#include <limits.h>
#include <math.h>
#include <string.h>

#include "error.h"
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

// pop(list): removes and returns the last item; an error when empty.
static int listPop(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    if (list->items.count == 0) {
        // As remove(list, -1) would: nil could be an item, so it says nothing.
        return nox_error_kind(vm, "index", "Cannot pop from an empty list");
    }
    noxLibPushValue(vm, list->items.values[--list->items.count]);
    return 1;
}

// The place that the argument at [index] names in a list whose places go up
// to [last], counted from the end when it is below zero; -1 with an error
// raised for any other.
static int checkPlace(NoxVM *vm, int index, const ObjList *list, int last) {
    int given;
    if (!noxLibCheckInteger(vm, index, &given)) {
        return -1;
    }
    int position = given < 0 ? given + list->items.count : given;
    if (position < 0 || position > last) {
        nox_error_kind(vm, "index", "List index %d out of bounds (length %d)", given, list->items.count);
        return -1;
    }
    return position;
}

// insert(list, position, value): inserts before position (#list appends).
static int listInsert(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    int position = list != NULL ? checkPlace(vm, 2, list, list->items.count) : -1;
    if (position < 0 || !noxLibListRoom(vm, list, 1)) {
        return 0;
    }
    noxListInsert(vm, list, position, noxLibArgument(vm, 3));
    nox_push_value(vm, 1);
    return 1;
}

// remove(list, position): removes and returns the item at position.
static int listRemove(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    int position = list != NULL ? checkPlace(vm, 2, list, list->items.count - 1) : -1;
    if (position < 0) {
        return 0;
    }
    noxLibPushValue(vm, list->items.values[position]);
    noxListRemove(list, position);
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

// find(list, value, start): the position of the first item at or after
// start that is == value, or nil; the same as string.find for a string.
static int listFind(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    int start;
    if (list == NULL || !noxLibOptInteger(vm, 3, 0, &start)) {
        return 0;
    }
    int index = noxFindInList(vm, list, noxLibArgument(vm, 2), noxLibClampPosition(start, list->items.count));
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
    ObjList *result = AS_LIST(vm->exec.stackTop[-1]);
    if (!noxLibListRoom(vm, result, list->items.count)) {
        return 0;
    }
    for (int i = 0; i < list->items.count; i++) {
        noxWriteValueArray(vm, &result->items, list->items.values[i]);
    }
    return 1;
}

// Calls the function at argument 2 with [item], and leaves what it gives on
// the stack; false with an error raised where that fails.
static bool askOf(NoxVM *vm, Value item) {
    nox_push_value(vm, 2);
    noxLibPushValue(vm, item);
    return nox_call(vm, 1) == NOX_OK;
}

// first(list, fits): the first item that fits(item) holds for, the first of
// all where `fits` is left out; nil where there is none.
static int listFirst(NoxVM *vm, int argc) {
    ObjList *list = noxLibCheckList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    bool any = argc < 2 || nox_is_nil(vm, 2);

    // The function may change the list as it is asked, so its length is read
    // each time, and the item it is asked of stays on the stack.
    for (int i = 0; i < list->items.count; i++) {
        noxLibPushValue(vm, list->items.values[i]);
        if (any) {
            return 1;
        }
        if (!askOf(vm, vm->exec.stackTop[-1])) {
            return 0;
        }
        bool fits = nox_to_bool(vm, -1);
        nox_pop(vm, 1);
        if (fits) {
            return 1;
        }
        nox_pop(vm, 1);
    }
    nox_push_nil(vm);
    return 1;
}

// Whether a goes before b by the `<` of the language: 1 or 0, or -1 with an
// error raised, which says what to write where such items are [sorted].
static int lessThan(NoxVM *vm, Value a, Value b, bool sorted) {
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
    const char *left = noxKindName(vm, -2);
    const char *right = noxKindName(vm, -1);
    if (sorted && ((IS_LIST(a) && IS_LIST(b)) || (IS_MAP(a) && IS_MAP(b)))) {
        const char *of = IS_LIST(a) ? "[0]" : ".x";
        nox_error_kind(vm, "type", "Cannot compare %s with %s" NOX_WRITE("list->sort(fun(a, b) { a%s < b%s })"), left, right, of, of);
    } else {
        nox_error_kind(vm, "type", "Cannot compare %s with %s", left, right);
    }
    return -1;
}

// The item with the least, or the [most], by(item); the first of equals, and
// nil where there is none. An item that `by` gives nil for is passed over.
static int extreme(NoxVM *vm, bool most) {
    ObjList *list = noxLibCheckList(vm, 1);
    if (list == NULL) {
        return 0;
    }

    // The best item so far and what `by` gave for it, over them the next.
    nox_push_nil(vm);
    nox_push_nil(vm);
    for (int i = 0; i < list->items.count; i++) {
        noxLibPushValue(vm, list->items.values[i]);
        if (!askOf(vm, vm->exec.stackTop[-1])) {
            return 0;
        }
        Value key = vm->exec.stackTop[-1];
        Value best = vm->exec.stackTop[-3];
        int better = !IS_NIL(key);
        if (better && !IS_NIL(best)) {
            better = most ? lessThan(vm, best, key, false) : lessThan(vm, key, best, false);
        }
        if (better < 0) {
            return 0;
        }
        if (better) {
            vm->exec.stackTop[-4] = vm->exec.stackTop[-2];
            vm->exec.stackTop[-3] = key;
        }
        nox_pop(vm, 2);
    }
    nox_pop(vm, 1);
    return 1;
}

// least(list, by), most(list, by): the item with the smallest or the
// greatest by(item).
static int listLeast(NoxVM *vm, int argc) {
    return extreme(vm, false);
}

static int listMost(NoxVM *vm, int argc) {
    return extreme(vm, true);
}

// Whether a goes before b: by the comparator at argument 2, if there is one;
// 1 or 0, or -1 with an error raised.
static int goesBefore(NoxVM *vm, Value a, Value b, bool hasComparator) {
    if (!hasComparator) {
        return lessThan(vm, a, b, true);
    }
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
        int less = goesBefore(vm, items->items.values[j], items->items.values[i], hasComparator);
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
    ObjList *items = AS_LIST(vm->exec.stackTop[-1]);
    nox_new_list(vm);
    ObjList *scratch = AS_LIST(vm->exec.stackTop[-1]);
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
    ObjString *separator = argc >= 2 ? noxLibCheckString(vm, 2) : NULL;
    if (nox_has_error(vm)) {
        return 0;
    }
    TextBuffer text = noxTextStart(vm);
    for (int i = 0; i < list->items.count; i++) {
        if (i > 0 && separator != NULL) {
            noxTextAppend(&text, separator->chars, separator->length);
        }
        Value item = list->items.values[i];
        if (IS_STRING(item)) {
            noxTextAppend(&text, AS_STRING(item)->chars, AS_STRING(item)->length);
        } else {
            noxTextAppendValue(&text, item);
        }
    }
    return noxLibPushText(&text);
}

static const NoxFunction listFunctions[] = {
    {"push", listPush, 1, -1},
    {"pop", listPop, 1, 1},
    {"insert", listInsert, 3, 3},
    {"remove", listRemove, 2, 2},
    {"reverse", listReverse, 1, 1},
    {"find", listFind, 2, 3},
    {"first", listFirst, 1, 2},
    {"least", listLeast, 2, 2},
    {"most", listMost, 2, 2},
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
