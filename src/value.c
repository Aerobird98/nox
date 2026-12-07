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

void noxFreeValueArray(VM *vm, ValueArray *array) {
    FREE_ARRAY(vm, Value, array->values, array->capacity);
    noxInitValueArray(array);
}
