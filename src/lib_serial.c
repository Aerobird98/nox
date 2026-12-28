/* The serial module: a whole program state as text and back, with what
   JSON loses kept: objects come back as objects of their classes, a list
   or map held in two places comes back held in both, and cycles are fine.

     serial.encode(value, known, indent)  the value as text
     serial.decode(text, known, older)    the value again */

#include <math.h>
#include <string.h>

#include "lib.h"

static bool serialError(NoxVM *vm, const char *format, const char *name) {
    nox_error_kind(vm, "serial", format, name);
    return false;
}

static ObjString *serialString(NoxVM *vm, const char *chars) {
    return noxCopyString(vm, chars, (int)strlen(chars));
}

// Appends [value] to [list]; false, with an error raised, when out of room.
// [value] may be new: it is kept while the list grows.
static bool serialAppend(NoxVM *vm, ObjList *list, Value value) {
    noxPush(vm, value);
    bool room = noxLibListRoom(vm, list, 1);
    if (room) {
        noxWriteValueArray(vm, &list->items, value);
    }
    noxPop(vm);
    return room;
}

// The field function [name] of the userdata type [tag]; nil if none.
static Value typeFunction(NoxVM *vm, const char *tag, const char *name) {
    ObjMap *fields = noxUserdataFields(vm, tag);
    Value function = NIL_VAL;
    if (fields != NULL) {
        noxMapGet(fields, OBJ_VAL(serialString(vm, name)), &function);
    }
    return function;
}

// Pushes a map [key = text].
static bool pushTagged(NoxVM *vm, const char *key, ObjString *text) {
    noxPush(vm, OBJ_VAL(text));
    noxPush(vm, OBJ_VAL(serialString(vm, key)));
    ObjMap *map = noxNewMap(vm);
    noxPush(vm, OBJ_VAL(map));
    if (!noxMapRoom(vm, map)) {
        return nox_error_kind(vm, "memory", "Out of memory"), false;
    }
    noxMapSet(vm, map, vm->exec.stackTop[-2], vm->exec.stackTop[-3]);
    vm->exec.stackTop[-3] = vm->exec.stackTop[-1];
    vm->exec.stackTop -= 2;
    return true;
}

// [known] maps names to values the program has anyway (its tables of
// static data, say): such a value is written as its name and read back as
// itself, not as a copy. A class is written by its path ("module.Name",
// or its name if a script declared it) and found again by it among the
// classes the program declared, or by name in [known].
//
// The text is JSON: [serial = 1, root = value, nodes = [...]]. Every list,
// map, object and userdata is a node, written once; where it is held the
// text has [n], its place in [nodes]. Numbers, strings, booleans and nil
// are written as they are; `inf`, `-inf` and `nan` as [number = "inf"]
// and the like; a class as [class = "module.Name"]; a known value as
// [known = "name"]. A node is one of
//
//   ["list", item...]
//   ["map", key, value, key, value...]
//   ["object", "module.Class", key, value...]
//   ["userdata", "tag", saved]
//
// A userdata is written as what its type's `save` field function gives for
// it, which has to be plain data (no node of its own), and read back by its
// `load` field function. Functions, fibers, modules and ranges are not
// data; a map with a parent cannot be written either.
//
// Uses the inside of the VM (lib.h), as clone does: the public API cannot
// make an object without running its `init`, and the walk goes in a loop,
// not by recursion, so a long chain cannot overflow the C stack. The JSON
// is written and read by the json module's own functions.

/* Encoding */

// Above the arguments: [ids], each node's original to its number; [nodes],
// the nodes so far; [work], the originals whose nodes are still empty;
// [names], each known value to its name.
enum { SERIAL_IDS = 4,
       SERIAL_NODES = 5,
       SERIAL_WORK = 6,
       SERIAL_NAMES = 7 };

