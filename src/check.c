// nox_check: what can be told about a program without running it.
//
// The compiler already knows nearly all of it as it goes. A check has it
// compile the script and then every module the script imports, and
// collects what the compiler tells it (check.h). What needs the whole
// program is reported at the end. Everything here is plain C data, not
// objects of the VM, so nothing of it has to be kept from the collector.

#include "check.h"

#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>

#include "compiler.h"
#include "map.h"
#include "memory.h"
#include "object.h"
#include "vm.h"

typedef enum eUnitState {
    UNIT_WAITING,  // Imported by something; not compiled yet.
    UNIT_COMPILED,
    UNIT_FAILED,   // Has syntax errors, or its source is not to be had.
    UNIT_BUILT_IN  // Registered with the VM: its value is there to ask.
} UnitState;

typedef struct sCheckName Name;

// A field of a module that a script reads or assigns to.
typedef struct sMember {
    int unit;  // The module.
    Name field;
    CheckPlace place;
    bool isWrite;
    int args;  // A call with so many arguments; -1: not a call.
} Member;

typedef struct sGlobalUse {
    int slot;
    CheckPlace place;
} GlobalUse;

// A key of the map a module returns, and where it is written.
typedef struct sExport {
    Name name;
    CheckPlace place;
    Name value;  // The variable it gives out, if its value is one alone.
    bool named;
} Export;

typedef enum eNameKind {
    NAME_LOCAL,   // A variable declared in the same script.
    NAME_GLOBAL,  // A global variable, declared where the program says.
    NAME_MODULE   // A module.
} NameKind;

// `self.name` in a method of a class.
typedef struct sSelfUse {
    Name name;
    CheckPlace place;
    int args;  // A call of it with self and so many more; -1: not a call.
} SelfUse;

// A field of a class (arity -1), or a function and how many parameters
// it takes.
typedef struct sClassMember {
    Name name;
    int arity;
    int defaults;  // How many of its last parameters a call may leave out.
} ClassMember;

// A class of the program, what it inherits from, what it has, and what
// its methods ask of self.
typedef struct sClassInfo {
    int unit;
    Name name;
    CheckPlace declared;
    bool inherits;
    int parentUnit;  // A unit, NOX_CHECK_SAME_SCRIPT or NOX_CHECK_UNKNOWN.
    Name parent;
    CheckPlace parentPlace;
    ClassMember *members;
    int memberCount;
    int memberCapacity;
    SelfUse *uses;
    int useCount;
    int useCapacity;
} ClassInfo;

// A name for nox_check_names (the members of each unit are names too).
typedef struct sNameUse {
    NameKind kind;
    int scopeEnd;
    int unit;
    CheckPlace place;
    CheckPlace declared;  // NAME_LOCAL.
    int target;           // NAME_GLOBAL: the slot; NAME_MODULE: the unit.
    int module;           // The unit an import binds it to, or -1.
    bool fixed;
} NameUse;

// A function declared with `fun`.
typedef struct sFunctionInfo {
    int unit;
    int offset;  // Of its name.
    int slot;    // Its global variable; -1: a local one.
    bool top;    // At the top level of its script or module.
    Name name;
    int arity;
    int defaults;  // How many of its last parameters a call may leave out.
} FunctionInfo;

// A call of a variable by its name.
typedef struct sCallInfo {
    int unit;
    CheckPlace place;
    int slot;      // A global variable, or -1:
    int declared;  // the local declared at this byte of the script.
    int args;
    Name name;
} CallInfo;

// A call with an arrow, `value->name(...)`.
typedef struct sArrowCall {
    int unit;
    Name name;
    CheckPlace place;
} ArrowCall;

// A local variable that is assigned to, by where it is declared.
typedef struct sLocalPlace {
    int unit;
    int offset;
} LocalPlace;

// Where a global variable is declared.
typedef struct sGlobalDeclaration {
    int unit;  // -1: nowhere yet.
    CheckPlace place;
} GlobalDeclaration;

typedef struct sImport {
    int unit;
    CheckPlace place;
    int global;  // The slot of the global variable it binds; -1: a local.
} Import;

// A script of the program: the one being checked, or a module.
typedef struct sUnit {
    Name name;
    UnitState state;
    CheckPlace imported;  // Where it was first imported, and by which unit.
    int importer;

    // The keys of the map it returns, if that is what it does, and where
    // a return made them unknown.
    bool exportsKnown;
    int returns;
    CheckPlace unknownReturn;
    Export *exports;
    int exportCount;
    int exportCapacity;

    Member *members;
    int memberCount;
    int memberCapacity;

    GlobalUse *globals;
    int globalCount;
    int globalCapacity;

    // The modules it imports as soon as it runs.
    Import *imports;
    int importCount;
    int importCapacity;

    int visit;  // For finding circles: 0 not seen, 1 on the path, 2 done.
} Unit;

struct sCheck {
    int findings;
    int firstCompilation;  // What this check compiled has this number or a later one.
    int current;           // The unit being compiled.

    Unit *units;
    int unitCount;
    int unitCapacity;

    ClassInfo *classes;
    int classCount;
    int classCapacity;

    FunctionInfo *functions;
    int functionCount;
    int functionCapacity;
    CallInfo *calls;
    int callCount;
    int callCapacity;
    ArrowCall *arrows;
    int arrowCount;
    int arrowCapacity;
    LocalPlace *assigned;
    int assignedCount;
    int assignedCapacity;
    int *declarations;  // How many times each global is declared.
    int declarationCount;

    // Which module an import bound each global variable to, or -1.
    int *globalImports;
    int globalImportCount;

    // For nox_check_names: whom to tell, and what (see the end).
    NoxNameFn nameFn;
    void *nameData;
    NameUse *names;
    int nameCount;
    int nameCapacity;
    GlobalDeclaration *globalDeclarations;
    int globalDeclarationCount;
};

static Name copyName(VM *vm, const char *chars, int length) {
    Name name;
    name.chars = ALLOCATE_ARRAY(vm, char, length + 1);
    memcpy(name.chars, chars, (size_t)length);
    name.chars[length] = '\0';
    name.length = length;
    return name;
}

static void freeName(VM *vm, Name *name) {
    FREE_ARRAY(vm, char, name->chars, name->length + 1);
}

static bool nameIs(Name *name, const char *chars, int length) {
    return name->length == length && memcmp(name->chars, chars, (size_t)length) == 0;
}

