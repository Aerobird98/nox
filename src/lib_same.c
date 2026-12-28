/* same(a, b): whether two values hold the same, all the way down as clone
   copies: `same(state, clone(state))` is true. */

#include "lib.h"

// The VM stack holds, above the arguments, [taken]: a map from the lists,
// maps and objects found on one side to those they are taken to be the same
// as on the other. It is also the list of the pairs that are still to be
// compared, and is made for the first pair that lies inside another, so that
// two flat lists are compared without it.
enum { SAME_TAKEN = 3 };

// What two values are to one another. ALIKE: they are lists, maps or objects
// that hold as much, and what they hold decides.
typedef enum { FAILED = -1,
               DIFFERENT,
               SAME,
               ALIKE } Answer;

static bool isNaN(Value value) {
    return IS_NUMBER(value) && AS_NUMBER(value) != AS_NUMBER(value);
}

// Whatever `==` calls equal is the same, and a type with an `==` of its own
// has the last word on its values.
static Answer look(NoxVM *vm, Value a, Value b) {
    if (noxValuesEqual(a, b) || (isNaN(a) && isNaN(b))) {
        return SAME;
    }
    int equal = noxAskEqual(vm, a, b);
    if (equal != -2) {
        return (Answer)equal;
    }
    if (IS_LIST(a) && IS_LIST(b)) {
        return AS_LIST(a)->items.count == AS_LIST(b)->items.count ? ALIKE : DIFFERENT;
    }
    if (!IS_MAP(a) || !IS_MAP(b)) {
        return DIFFERENT;
    }
    // A class or a module is only itself. The parent of an object is its class.
    const ObjMap *one = AS_MAP(a);
    const ObjMap *other = AS_MAP(b);
    bool data = one->kind == MAP_PLAIN || one->kind == MAP_OBJECT;
    return data && one->kind == other->kind && one->parent == other->parent && one->live == other->live ? ALIKE : DIFFERENT;
}

// The last of what [value] is taken to be the same as, one after another.
// The way there is made half as long for the next search.
static Value lastOf(NoxVM *vm, ObjMap *taken, Value value) {
    Value next, beyond;
    while (noxMapGet(taken, value, &next)) {
        if (noxMapGet(taken, next, &beyond)) {
            noxMapReplace(vm, taken, value, beyond);
        }
        value = next;
    }
    return value;
}

// Compares two values that are held in the same place. Those that are alike
// are taken to be the same, and what they hold is compared later: if that
// differs the answer to the whole question is no, whatever was taken for
// granted until then. So a cycle ends, and what is held in many places is
// compared once.
static Answer compare(NoxVM *vm, Value a, Value b) {
    Answer answer = look(vm, a, b);
    if (answer != ALIKE) {
        return answer;
    }
    Value *slot = noxApiSlot(vm, SAME_TAKEN);
    if (IS_NIL(*slot)) {
        *slot = OBJ_VAL(noxNewMap(vm));
    }
    ObjMap *taken = AS_MAP(*slot);
    a = lastOf(vm, taken, a);
    b = lastOf(vm, taken, b);
    if (noxValuesEqual(a, b)) {
        return SAME;
    }
    if (taken->entryCount == taken->entryCapacity && !noxMapRoom(vm, taken)) {
        return nox_error_kind(vm, "memory", "Out of memory"), FAILED;
    }
    noxMapAdd(vm, taken, a, b);
    return SAME;
}

// Compares what two values that are alike hold. An `==` of a script may
// change them meanwhile, so nothing of them is kept across a comparison.
static Answer compareInside(NoxVM *vm, Value a, Value b) {
    Answer answer = SAME;
    if (IS_LIST(a)) {
        for (int i = 0; answer == SAME && i < AS_LIST(a)->items.count && i < AS_LIST(b)->items.count; i++) {
            answer = compare(vm, AS_LIST(a)->items.values[i], AS_LIST(b)->items.values[i]);
        }
        return answer;
    }
    int position = 0;
    int otherPosition = 0;
    Value key, value, otherKey, otherValue;
    while (answer == SAME && noxMapNext(AS_MAP(a), &position, &key, &value)) {
        if (noxMapGet(AS_MAP(b), key, &otherValue)) {
            answer = compare(vm, value, otherValue);
            continue;
        }
        // A list or an object is found as a key only by itself. What a copy
        // has instead is the next key that is not in [a].
        do {
            if (!noxMapNext(AS_MAP(b), &otherPosition, &otherKey, &otherValue)) {
                return DIFFERENT;
            }
        } while (noxMapFindPosition(AS_MAP(a), otherKey) >= 0);
        noxPush(vm, value);
        noxPush(vm, otherValue);
        answer = compare(vm, key, otherKey);
        if (answer == SAME) {
            answer = compare(vm, value, otherValue);
        }
        nox_pop(vm, 2);
    }
    return answer;
}

int noxLibSame(NoxVM *vm, int argc) {
    (void)argc;
    nox_set_top(vm, SAME_TAKEN);
    Value a = noxLibArgument(vm, 1);
    Value b = noxLibArgument(vm, 2);
    Answer answer = look(vm, a, b);
    if (answer == ALIKE) {
        answer = compareInside(vm, a, b);
        // The pairs found on the way join at the end.
        int position = 0;
        while (answer == SAME && !IS_NIL(noxLibArgument(vm, SAME_TAKEN)) &&
               noxMapNext(AS_MAP(noxLibArgument(vm, SAME_TAKEN)), &position, &a, &b)) {
            answer = compareInside(vm, a, b);
        }
    }
    if (answer == FAILED) {
        return 0;
    }
    nox_push_bool(vm, answer == SAME);
    return 1;
}
