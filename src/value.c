#include "value.h"

#include "memory.h"
#include "vm.h"

void noxWriteValueArray(VM *vm, ValueArray *array, Value value) {
    *ADD(vm, Value, *array) = value;
    // The array may belong to an object the collector has already looked at.
    noxBarrier(vm, value);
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