// Pushes what the text holds for [value]: itself, [n] for a node, or a
// tagged map. False, with an error raised, for what cannot be written.
static bool pushEncoded(NoxVM *vm, Value value) {
    if (IS_NUMBER(value)) {
        double number = AS_NUMBER(value);
        if (isnan(number) || isinf(number)) {
            return pushTagged(vm, "number", serialString(vm, isnan(number) ? "nan" : number > 0 ? "inf"
                                                                                          : "-inf"));
        }
        noxPush(vm, value);
        return true;
    }
    if (!IS_OBJ(value) || IS_STRING(value)) {
        noxPush(vm, value);
        return true;
    }
    Value name;
    if (noxMapGet(AS_MAP(noxLibArgument(vm, SERIAL_NAMES)), value, &name)) {
        return pushTagged(vm, "known", AS_STRING(name));
    }
    if (IS_MAP(value)) {
        ObjMap *map = AS_MAP(value);
        if (map->kind == MAP_CLASS) {
            return pushTagged(vm, "class", ((ObjClass *)map)->path);
        }
        if (map->kind == MAP_MODULE) {
            return serialError(vm, "Cannot write %s", "a module");
        }
        if (map->kind == MAP_PLAIN && map->parent != NULL) {
            return serialError(vm, "Cannot write %s", "a map with a parent");
        }
    } else if (!IS_LIST(value) && !IS_USERDATA(value)) {
        noxPush(vm, value);
        const char *type = noxKindName(vm, -1);
        noxPop(vm);
        return serialError(vm, "Cannot write a %s", type);
    }

    ObjMap *ids = AS_MAP(noxLibArgument(vm, SERIAL_IDS));
    Value id;
    if (!noxMapGet(ids, value, &id)) {
        ObjList *nodes = AS_LIST(noxLibArgument(vm, SERIAL_NODES));
        id = NUMBER_VAL(nodes->items.count);
        if (ids->entryCount == ids->entryCapacity && !noxMapRoom(vm, ids)) {
            return nox_error_kind(vm, "memory", "Out of memory"), false;
        }
        noxMapSet(vm, ids, value, id);
        if (!serialAppend(vm, nodes, NIL_VAL) || !serialAppend(vm, AS_LIST(noxLibArgument(vm, SERIAL_WORK)), value)) {
            return false;
        }
    }
    ObjList *reference = noxNewList(vm);
    noxPush(vm, OBJ_VAL(reference));
    return serialAppend(vm, reference, id);
}

// Appends what the text holds for [value] to the list on top of the stack.
static bool appendEncoded(NoxVM *vm, Value value) {
    if (!pushEncoded(vm, value)) {
        return false;
    }
    bool ok = serialAppend(vm, AS_LIST(vm->exec.stackTop[-2]), vm->exec.stackTop[-1]);
    noxPop(vm);
    return ok;
}

// Makes the node of [original], number [id].
static bool encodeNode(NoxVM *vm, Value original, int id) {
    noxPush(vm, OBJ_VAL(noxNewList(vm)));
    if (IS_USERDATA(original)) {
        const char *tag = AS_USERDATA(original)->tag;
        Value save = typeFunction(vm, tag, "save");
        if (IS_NIL(save)) {
            return serialError(vm, "A userdata '%s' has no save function", tag == NULL ? "?" : tag);
        }
        if (!serialAppend(vm, AS_LIST(vm->exec.stackTop[-1]), OBJ_VAL(serialString(vm, "userdata"))) ||
            !serialAppend(vm, AS_LIST(vm->exec.stackTop[-1]), OBJ_VAL(serialString(vm, tag)))) {
            return false;
        }
        noxPush(vm, save);
        noxPush(vm, original);
        if (nox_call(vm, 1) != NOX_OK) {
            return false;
        }
        bool ok = serialAppend(vm, AS_LIST(vm->exec.stackTop[-2]), vm->exec.stackTop[-1]);
        noxPop(vm);
        if (!ok) {
            return false;
        }
    } else if (IS_LIST(original)) {
        if (!serialAppend(vm, AS_LIST(vm->exec.stackTop[-1]), OBJ_VAL(serialString(vm, "list")))) {
            return false;
        }
        // The list may grow while it is written, if a save function adds
        // to it; its length is read anew each time.
        for (int i = 0; i < AS_LIST(original)->items.count; i++) {
            if (!appendEncoded(vm, AS_LIST(original)->items.values[i])) {
                return false;
            }
        }
    } else {
        ObjMap *map = AS_MAP(original);
        bool object = map->kind == MAP_OBJECT;
        if (!serialAppend(vm, AS_LIST(vm->exec.stackTop[-1]), OBJ_VAL(serialString(vm, object ? "object" : "map")))) {
            return false;
        }
        if (object && !serialAppend(vm, AS_LIST(vm->exec.stackTop[-1]), OBJ_VAL(((ObjClass *)map->parent)->path))) {
            return false;
        }
        int position = 0;
        Value key, value;
        while (noxMapNext(AS_MAP(original), &position, &key, &value)) {
            if (!appendEncoded(vm, key) || !appendEncoded(vm, value)) {
                return false;
            }
        }
    }
    ObjList *nodes = AS_LIST(noxLibArgument(vm, SERIAL_NODES));
    noxBarrier(vm, vm->exec.stackTop[-1]);
    nodes->items.values[id] = vm->exec.stackTop[-1];
    noxPop(vm);
    return true;
}