static void report(VM *vm, int unit, CheckPlace place, const char *format, ...) {
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    vm->check->findings++;
    // nox_error_span tells the callback where.
    vm->errorOffset = place.offset;
    vm->errorLength = place.length;
    vm->config.error(vm, NOX_ERROR_WARNING, vm->check->units[unit].name.chars, place.line, buffer);
    vm->errorOffset = -1;
    vm->errorLength = 0;
}

void noxCheckWarn(VM *vm, CheckPlace place, const char *format, ...) {
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    report(vm, vm->check->current, place, "%s", buffer);
}

static int addUnit(VM *vm, const char *name, int length, UnitState state) {
    Check *check = vm->check;
    if (check->unitCount == check->unitCapacity) {
        int capacity = GROW_CAPACITY(check->unitCapacity);
        check->units = GROW_ARRAY(vm, Unit, check->units, check->unitCapacity, capacity);
        check->unitCapacity = capacity;
    }

    Unit *unit = &check->units[check->unitCount];
    memset(unit, 0, sizeof(Unit));
    unit->name = copyName(vm, name, length);
    unit->state = state;
    unit->importer = -1;
    return check->unitCount++;
}

int noxCheckImport(VM *vm, const char *path, int length, CheckPlace place, bool topLevel, int global) {
    Check *check = vm->check;
    int found = -1;
    // The script being checked is the first unit, and no module: it cannot
    // be imported, whatever its name.
    for (int i = 1; i < check->unitCount && found < 0; i++) {
        if (nameIs(&check->units[i].name, path, length)) {
            found = i;
        }
    }

    if (found < 0) {
        Value value;
        bool builtIn = noxTableGet(&vm->modules, noxCopyString(vm, path, length), &value);
        found = addUnit(vm, path, length, builtIn ? UNIT_BUILT_IN : UNIT_WAITING);
        check->units[found].imported = place;
        check->units[found].importer = check->current;
    }

    if (topLevel) {
        Unit *unit = &check->units[check->current];
        if (unit->importCount == unit->importCapacity) {
            int capacity = GROW_CAPACITY(unit->importCapacity);
            unit->imports = GROW_ARRAY(vm, Import, unit->imports, unit->importCapacity, capacity);
            unit->importCapacity = capacity;
        }
        unit->imports[unit->importCount].unit = found;
        unit->imports[unit->importCount].place = place;
        unit->imports[unit->importCount].global = global;
        unit->importCount++;
    }

    return found;
}

int *noxCheckGlobalImport(VM *vm, int slot) {
    Check *check = vm->check;
    if (slot >= check->globalImportCount) {
        int count = slot + 1 > check->globalImportCount * 2 ? slot + 1 : check->globalImportCount * 2;
        check->globalImports = GROW_ARRAY(vm, int, check->globalImports, check->globalImportCount, count);
        for (int i = check->globalImportCount; i < count; i++) {
            check->globalImports[i] = -1;
        }
        check->globalImportCount = count;
    }
    return &check->globalImports[slot];
}

void noxCheckMember(VM *vm, int target, const char *field, int length, CheckPlace place, bool isWrite, int args) {
    Unit *unit = &vm->check->units[vm->check->current];

    // An expression may be compiled more than once (the targets of an
    // assignment to several are): told once is enough.
    if (unit->memberCount > 0) {
        Member *last = &unit->members[unit->memberCount - 1];
        if (last->unit == target && last->place.offset == place.offset && last->isWrite == isWrite && nameIs(&last->field, field, length)) {
            return;
        }
    }

    if (unit->memberCount == unit->memberCapacity) {
        int capacity = GROW_CAPACITY(unit->memberCapacity);
        unit->members = GROW_ARRAY(vm, Member, unit->members, unit->memberCapacity, capacity);
        unit->memberCapacity = capacity;
    }
    Member *member = &unit->members[unit->memberCount++];
    member->unit = target;
    member->field = copyName(vm, field, length);
    member->place = place;
    member->isWrite = isWrite;
    member->args = isWrite ? -1 : args;
}

void noxCheckGlobalUse(VM *vm, int slot, CheckPlace place) {
    Unit *unit = &vm->check->units[vm->check->current];

    // The first use of a name in a script is where it is reported.
    for (int i = 0; i < unit->globalCount; i++) {
        if (unit->globals[i].slot == slot) {
            return;
        }
    }

    if (unit->globalCount == unit->globalCapacity) {
        int capacity = GROW_CAPACITY(unit->globalCapacity);
        unit->globals = GROW_ARRAY(vm, GlobalUse, unit->globals, unit->globalCapacity, capacity);
        unit->globalCapacity = capacity;
    }
    unit->globals[unit->globalCount].slot = slot;
    unit->globals[unit->globalCount].place = place;
    unit->globalCount++;
}

bool noxCheckIsModule(VM *vm) {
    return vm->check->current > 0;
}

void noxCheckExport(VM *vm, const char *name, int length, CheckPlace place, const char *value, int valueLength) {
    Unit *unit = &vm->check->units[vm->check->current];
    if (unit->exportCount == unit->exportCapacity) {
        int capacity = GROW_CAPACITY(unit->exportCapacity);
        unit->exports = GROW_ARRAY(vm, Export, unit->exports, unit->exportCapacity, capacity);
        unit->exportCapacity = capacity;
    }
    Export *key = &unit->exports[unit->exportCount++];
    key->name = copyName(vm, name, length);
    key->place = place;
    key->named = value != NULL;
    if (key->named) {
        key->value = copyName(vm, value, valueLength);
    }
}

void noxCheckReturn(VM *vm, bool known, CheckPlace place) {
    Unit *unit = &vm->check->units[vm->check->current];
    if (unit->exportsKnown || unit->returns == 0) {
        unit->unknownReturn = place;
    }
    unit->exportsKnown = known && unit->returns == 0;
    unit->returns++;
}

/* Classes */

int noxCheckClass(VM *vm, const char *name, int length, CheckPlace place) {
    Check *check = vm->check;
    if (check->classCount == check->classCapacity) {
        int capacity = GROW_CAPACITY(check->classCapacity);
        check->classes = GROW_ARRAY(vm, ClassInfo, check->classes, check->classCapacity, capacity);
        check->classCapacity = capacity;
    }
    ClassInfo *info = &check->classes[check->classCount];
    memset(info, 0, sizeof(ClassInfo));
    info->unit = check->current;
    info->name = copyName(vm, name, length);
    info->declared = place;
    return check->classCount++;
}

