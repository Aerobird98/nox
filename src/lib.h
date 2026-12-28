#ifndef nox_lib_h
#define nox_lib_h

// What the library modules that work inside the VM (lib_std.c,
// lib_string.c, lib_list.c, lib_map.c) share. The smallest helpers are
// inline: they run on every call of a library function.

#include "memory.h"
#include "vm.h"

// Argument [arg] as a value; nil when it was not given.
static inline Value noxLibArgument(NoxVM *vm, int arg) {
    Value *slot = vm->exec.stack + vm->exec.apiStart + arg - 1;
    return arg > 0 && slot < vm->exec.stackTop ? *slot : NIL_VAL;
}

static inline void noxLibPushValue(NoxVM *vm, Value value) {
    noxPush(vm, value);
}

// Resolves a possibly negative position against [count], clamped to
// [0, count]: the convention of slices.
static inline int noxLibClampPosition(int position, int count) {
    if (position < 0) {
        position += count;
    }
    if (position < 0) {
        return 0;
    }
    return position > count ? count : position;
}

// Whether there is room for [bytes] more, for [extra] more items in a list,
// for one more entry in a map. False with an error raised: a large result is
// checked like this before it is built (see memory.c).
bool noxLibRoom(NoxVM *vm, size_t bytes);
bool noxLibListRoom(NoxVM *vm, ObjList *list, int extra);
bool noxLibMapRoom(NoxVM *vm, ObjMap *map);
// Ends the text and gives it as the result of a function: 1, or 0 with an
// error raised if it failed.
int noxLibPushText(TextBuffer *text);
// The argument, or NULL with an error raised if it is not of that type. A
// string is taken as it is: nox_check_string gives it an end for C, which
// can cost a copy and does cost its room to grow in place.
ObjString *noxLibCheckString(NoxVM *vm, int arg);
ObjList *noxLibCheckList(NoxVM *vm, int arg);
ObjMap *noxLibCheckMap(NoxVM *vm, int arg);
bool noxLibCheckInteger(NoxVM *vm, int arg, int *result);
bool noxLibOptInteger(NoxVM *vm, int arg, int fallback, int *result);

// Makes each of the functions a global that no script can change.
void noxLibGlobals(NoxVM *vm, const NoxFunction *functions);
// The globals clone(value, known) and same(a, b) (lib_clone.c, lib_same.c).
int noxLibClone(NoxVM *vm, int argc);
int noxLibSame(NoxVM *vm, int argc);
// json.encode and json.decode, which serial writes and reads with.
int noxLibJsonEncode(NoxVM *vm, int argc);
int noxLibJsonDecode(NoxVM *vm, int argc);

#endif