// Pushes the map from each value in the known argument (a string key of
// its) to its key: those the text holds by name.
static bool pushNames(NoxVM *vm) {
    nox_new_map(vm);
    Value known = noxLibArgument(vm, 2);
    if (IS_NIL(known)) {
        return true;
    }
    if (!IS_MAP(known)) {
        return serialError(vm, "%s must be a map", "Known values");
    }
    int position = 0;
    Value key, value;
    while (noxMapNext(AS_MAP(known), &position, &key, &value)) {
        if (!IS_STRING(key)) {
            return serialError(vm, "%s must be named by strings", "Known values");
        }
        ObjMap *names = AS_MAP(vm->exec.stackTop[-1]);
        if (IS_OBJ(value) && !IS_STRING(value)) {
            if (names->entryCount == names->entryCapacity && !noxMapRoom(vm, names)) {
                return nox_error_kind(vm, "memory", "Out of memory"), false;
            }
            noxMapSet(vm, names, value, key);
        }
    }
    return true;
}

// encode(value, known, indent) is the value as text; [known] as above,
// [indent] as in json.encode.
static int serialEncode(NoxVM *vm, int argc) {
    (void)argc;
    nox_set_top(vm, 3);
    nox_new_map(vm);   // SERIAL_IDS
    nox_new_list(vm);  // SERIAL_NODES
    nox_new_list(vm);  // SERIAL_WORK
    if (!pushNames(vm)) {
        return 0;
    }  // SERIAL_NAMES

    if (!pushEncoded(vm, noxLibArgument(vm, 1))) {
        return 0;
    }
    int done = 0;
    while (done < AS_LIST(noxLibArgument(vm, SERIAL_WORK))->items.count) {
        Value original = AS_LIST(noxLibArgument(vm, SERIAL_WORK))->items.values[done];
        if (!encodeNode(vm, original, done)) {
            return 0;
        }
        done++;
    }

    // [serial = 1, root = ..., nodes = [...]], then its JSON.
    nox_new_map(vm);
    nox_push_number(vm, 1);
    nox_set_field(vm, -2, "serial");
    nox_push_value(vm, -2);
    nox_set_field(vm, -2, "root");
    nox_push_value(vm, SERIAL_NODES);
    nox_set_field(vm, -2, "nodes");
    nox_push_cfunction(vm, noxLibJsonEncode, "encode");
    nox_push_value(vm, -2);
    nox_push_value(vm, 3);
    return nox_call(vm, 2) == NOX_OK;
}

/* Decoding */

// Above the arguments: [data], the JSON as read; [made], each node's value.
enum { SERIAL_DATA = 4,
       SERIAL_MADE = 5 };

static bool notSerial(NoxVM *vm, const char *what) {
    return serialError(vm, "Not serial text: %s", what);
}

static bool otherFields(NoxVM *vm, ObjClass *klass) {
    return serialError(vm, "An object of '%s' has other fields than its class has now", klass->path->chars);
}

static ObjList *nodeList(NoxVM *vm) {
    Value nodes = NIL_VAL;
    noxMapGet(AS_MAP(noxLibArgument(vm, SERIAL_DATA)), OBJ_VAL(serialString(vm, "nodes")), &nodes);
    return AS_LIST(nodes);
}

// Whether [string] is [text].
static bool serialIs(ObjString *string, const char *text) {
    return (size_t)string->length == strlen(text) && memcmp(string->chars, text, (size_t)string->length) == 0;
}

// The string at [index] of [node], or NULL.
static ObjString *nodeString(ObjList *node, int index) {
    if (index >= node->items.count || !IS_STRING(node->items.values[index])) {
        return NULL;
    }
    return AS_STRING(node->items.values[index]);
}

// The value the known argument names [name].
static bool findKnown(NoxVM *vm, ObjString *name, Value *result) {
    Value known = noxLibArgument(vm, 2);
    return IS_MAP(known) && noxMapGet(AS_MAP(known), OBJ_VAL(name), result);
}

// The class at the path [name]: a class the known argument names so, or
// else the last one declared there.
static bool findClass(NoxVM *vm, ObjString *name, Value *result) {
    if (findKnown(vm, name, result) && IS_MAP(*result) && AS_MAP(*result)->kind == MAP_CLASS) {
        return true;
    }
    if (!noxTableGet(&vm->classes, name, result)) {
        return serialError(vm, "No class '%s' declared", noxCString(vm, name));
    }
    return true;
}