void noxCheckParent(VM *vm, int id, int unit, const char *name, int length, CheckPlace place) {
    ClassInfo *info = &vm->check->classes[id];
    info->inherits = true;
    info->parentUnit = unit;
    info->parent = copyName(vm, name, length);
    info->parentPlace = place;
}

void noxCheckClassMember(VM *vm, int id, const char *name, int length, int arity, int defaults) {
    ClassInfo *info = &vm->check->classes[id];
    if (info->memberCount == info->memberCapacity) {
        int capacity = GROW_CAPACITY(info->memberCapacity);
        info->members = GROW_ARRAY(vm, ClassMember, info->members, info->memberCapacity, capacity);
        info->memberCapacity = capacity;
    }
    info->members[info->memberCount].name = copyName(vm, name, length);
    info->members[info->memberCount].defaults = defaults;
    info->members[info->memberCount++].arity = arity;
    noxCheckField(vm, name, length);
}

void noxCheckSelf(VM *vm, int id, const char *name, int length, CheckPlace place, int args) {
    ClassInfo *info = &vm->check->classes[id];
    // An expression compiled twice (a target of an assignment to several)
    // is told once.
    if (info->useCount > 0 && info->uses[info->useCount - 1].place.offset == place.offset) {
        return;
    }
    if (info->useCount == info->useCapacity) {
        int capacity = GROW_CAPACITY(info->useCapacity);
        info->uses = GROW_ARRAY(vm, SelfUse, info->uses, info->useCapacity, capacity);
        info->useCapacity = capacity;
    }
    info->uses[info->useCount].name = copyName(vm, name, length);
    info->uses[info->useCount].place = place;
    info->uses[info->useCount].args = args;
    info->useCount++;
}

// The class [name] of [unit] declared last before byte [before], or if
// none is, the first after it (a function can name a class declared
// below it); -1 if there is none. What a module gives out is its last.
static int findCheckedClass(Check *check, int unit, Name *name, int before) {
    int found = -1;
    for (int i = 0; i < check->classCount; i++) {
        ClassInfo *info = &check->classes[i];
        if (info->unit == unit && nameIs(&info->name, name->chars, name->length) &&
            (found < 0 || info->declared.offset < before)) {
            found = i;
        }
    }
    return found;
}

// How the check finds what a class inherits from.
typedef enum {
    PARENT_NONE,      // It inherits from nothing.
    PARENT_CHECKED,   // A class of a script the check compiled.
    PARENT_BUILT_IN,  // A class of a module registered with the VM.
    PARENT_MISSING,   // No class by that name: reported.
    PARENT_UNSEEN     // Of a script that failed to compile: reported there.
} ParentKind;

static ParentKind parentOf(VM *vm, ClassInfo *info, int *checked, ObjClass **builtIn) {
    Check *check = vm->check;
    if (!info->inherits) {
        return PARENT_NONE;
    }
    if (info->parentUnit == NOX_CHECK_UNKNOWN) {
        return PARENT_MISSING;
    }
    bool same = info->parentUnit == NOX_CHECK_SAME_SCRIPT;
    Unit *unit = &check->units[same ? info->unit : info->parentUnit];
    if (unit->state == UNIT_COMPILED) {
        *checked = findCheckedClass(check, same ? info->unit : info->parentUnit, &info->parent,
                                    same ? info->declared.offset : INT_MAX);
        return *checked >= 0 ? PARENT_CHECKED : PARENT_MISSING;
    }
    if (unit->state != UNIT_BUILT_IN) {
        return PARENT_UNSEEN;
    }
    Value module;
    Value value;
    ObjString *field = noxCopyString(vm, info->parent.chars, info->parent.length);
    noxPush(vm, OBJ_VAL(field));  // Making the name of the module may collect.
    bool found = noxTableGet(&vm->modules, noxCopyString(vm, unit->name.chars, unit->name.length), &module) &&
                 IS_MAP(module) && noxMapLookup(AS_MAP(module), OBJ_VAL(field), &value) && IS_CLASS(value);
    noxPop(vm);
    if (!found) {
        return PARENT_MISSING;
    }
    *builtIn = AS_CLASS(value);  // Kept by the module.
    return PARENT_BUILT_IN;
}

// How many parameters a function value takes: [min] and [max] (-1: any
// number); false for a value that is not a function or not known.
static bool arityOf(Value value, int *min, int *max) {
    if (IS_CLOSURE(value)) {
        *max = AS_CLOSURE(value)->function->arity;
        *min = *max - AS_CLOSURE(value)->function->defaults;
        return *max >= 0;
    }
    if (IS_NATIVE(value)) {
        *min = AS_NATIVE(value)->minArgs;
        *max = AS_NATIVE(value)->maxArgs;
        return true;
    }
    return false;
}

// What the class [id] has as [name], counting what it inherits.
typedef enum {
    MEMBER_FOUND,    // With its [arity]: -1 a field, -2 one not known; and its [defaults].
    MEMBER_MISSING,  // Neither it nor any class it inherits from has it.
    MEMBER_UNKNOWN   // It inherits from something that is no class (reported on its own).
} MemberKind;

static MemberKind classMember(VM *vm, int id, Name *name, int *arity, int *defaults) {
    *defaults = 0;
    for (int depth = 0; depth < 64; depth++) {
        ClassInfo *info = &vm->check->classes[id];
        for (int i = 0; i < info->memberCount; i++) {
            if (nameIs(&info->members[i].name, name->chars, name->length)) {
                *arity = info->members[i].arity;
                *defaults = info->members[i].defaults;
                return MEMBER_FOUND;
            }
        }
        ObjClass *builtIn = NULL;
        switch (parentOf(vm, info, &id, &builtIn)) {
            case PARENT_NONE:
                return MEMBER_MISSING;
            case PARENT_CHECKED:
                continue;
            case PARENT_BUILT_IN: {
                Value value;
                ObjString *key = noxCopyString(vm, name->chars, name->length);
                int min, max;
                if (noxMapLookup(&builtIn->map, OBJ_VAL(key), &value)) {
                    *arity = arityOf(value, &min, &max) && max >= 0 ? max : -2;
                    *defaults = *arity >= 0 ? max - min : 0;
                    return MEMBER_FOUND;
                }
                if (noxMapLookup(builtIn->fields, OBJ_VAL(key), &value)) {
                    *arity = -1;
                    return MEMBER_FOUND;
                }
                return MEMBER_MISSING;
            }
            default:
                return MEMBER_UNKNOWN;
        }
    }
    return MEMBER_UNKNOWN;  // A class that inherits from itself, by way of others.
}

