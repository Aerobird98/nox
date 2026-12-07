#include "value.h"

#include "memory.h"
#include "vm.h"

void noxInitValueArray(ValueArray *array) {
    array->values = NULL;
    array->capacity = 0;
    array->count = 0;
}

void noxWriteValueArray(VM *vm, ValueArray *array, Value value) {
    if (array->capacity < array->count + 1) {
        int oldCapacity = array->capacity;
        array->capacity = GROW_CAPACITY(oldCapacity);

        array->values = GROW_ARRAY(vm, Value, array->values, oldCapacity, array->capacity);
    }

    // The array may belong to an object the collector has already looked at.
    noxBarrier(vm, value);
    array->values[array->count] = value;
    array->count++;
}

bool noxValueArrayRoom(VM *vm, ValueArray *array, int extra) {
    int64_t needed = (int64_t)array->count + extra;
    if (needed <= array->capacity) {
        return true;
    }

    int64_t capacity = array->capacity;
    while (capacity < needed) {
        capacity = GROW_CAPACITY(capacity);
    }
    return capacity <= INT32_MAX && noxCanAllocate(vm, (size_t)capacity * sizeof(Value));
}

void noxFreeValueArray(VM *vm, ValueArray *array) {
    FREE_ARRAY(vm, Value, array->values, array->capacity);
    noxInitValueArray(array);
}