// The value the text means by [value].
static bool decodeValue(NoxVM *vm, Value value, Value *result) {
    if (IS_LIST(value)) {
        ObjList *reference = AS_LIST(value);
        ObjList *made = AS_LIST(noxLibArgument(vm, SERIAL_MADE));
        double id = reference->items.count == 1 && IS_NUMBER(reference->items.values[0]) ? AS_NUMBER(reference->items.values[0]) : -1;
        if (id < 0 || id >= made->items.count || id != (int)id) {
            return notSerial(vm, "a bad node number");
        }
        *result = made->items.values[(int)id];
        return true;
    }
    if (IS_MAP(value)) {
        Value text;
        ObjMap *map = AS_MAP(value);
        if (map->live == 1 && noxMapGet(map, OBJ_VAL(serialString(vm, "class")), &text) && IS_STRING(text)) {
            return findClass(vm, AS_STRING(text), result);
        }
        if (map->live == 1 && noxMapGet(map, OBJ_VAL(serialString(vm, "known")), &text) && IS_STRING(text)) {
            if (!findKnown(vm, AS_STRING(text), result)) {
                return serialError(vm, "No known value '%s' given", noxCString(vm, AS_STRING(text)));
            }
            return true;
        }
        if (map->live == 1 && noxMapGet(map, OBJ_VAL(serialString(vm, "number")), &text) && IS_STRING(text)) {
            ObjString *name = AS_STRING(text);
            if (serialIs(name, "inf") || serialIs(name, "-inf") || serialIs(name, "nan")) {
                *result = NUMBER_VAL(serialIs(name, "nan") ? NAN : serialIs(name, "inf") ? INFINITY
                                                                             : -INFINITY);
                return true;
            }
        }
        return notSerial(vm, "a bad value");
    }
    *result = value;
    return true;
}

// Makes the value of [node], empty for a container.
static bool makeNode(NoxVM *vm, ObjList *node) {
    ObjString *kind = nodeString(node, 0);
    if (kind == NULL) {
        return notSerial(vm, "a node without its kind");
    }
    if (serialIs(kind, "list")) {
        noxPush(vm, OBJ_VAL(noxNewList(vm)));
        return true;
    }
    if (serialIs(kind, "map")) {
        noxPush(vm, OBJ_VAL(noxNewMap(vm)));
        return true;
    }
    if (serialIs(kind, "object")) {
        ObjString *name = nodeString(node, 1);
        Value klass;
        if (name == NULL) {
            return notSerial(vm, "an object without its class");
        }
        if (!findClass(vm, name, &klass)) {
            return false;
        }
        noxPush(vm, OBJ_VAL(noxNewEmptyObject(vm, (ObjClass *)AS_MAP(klass))));
        return true;
    }
    if (serialIs(kind, "userdata")) {
        ObjString *tag = nodeString(node, 1);
        if (tag == NULL || node->items.count != 3) {
            return notSerial(vm, "a bad userdata");
        }
        Value load = typeFunction(vm, noxCString(vm, tag), "load");
        if (IS_NIL(load)) {
            return serialError(vm, "A userdata '%s' has no load function", noxCString(vm, tag));
        }
        noxPush(vm, load);
        noxPush(vm, node->items.values[2]);
        return nox_call(vm, 1) == NOX_OK;
    }
    return notSerial(vm, "a node of unknown kind");
}

// Whether [node] has the fields of [klass], each in its place (the VM finds
// a field by its place: see OP_GET_FIELD).
static bool sameFields(ObjClass *klass, ObjList *node) {
    ObjMap *fields = klass->fields;
    bool same = node->items.count == 2 + 2 * fields->entryCount;
    for (int i = 0; same && i < fields->entryCount; i++) {
        same = noxValuesEqual(fields->entries[i].key, node->items.values[2 + 2 * i]);
    }
    return same;
}

// Gives an empty [object] the fields of its class, as a new one has them
// before its `init` runs.
static bool startFields(NoxVM *vm, ObjMap *object) {
    ObjClass *klass = (ObjClass *)object->parent;
    noxMapCopyEntries(vm, object, klass->fields);
    for (int i = 0; i < klass->initializers.count; i++) {
        noxPush(vm, klass->initializers.values[i]);
        noxPush(vm, OBJ_VAL(object));
        if (nox_call(vm, 1) != NOX_OK) {  // (It leaves nothing: see OP_FIELDS_END.)
            return false;
        }
    }
    return true;
}