// Reports a call with [args] arguments of [name], a function taking from
// [min] to [max] (-1: any number), if they do not fit, as running it would.
static void reportArity(VM *vm, int unit, CheckPlace place, const char *name, int min, int max, int args) {
    if (args < 0 || (args >= min && (max < 0 || args <= max))) {
        return;
    }
    if (min == max) {
        report(vm, unit, place, "Expect %d argument%s to '%s' but got %d.", min, min == 1 ? "" : "s", name, args);
    } else if (max < 0) {
        report(vm, unit, place, "Expect at least %d argument%s to '%s' but got %d.", min, min == 1 ? "" : "s", name, args);
    } else {
        report(vm, unit, place, "Expect %d to %d arguments to '%s' but got %d.", min, max, name, args);
    }
}

static void reportClasses(VM *vm) {
    Check *check = vm->check;
    for (int i = 0; i < check->classCount; i++) {
        ClassInfo *info = &check->classes[i];
        if (check->units[info->unit].state != UNIT_COMPILED) {
            continue;
        }
        int parent;
        ObjClass *builtIn;
        if (parentOf(vm, info, &parent, &builtIn) == PARENT_MISSING) {
            if (info->parentUnit == NOX_CHECK_UNKNOWN) {
                report(vm, info->unit, info->parentPlace, "%s inherits from a member of '%s', which is not a module.",
                       info->name.chars, info->parent.chars);
            } else if (info->parentUnit == NOX_CHECK_SAME_SCRIPT) {
                report(vm, info->unit, info->parentPlace, "%s inherits from '%s', but the script declares no class of that name.",
                       info->name.chars, info->parent.chars);
            } else {
                report(vm, info->unit, info->parentPlace, "%s inherits from '%s', but module '%s' has no class of that name.",
                       info->name.chars, info->parent.chars, check->units[info->parentUnit].name.chars);
            }
        }
        for (int j = 0; j < info->useCount; j++) {
            SelfUse *use = &info->uses[j];
            int arity, defaults;
            MemberKind kind = classMember(vm, i, &use->name, &arity, &defaults);
            if (kind == MEMBER_MISSING) {
                report(vm, info->unit, use->place, "%s has no field or method '%s'.", info->name.chars, use->name.chars);
            } else if (kind == MEMBER_FOUND && arity >= 0) {
                reportArity(vm, info->unit, use->place, use->name.chars, arity - defaults, arity, use->args);
            }
        }
    }
}

static void freeClasses(VM *vm, Check *check) {
    for (int i = 0; i < check->classCount; i++) {
        ClassInfo *info = &check->classes[i];
        freeName(vm, &info->name);
        if (info->inherits) {
            freeName(vm, &info->parent);
        }
        for (int j = 0; j < info->memberCount; j++) {
            freeName(vm, &info->members[j].name);
        }
        for (int j = 0; j < info->useCount; j++) {
            freeName(vm, &info->uses[j].name);
        }
        FREE_ARRAY(vm, ClassMember, info->members, info->memberCapacity);
        FREE_ARRAY(vm, SelfUse, info->uses, info->useCapacity);
    }
    FREE_ARRAY(vm, ClassInfo, check->classes, check->classCapacity);
}

// Asks the host's loader for the source of a module, as an import does
// (OP_IMPORT in vm.c), and leaves it on the stack. False, with nothing
// pushed, if there is none.
static bool pushSource(VM *vm, const char *name) {
    if (vm->config.load == NULL || !noxEnsureStack(vm, 2)) {
        return false;
    }

    int base = (int)(vm->stackTop - vm->stack);
    int savedApiStart = vm->apiStart;
    vm->apiStart = base;
    bool found = vm->config.load(vm, name);
    vm->apiStart = savedApiStart;

    // An error of the loader means no source; nothing is running that
    // could catch it.
    if (vm->errorState != ERROR_NONE) {
        vm->errorState = ERROR_NONE;
        vm->errorHasValue = false;
        vm->errorValue = NIL_VAL;
        found = false;
    }

    Value source = vm->stackTop > vm->stack + base ? vm->stackTop[-1] : NIL_VAL;
    vm->stackTop = vm->stack + base;
    if (!found || !IS_STRING(source)) {
        return false;
    }

    *vm->stackTop++ = source;
    return true;
}

static void compileUnit(VM *vm, int index, const char *source) {
    Check *check = vm->check;
    check->current = index;
    ObjFunction *function =
        index == 0 ? noxCompile(vm, check->units[index].name.chars, source) : noxCompileModule(vm, check->units[index].name.chars, source);

    Unit *unit = &check->units[index];
    if (function == NULL) {
        // The compiler has said why.
        check->findings++;
        unit->state = UNIT_FAILED;
        unit->exportsKnown = false;
        return;
    }

    unit->state = UNIT_COMPILED;
    if (unit->returns == 0) {
        // It returns nil: there is nothing to read of it.
        unit->exportsKnown = true;
    }
}

// The key [name] of the map [unit] returns, or NULL.
static Export *findExport(Unit *unit, Name *name) {
    for (int i = 0; i < unit->exportCount; i++) {
        if (nameIs(&unit->exports[i].name, name->chars, name->length)) {
            return &unit->exports[i];
        }
    }
    return NULL;
}

// Whether the module [unit] is known not to have [field].
static bool lacksField(VM *vm, int target, Member *member) {
    Check *check = vm->check;
    Unit *unit = &check->units[target];

    if (unit->state == UNIT_BUILT_IN) {
        Value module;
        Value value;
        ObjString *field = noxCopyString(vm, member->field.chars, member->field.length);
        noxPush(vm, OBJ_VAL(field));  // Making the name of the module may collect.
        bool lacks = noxTableGet(&vm->modules, noxCopyString(vm, unit->name.chars, unit->name.length), &module) && IS_MAP(module) &&
                     !noxMapLookup(AS_MAP(module), OBJ_VAL(field), &value);
        noxPop(vm);
        return lacks;
    }

    if (unit->state != UNIT_COMPILED || !unit->exportsKnown) {
        return false;
    }

    if (findExport(unit, &member->field) != NULL) {
        return false;
    }

    return true;
}