// Fills the container made for [node].
static bool fillNode(NoxVM *vm, ObjList *node, Value made) {
    if (IS_LIST(made)) {
        for (int i = 1; i < node->items.count; i++) {
            Value item;
            if (!decodeValue(vm, node->items.values[i], &item) || !serialAppend(vm, AS_LIST(made), item)) {
                return false;
            }
        }
        return true;
    }
    if (!IS_MAP(made)) {
        return true;
    }
    ObjMap *map = AS_MAP(made);
    int start = map->kind == MAP_OBJECT ? 2 : 1;
    if ((node->items.count - start) % 2 != 0) {
        return notSerial(vm, "a key without its value");
    }
    // Text with other fields was written when the class was another, and is
    // no object of this one; but if the program takes such, it is a new
    // object with what they have in common.
    bool older = map->kind == MAP_OBJECT && !sameFields((ObjClass *)map->parent, node);
    if (older && !nox_to_bool(vm, 3)) {
        return otherFields(vm, (ObjClass *)map->parent);
    }
    if (older && !startFields(vm, map)) {
        return false;
    }
    for (int i = start; i < node->items.count; i += 2) {
        Value key, value;
        if (!decodeValue(vm, node->items.values[i], &key) || !decodeValue(vm, node->items.values[i + 1], &value)) {
            return false;
        }
        if (!noxIsValidMapKey(key)) {
            return notSerial(vm, "a bad key");
        }
        if (older) {
            noxMapReplace(vm, map, key, value);
            continue;
        }
        if (map->entryCount == map->entryCapacity && !noxMapRoom(vm, map)) {
            return nox_error_kind(vm, "memory", "Out of memory"), false;
        }
        // An object keeps a field that is nil; a map has no such key.
        if (map->kind == MAP_OBJECT) {
            noxMapAdd(vm, map, key, value);
        } else {
            noxMapSet(vm, map, key, value);
        }
    }
    return true;
}

// decode(text, known, older) is the value the text describes.
static int serialDecode(NoxVM *vm, int argc) {
    (void)argc;
    nox_set_top(vm, 3);
    if (!IS_NIL(noxLibArgument(vm, 2)) && !IS_MAP(noxLibArgument(vm, 2))) {
        return serialError(vm, "%s must be a map", "Known values");
    }
    nox_push_cfunction(vm, noxLibJsonDecode, "decode");
    nox_push_value(vm, 1);
    if (nox_call(vm, 1) != NOX_OK) {
        return 0;
    }  // SERIAL_DATA
    nox_new_list(vm);  // SERIAL_MADE

    Value data = noxLibArgument(vm, SERIAL_DATA);
    Value version = NIL_VAL, nodes = NIL_VAL;
    if (!IS_MAP(data) || !noxMapGet(AS_MAP(data), OBJ_VAL(serialString(vm, "serial")), &version) ||
        !noxMapGet(AS_MAP(data), OBJ_VAL(serialString(vm, "nodes")), &nodes) || !IS_LIST(nodes)) {
        return notSerial(vm, "no serial, root or nodes");
    }
    if (!IS_NUMBER(version) || AS_NUMBER(version) != 1) {
        return notSerial(vm, "a version other than 1");
    }

    for (int i = 0; i < nodeList(vm)->items.count; i++) {
        Value node = nodeList(vm)->items.values[i];
        if (!IS_LIST(node)) {
            return notSerial(vm, "a node that is not a list");
        }
        if (!makeNode(vm, AS_LIST(node))) {
            return 0;
        }
        bool ok = serialAppend(vm, AS_LIST(noxLibArgument(vm, SERIAL_MADE)), vm->exec.stackTop[-1]);
        noxPop(vm);
        if (!ok) {
            return 0;
        }
    }
    for (int i = 0; i < nodeList(vm)->items.count; i++) {
        if (!fillNode(vm, AS_LIST(nodeList(vm)->items.values[i]), AS_LIST(noxLibArgument(vm, SERIAL_MADE))->items.values[i])) {
            return 0;
        }
    }

    Value root = NIL_VAL, result;
    noxMapGet(AS_MAP(data), OBJ_VAL(serialString(vm, "root")), &root);
    if (!decodeValue(vm, root, &result)) {
        return 0;
    }
    noxPush(vm, result);
    return 1;
}

static const NoxFunction serialFunctions[] = {
    {"encode", serialEncode, 1, 3},
    {"decode", serialDecode, 1, 3},
    {NULL, NULL, 0, 0},
};

void nox_open_serial(NoxVM *vm) {
    nox_new_library(vm, "serial", serialFunctions);
    nox_register_module(vm, "serial");
}