// Follows the imports from [index], and reports the import that leads back
// to a module still being imported: running it is an error.
static void findCircles(VM *vm, int index) {
    Unit *unit = &vm->check->units[index];
    unit->visit = 1;

    for (int i = 0; i < unit->importCount; i++) {
        Unit *imported = &vm->check->units[unit->imports[i].unit];
        if (imported->visit == 1) {
            report(vm, index, unit->imports[i].place, "Cyclic import of module '%s'.", imported->name.chars);
        } else if (imported->visit == 0) {
            findCircles(vm, unit->imports[i].unit);
            unit = &vm->check->units[index];
        }
    }

    unit->visit = 2;
}

/* Calls */

void noxCheckFunction(VM *vm, const char *name, int length, int offset, int slot, bool top, int arity, int defaults) {
    Check *check = vm->check;
    if (check->functionCount == check->functionCapacity) {
        int capacity = GROW_CAPACITY(check->functionCapacity);
        check->functions = GROW_ARRAY(vm, FunctionInfo, check->functions, check->functionCapacity, capacity);
        check->functionCapacity = capacity;
    }
    FunctionInfo *function = &check->functions[check->functionCount++];
    function->unit = check->current;
    function->offset = offset;
    function->slot = slot;
    function->top = top;
    function->name = copyName(vm, name, length);
    function->arity = arity;
    function->defaults = defaults;
}

void noxCheckCall(VM *vm, const char *name, int length, CheckPlace place, int slot, int declared, int args) {
    Check *check = vm->check;
    // An expression may be compiled more than once: told once is enough.
    if (args < 0 || (check->callCount > 0 && check->calls[check->callCount - 1].unit == check->current &&
                     check->calls[check->callCount - 1].place.offset == place.offset)) {
        return;
    }
    if (check->callCount == check->callCapacity) {
        int capacity = GROW_CAPACITY(check->callCapacity);
        check->calls = GROW_ARRAY(vm, CallInfo, check->calls, check->callCapacity, capacity);
        check->callCapacity = capacity;
    }
    CallInfo *call = &check->calls[check->callCount++];
    call->unit = check->current;
    call->place = place;
    call->slot = slot;
    call->declared = declared;
    call->args = args;
    call->name = copyName(vm, name, length);
}

void noxCheckLocalAssigned(VM *vm, int declared) {
    Check *check = vm->check;
    if (check->assignedCount == check->assignedCapacity) {
        int capacity = GROW_CAPACITY(check->assignedCapacity);
        check->assigned = GROW_ARRAY(vm, LocalPlace, check->assigned, check->assignedCapacity, capacity);
        check->assignedCapacity = capacity;
    }
    check->assigned[check->assignedCount].unit = check->current;
    check->assigned[check->assignedCount++].offset = declared;
}

void noxCheckGlobalDeclaration(VM *vm, int slot) {
    Check *check = vm->check;
    if (slot >= check->declarationCount) {
        int count = slot + 1 > check->declarationCount * 2 ? slot + 1 : check->declarationCount * 2;
        check->declarations = GROW_ARRAY(vm, int, check->declarations, check->declarationCount, count);
        memset(check->declarations + check->declarationCount, 0, sizeof(int) * (size_t)(count - check->declarationCount));
        check->declarationCount = count;
    }
    check->declarations[slot]++;
}

// Whether the local declared at [offset] of [unit] is assigned to.
static bool localAssigned(Check *check, int unit, int offset) {
    for (int i = 0; i < check->assignedCount; i++) {
        if (check->assigned[i].unit == unit && check->assigned[i].offset == offset) {
            return true;
        }
    }
    return false;
}

// The function a global variable holds for good: declared once, with
// `fun`, and never assigned to. NULL if there is none.
static FunctionInfo *globalFunction(VM *vm, int slot) {
    Check *check = vm->check;
    if (vm->globalAssigned.values[slot] || slot >= check->declarationCount || check->declarations[slot] != 1) {
        return NULL;
    }
    for (int i = 0; i < check->functionCount; i++) {
        if (check->functions[i].slot == slot) {
            return &check->functions[i];
        }
    }
    return NULL;
}

// The function the local declared at [offset] of [unit] holds for good,
// or NULL.
static FunctionInfo *localFunction(Check *check, int unit, int offset) {
    for (int i = 0; i < check->functionCount; i++) {
        FunctionInfo *function = &check->functions[i];
        if (function->unit == unit && function->slot < 0 && function->offset == offset) {
            return localAssigned(check, unit, offset) ? NULL : function;
        }
    }
    return NULL;
}

// What [field] of the module [target] takes when called, if it is plain to
// see: a function of the module given out by its name, or a function of a
// module the host registered.
static bool memberArity(VM *vm, int target, Name *field, int *min, int *max) {
    Check *check = vm->check;
    Unit *unit = &check->units[target];
    if (unit->state == UNIT_BUILT_IN) {
        Value module;
        Value value;
        ObjString *key = noxCopyString(vm, field->chars, field->length);
        noxPush(vm, OBJ_VAL(key));  // Making the name of the module may collect.
        bool found = noxTableGet(&vm->modules, noxCopyString(vm, unit->name.chars, unit->name.length), &module) &&
                     IS_MAP(module) && noxMapLookup(AS_MAP(module), OBJ_VAL(key), &value);
        noxPop(vm);
        return found && arityOf(value, min, max);
    }
    if (unit->state != UNIT_COMPILED || !unit->exportsKnown) {
        return false;
    }
    Export *key = findExport(unit, field);
    if (key == NULL || !key->named) {
        return false;
    }
    FunctionInfo *found = NULL;
    for (int i = 0; i < check->functionCount; i++) {
        FunctionInfo *function = &check->functions[i];
        if (function->unit == target && function->top && nameIs(&function->name, key->value.chars, key->value.length)) {
            if (found != NULL) {
                return false;  // Declared twice: which one is given out is not plain.
            }
            found = function;
        }
    }
    if (found == NULL || (found->slot >= 0 ? globalFunction(vm, found->slot) == NULL : localAssigned(check, target, found->offset))) {
        return false;
    }
    *max = found->arity;
    *min = found->arity - found->defaults;
    return found->arity >= 0;
}

void noxCheckArrow(VM *vm, const char *name, int length, CheckPlace place) {
    Check *check = vm->check;
    if (check->arrowCount == check->arrowCapacity) {
        int capacity = GROW_CAPACITY(check->arrowCapacity);
        check->arrows = GROW_ARRAY(vm, ArrowCall, check->arrows, check->arrowCapacity, capacity);
        check->arrowCapacity = capacity;
    }
    ArrowCall *arrow = &check->arrows[check->arrowCount++];
    arrow->unit = check->current;
    arrow->name = copyName(vm, name, length);
    arrow->place = place;
}

static int compareNames(const void *a, const void *b) {
    const Name *left = (const Name *)a;
    const Name *right = (const Name *)b;
    return left->length != right->length ? left->length - right->length : memcmp(left->chars, right->chars, (size_t)left->length);
}

void noxCheckField(VM *vm, const char *name, int length) {
    if (vm->checkFieldCount == vm->checkFieldCapacity) {
        int capacity = GROW_CAPACITY(vm->checkFieldCapacity);
        vm->checkFields = GROW_ARRAY(vm, Name, vm->checkFields, vm->checkFieldCapacity, capacity);
        vm->checkFieldCapacity = capacity;
    }
    vm->checkFields[vm->checkFieldCount++] = copyName(vm, name, length);
}

void noxCheckFree(VM *vm) {
    for (int i = 0; i < vm->checkFieldCount; i++) {
        freeName(vm, &vm->checkFields[i]);
    }
    FREE_ARRAY(vm, Name, vm->checkFields, vm->checkFieldCapacity);
    vm->checkFields = NULL;
    vm->checkFieldCount = vm->checkFieldCapacity = 0;
}

// Puts the names values are given under in order, each once.
static void sortFields(VM *vm) {
    if (vm->checkFieldCount == 0) {
        return;
    }
    qsort(vm->checkFields, (size_t)vm->checkFieldCount, sizeof(Name), compareNames);
    int kept = 1;
    for (int i = 1; i < vm->checkFieldCount; i++) {
        if (compareNames(&vm->checkFields[i], &vm->checkFields[kept - 1]) == 0) {
            freeName(vm, &vm->checkFields[i]);
        } else {
            vm->checkFields[kept++] = vm->checkFields[i];
        }
    }
    vm->checkFieldCount = kept;
}

// Whether the map [value], if it is one, has [key]: a class has its
// functions and the fields of its objects, and what it inherits.
static bool mapHas(Value value, Value key) {
    Value found;
    if (!IS_MAP(value)) {
        return false;
    }
    if (noxMapLookup(AS_MAP(value), key, &found)) {
        return true;
    }
    return IS_CLASS(value) && ((ObjClass *)AS_MAP(value))->fields != NULL && noxMapLookup(((ObjClass *)AS_MAP(value))->fields, key, &found);
}

// Whether something the VM holds before the program runs has [name] to
// call: the functions of a built-in type or of a userdata type, a global
// variable of the host or what a registered module holds, if it is a map.
static bool builtInHas(VM *vm, Name *name) {
    Value key = OBJ_VAL(noxCopyString(vm, name->chars, name->length));
    Value found;
    for (int i = 0; i < NOX_TYPE_METHODS; i++) {
        if (vm->typeMethods[i] != NULL && noxMapGet(vm->typeMethods[i], key, &found)) {
            return true;
        }
    }
    for (int i = 0; i < vm->userdataTypeCount; i++) {
        if (vm->userdataTypes[i].fields != NULL && noxMapLookup(vm->userdataTypes[i].fields, key, &found)) {
            return true;
        }
    }
    for (int i = 0; i < vm->globalValues.count; i++) {
        if (mapHas(vm->globalValues.values[i], key)) {
            return true;
        }
    }
    for (int i = 0; i < vm->modules.capacity; i++) {
        Field *module = &vm->modules.fields[i];
        if (module->key == NULL || !IS_MAP(module->value)) {
            continue;
        }
        int position = 0;
        Value held;
        Value value;
        while (noxMapNext(AS_MAP(module->value), &position, &held, &value)) {
            if (mapHas(value, key)) {
                return true;
            }
        }
    }
    return false;
}

// Whether the class check has its say of the name at [offset] of [unit]:
// `self->name()` in a method.
static bool isSelfUse(Check *check, int unit, int offset) {
    for (int i = 0; i < check->classCount; i++) {
        ClassInfo *info = &check->classes[i];
        for (int j = 0; info->unit == unit && j < info->useCount; j++) {
            if (info->uses[j].place.offset == offset) {
                return true;
            }
        }
    }
    return false;
}

// `value->name(...)` calls what the value has as `name`. What the value
// is, nobody knows before the program runs; but a name that nothing of
// the whole program goes by is a slip of the pen. The names stay with
// the VM, so a script checked after the program's main one (a test of a
// part of it) is held to the whole program's names. Not told when a
// script of the program could not be read: its names are not known.
static void reportArrows(VM *vm) {
    Check *check = vm->check;
    for (int i = 0; i < check->unitCount; i++) {
        if (check->units[i].state == UNIT_FAILED) {
            return;
        }
    }
    sortFields(vm);
    for (int i = 0; i < check->arrowCount; i++) {
        ArrowCall *arrow = &check->arrows[i];
        if ((vm->checkFieldCount > 0 &&
             bsearch(&arrow->name, vm->checkFields, (size_t)vm->checkFieldCount, sizeof(Name), compareNames) != NULL) ||
            isSelfUse(check, arrow->unit, arrow->place.offset) || builtInHas(vm, &arrow->name)) {
            continue;
        }
        report(vm, arrow->unit, arrow->place, "Nothing in the program has a '%s' to call.", arrow->name.chars);
    }
}

static void reportCalls(VM *vm) {
    Check *check = vm->check;
    for (int i = 0; i < check->callCount; i++) {
        CallInfo *call = &check->calls[i];
        if (check->units[call->unit].state != UNIT_COMPILED) {
            continue;
        }
        FunctionInfo *function = NULL;
        int min, max;
        if (call->slot >= 0) {
            function = globalFunction(vm, call->slot);
            if (function == NULL && vm->globalConstants.values[call->slot] < 0 &&
                arityOf(vm->globalValues.values[call->slot], &min, &max)) {
                reportArity(vm, call->unit, call->place, call->name.chars, min, max, call->args);  // Built in.
            }
        } else if (call->declared >= 0) {
            function = localFunction(check, call->unit, call->declared);
        }
        if (function != NULL && function->arity >= 0) {
            reportArity(vm, call->unit, call->place, call->name.chars, function->arity - function->defaults, function->arity, call->args);
        }
    }
}

static void freeCalls(VM *vm, Check *check) {
    for (int i = 0; i < check->functionCount; i++) {
        freeName(vm, &check->functions[i].name);
    }
    for (int i = 0; i < check->callCount; i++) {
        freeName(vm, &check->calls[i].name);
    }
    FREE_ARRAY(vm, FunctionInfo, check->functions, check->functionCapacity);
    FREE_ARRAY(vm, CallInfo, check->calls, check->callCapacity);
    FREE_ARRAY(vm, LocalPlace, check->assigned, check->assignedCapacity);
    FREE_ARRAY(vm, int, check->declarations, check->declarationCount);
}

// Whether any script of the program uses the global variable in [slot].
static bool globalUsed(Check *check, int slot) {
    for (int i = 0; i < check->unitCount; i++) {
        for (int j = 0; j < check->units[i].globalCount; j++) {
            if (check->units[i].globals[j].slot == slot) {
                return true;
            }
        }
    }
    return false;
}

// What takes the whole program to tell.
static void reportProgram(VM *vm) {
    Check *check = vm->check;

    for (int i = 0; i < check->unitCount; i++) {
        Unit *unit = &check->units[i];
        if (unit->state == UNIT_FAILED) {
            continue;
        }

        // What a module gives out is read by name: one map written out.
        if (i > 0 && unit->state == UNIT_COMPILED && !unit->exportsKnown) {
            report(vm, i, unit->unknownReturn, "A module gives out what it has with one 'return [name = value, ...];' at its end.");
        }

        for (int j = 0; j < unit->memberCount; j++) {
            Member *member = &unit->members[j];
            if (member->isWrite) {
                report(vm, i, member->place, "A module cannot be changed (%s).", check->units[member->unit].name.chars);
            } else if (lacksField(vm, member->unit, member)) {
                report(vm, i, member->place, "Module '%s' has no '%s'.", check->units[member->unit].name.chars, member->field.chars);
            } else {
                int min, max;
                if (member->args >= 0 && memberArity(vm, member->unit, &member->field, &min, &max)) {
                    reportArity(vm, i, member->place, member->field.chars, min, max, member->args);
                }
            }
        }

        // An import of the top level is a global variable, which any
        // script may use: unused only if none does (a local one is told
        // when its scope ends). `import m as _m;` is imported for what it
        // does when it runs.
        for (int j = 0; j < unit->importCount; j++) {
            int slot = unit->imports[j].global;
            const char *name = slot >= 0 ? AS_STRING(vm->globalNames.values[slot])->chars : "_";
            if (name[0] != '_' && !globalUsed(check, slot)) {
                report(vm, i, unit->imports[j].place, "'%s' is never used.", name);
            }
        }

        for (int j = 0; j < unit->globalCount; j++) {
            int slot = unit->globals[j].slot;
            if (IS_UNDEFINED(vm->globalValues.values[slot]) && vm->globalDeclared.values[slot] < check->firstCompilation) {
                report(vm, i, unit->globals[j].place, "Undefined variable '%s'.", AS_STRING(vm->globalNames.values[slot])->chars);
            }
        }
    }

    reportClasses(vm);
    reportCalls(vm);
    reportArrows(vm);
    findCircles(vm, 0);
}

static void freeCheck(VM *vm, Check *check) {
    for (int i = 0; i < check->unitCount; i++) {
        Unit *unit = &check->units[i];
        freeName(vm, &unit->name);
        for (int j = 0; j < unit->exportCount; j++) {
            freeName(vm, &unit->exports[j].name);
            if (unit->exports[j].named) {
                freeName(vm, &unit->exports[j].value);
            }
        }
        for (int j = 0; j < unit->memberCount; j++) {
            freeName(vm, &unit->members[j].field);
        }
        FREE_ARRAY(vm, Export, unit->exports, unit->exportCapacity);
        FREE_ARRAY(vm, Member, unit->members, unit->memberCapacity);
        FREE_ARRAY(vm, GlobalUse, unit->globals, unit->globalCapacity);
        FREE_ARRAY(vm, Import, unit->imports, unit->importCapacity);
    }
    FREE_ARRAY(vm, Unit, check->units, check->unitCapacity);
    freeClasses(vm, check);
    freeCalls(vm, check);
    for (int i = 0; i < check->arrowCount; i++) {
        freeName(vm, &check->arrows[i].name);
    }
    FREE_ARRAY(vm, ArrowCall, check->arrows, check->arrowCapacity);
    FREE_ARRAY(vm, int, check->globalImports, check->globalImportCount);
    FREE_ARRAY(vm, NameUse, check->names, check->nameCapacity);
    FREE_ARRAY(vm, GlobalDeclaration, check->globalDeclarations, check->globalDeclarationCount);
}

/* Names */

static NameUse *addName(VM *vm, NameKind kind, CheckPlace place) {
    Check *check = vm->check;
    if (check->nameCount == check->nameCapacity) {
        int capacity = GROW_CAPACITY(check->nameCapacity);
        check->names = GROW_ARRAY(vm, NameUse, check->names, check->nameCapacity, capacity);
        check->nameCapacity = capacity;
    }
    NameUse *use = &check->names[check->nameCount++];
    use->kind = kind;
    use->unit = check->current;
    use->place = place;
    use->declared = place;
    use->target = -1;
    use->module = -1;
    use->fixed = false;
    use->scopeEnd = -1;
    return use;
}

// Whether a name is to be told: someone asked, and it has its text.
static bool wantsName(VM *vm, CheckPlace place) {
    return vm->check->nameFn != NULL && place.offset >= 0 && place.length > 0;
}

int noxCheckName(VM *vm, CheckPlace place, CheckPlace declared) {
    if (!wantsName(vm, place) || declared.offset < 0) {
        return -1;
    }
    addName(vm, NAME_LOCAL, place)->declared = declared;
    return vm->check->nameCount - 1;
}

void noxCheckScopeEnd(VM *vm, int name, int offset) {
    if (name >= 0 && name < vm->check->nameCount) {
        vm->check->names[name].scopeEnd = offset;
    }
}

void noxCheckGlobalDeclared(VM *vm, int slot, CheckPlace place) {
    Check *check = vm->check;
    if (!wantsName(vm, place)) {
        return;
    }
    if (slot >= check->globalDeclarationCount) {
        int count = slot + 1 > check->globalDeclarationCount * 2 ? slot + 1 : check->globalDeclarationCount * 2;
        check->globalDeclarations =
            GROW_ARRAY(vm, GlobalDeclaration, check->globalDeclarations, check->globalDeclarationCount, count);
        for (int i = check->globalDeclarationCount; i < count; i++) {
            check->globalDeclarations[i].unit = -1;
        }
        check->globalDeclarationCount = count;
    }
    check->globalDeclarations[slot].unit = check->current;
    check->globalDeclarations[slot].place = place;
    noxCheckName(vm, place, place);
}

void noxCheckGlobalName(VM *vm, int slot, CheckPlace place) {
    if (wantsName(vm, place)) {
        addName(vm, NAME_GLOBAL, place)->target = slot;
    }
}

void noxCheckBinds(VM *vm, CheckPlace place, int unit, bool fixed) {
    Check *check = vm->check;
    // The declaration was told last, or nearly: it is what was just compiled.
    for (int i = check->nameCount - 1; i >= 0 && wantsName(vm, place); i--) {
        NameUse *use = &check->names[i];
        if (use->unit == check->current && use->place.offset == place.offset) {
            use->module = unit;
            use->fixed = fixed;
            return;
        }
    }
}

void noxCheckModuleName(VM *vm, CheckPlace place, int unit) {
    if (wantsName(vm, place)) {
        addName(vm, NAME_MODULE, place)->target = unit;
    }
}

static void setPlace(NoxName *name, Unit *unit, CheckPlace place) {
    name->declChunk = unit->name.chars;
    name->declOffset = place.offset;
    name->declLength = place.length;
}

// A name with no declaration, no module: as one starts.
static NoxName plainName(NoxNameKind kind) {
    NoxName name;
    memset(&name, 0, sizeof(name));
    name.kind = kind;
    name.declOffset = -1;
    name.scopeEnd = -1;
    return name;
}

static void tellName(VM *vm, NoxName *name, Unit *unit, CheckPlace place) {
    Check *check = vm->check;
    name->chunk = unit->name.chars;
    name->line = place.line;
    name->offset = place.offset;
    name->length = place.length;
    check->nameFn(vm, name, check->nameData);
}

// Tells the observer every name (see noxCheck).
static void tellNames(VM *vm) {
    Check *check = vm->check;
    for (int i = 0; i < check->nameCount; i++) {
        NameUse *use = &check->names[i];
        NoxName name = plainName(use->kind == NAME_MODULE ? NOX_NAME_MODULE : NOX_NAME_VARIABLE);
        name.fixed = use->fixed;
        name.scopeEnd = use->scopeEnd;
        if (use->module >= 0) {
            name.module = check->units[use->module].name.chars;
        }
        if (use->kind == NAME_LOCAL) {
            setPlace(&name, &check->units[use->unit], use->declared);
        } else if (use->kind == NAME_GLOBAL && use->target < check->globalDeclarationCount &&
                   check->globalDeclarations[use->target].unit >= 0) {
            GlobalDeclaration *declaration = &check->globalDeclarations[use->target];
            setPlace(&name, &check->units[declaration->unit], declaration->place);
        } else if (use->kind == NAME_MODULE) {
            name.module = check->units[use->target].name.chars;
        }
        tellName(vm, &name, &check->units[use->unit], use->place);
    }

    // `shapes.area`: the key of the map the module returns.
    for (int i = 0; i < check->unitCount; i++) {
        Unit *unit = &check->units[i];
        for (int j = 0; j < unit->memberCount; j++) {
            Member *member = &unit->members[j];
            if (member->place.offset < 0) {
                continue;
            }
            Unit *module = &check->units[member->unit];
            Export *key = module->state == UNIT_COMPILED ? findExport(module, &member->field) : NULL;
            NoxName name = plainName(NOX_NAME_FIELD);
            name.module = module->name.chars;
            if (key != NULL) {
                setPlace(&name, module, key->place);
            }
            tellName(vm, &name, unit, member->place);
        }
        // A key stands for itself.
        for (int j = 0; j < unit->exportCount && unit->state == UNIT_COMPILED; j++) {
            NoxName name = plainName(NOX_NAME_FIELD);
            name.module = unit->name.chars;
            setPlace(&name, unit, unit->exports[j].place);
            tellName(vm, &name, unit, unit->exports[j].place);
        }
    }
}

bool noxCheck(VM *vm, const char *name, const char *source, NoxNameFn nameFn, void *nameData) {
    // One check at a time, and not from a script that is being compiled.
    if (vm->check != NULL || vm->compiler != NULL) {
        return false;
    }

    if (vm->nativeDepth == 0) {
        // As noxLoad does: without the reserve the compiler gives up at once.
        vm->memoryFailed = !noxAcquireReserve(vm);
    }

    Check *check = ALLOCATE(vm, Check);
    memset(check, 0, sizeof(Check));
    check->firstCompilation = vm->compilations + 1;
    check->nameFn = nameFn;
    check->nameData = nameData;
    vm->check = check;

    addUnit(vm, name, (int)strlen(name), UNIT_WAITING);
    compileUnit(vm, 0, source);

    // Compiling a module may add the modules it imports to the end.
    for (int i = 1; i < check->unitCount; i++) {
        if (check->units[i].state != UNIT_WAITING) {
            continue;
        }

        if (!pushSource(vm, check->units[i].name.chars)) {
            check->units[i].state = UNIT_FAILED;
            report(vm, check->units[i].importer, check->units[i].imported, "Cannot find module '%s'.", check->units[i].name.chars);
            continue;
        }
        // The source stays on the stack while it is compiled.
        compileUnit(vm, i, noxCString(vm, AS_STRING(vm->stackTop[-1])));
        vm->stackTop--;
    }

    reportProgram(vm);
    if (nameFn != NULL) {
        tellNames(vm);
    }

    bool clean = check->findings == 0;
    freeCheck(vm, check);
    FREE(vm, Check, check);
    vm->check = NULL;
    if (vm->nativeDepth == 0 && vm->memoryFailed) {
        vm->memoryFailed = false;
        noxAcquireReserve(vm);
    }
    return clean;
}
