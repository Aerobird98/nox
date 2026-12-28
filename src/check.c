// nox_check: what can be told about a program without running it.
//
// The compiler already knows nearly all of it as it goes. A check has it
// compile the script and then every module the script imports, and
// collects what the compiler tells it (check.h). What needs the whole
// program is reported at the end. Everything here is plain C data that the
// collector knows nothing of; the strings in it are kept alive by the map
// of names (vm->checkNames).

#include "check.h"

#include <stdarg.h>

#include "compiler.h"
#include "error.h"
#include "map.h"
#include "memory.h"
#include "object.h"
#include "vm.h"

/* What is kept */

// Where something is: which script or module, and the stretch of its source
// (at -1 when it has no text there).
typedef struct {
    int unit;
    int line;
    int offset;
    int length;
} Place;

// A function declared with `fun`, or a class.
typedef struct {
    int klass;     // The class; -1: a function.
    int arity;
    int defaults;  // How many of its last parameters a call may leave out.
    bool assigned;  // It is a local variable that is given something else, too.
} Callable;

// A call of a variable.
typedef struct {
    ObjString *name;
    Place place;
    CheckVariable variable;
    int args;
} Call;

// `value->name(...)`.
typedef struct {
    ObjString *name;
    Place place;
} Arrow;

// A key of the map a module returns, and the variable that is its value.
typedef struct {
    ObjString *name;
    Place place;
    CheckVariable value;
    bool alone;  // The key and the value are one name, `[= area]`.
} Export;

// A field of a module that a script reads or assigns to.
typedef struct {
    int module;
    ObjString *field;
    Place place;
    bool isWrite;
    int args;  // A call with so many arguments; -1: not a call.
} Member;

typedef struct {
    int slot;
    Place place;
} GlobalUse;

typedef struct {
    int module;
    int slot;  // The global variable it binds; -1: a local.
    Place place;
} Import;

typedef enum {
    UNIT_WAITING,  // Imported by something; not compiled yet.
    UNIT_COMPILED,
    UNIT_FAILED,   // Has syntax errors, or its source is not to be had.
    UNIT_BUILT_IN  // Registered with the VM: its value is there to ask.
} UnitState;

// A script of the program: the one being checked, or a module.
typedef struct {
    ObjString *name;
    UnitState state;
    Place imported;  // Where it was first.

    // The keys of the map it returns, if that is what it does, and where
    // a return made them unknown.
    LIST(Export) exports;
    bool exportsKnown;
    int returns;
    Place unknownReturn;

    LIST(Member) members;
    LIST(GlobalUse) globals;  // The first use of each.
    LIST(Import) imports;     // Those it runs as soon as it runs.
    int visit;                // For finding circles: 0 not seen, 1 on the path, 2 done.
} Unit;

// A field of a class (NOX_CHECK_FIELD and the like), or a function and how
// many parameters it takes.
typedef struct {
    ObjString *name;
    Place place;
    int arity;
    int defaults;
} ClassMember;

// `self.name` in a function of a class.
typedef struct {
    ObjString *name;
    Place place;
    int args;  // A call of it with self and so many more; -1: not a call.
} SelfUse;

// A class of the program, what it inherits from, what it has, and what
// its functions ask of self.
typedef struct {
    ObjString *name;
    int unit;
    ObjString *parent;  // NULL: it inherits from nothing.
    Place parentPlace;
    int parentModule;   // The one it comes from; -1: parentVariable is it.
    CheckVariable parentVariable;
    LIST(ClassMember) members;
    LIST(SelfUse) uses;
} ClassInfo;

// What is known of a global variable.
typedef struct {
    int module;        // The one an import bound it to, or -1.
    int declarations;  // How many times it is declared,
    Place declared;    // where it was last,
    int function;      // and as which function or class, or -1.
    int usedBy;        // The last script or module that uses it, or -1.
} GlobalFacts;

typedef enum {
    NAME_LOCAL,   // A variable declared in the same script.
    NAME_GLOBAL,  // A global variable, declared where the program says.
    NAME_MODULE   // A module.
} NameKind;

// A name for nox_check_names (the members of each unit are names too).
typedef struct {
    NameKind kind;
    Place place;
    Place declared;  // NAME_LOCAL.
    int target;      // NAME_GLOBAL: the slot; NAME_MODULE: the module.
    int module;      // What an import binds it to, or -1.
    int scopeEnd;
    bool fixed;
    bool alone;
} NameUse;

struct sCheck {
    int findings;
    int current;  // The unit being compiled, and its source.
    const char *source;
    const char *sourceEnd;
    int selfName;  // Where the last name after `self` that was told is.

    LIST(Unit) units;
    LIST(ClassInfo) classes;
    LIST(Callable) functions;
    LIST(Call) calls;
    LIST(Arrow) arrows;
    GlobalFacts *globals;  // By slot.
    int globalCount;

    NoxNameFn nameFn;  // Whom to tell the names, if someone asked.
    void *nameData;
    LIST(NameUse) names;
};

static Unit *currentUnit(VM *vm) {
    return &vm->check->units.values[vm->check->current];
}

static Place placeOf(VM *vm, const Token *token) {
    const Check *check = vm->check;
    Place place = {check->current, token->line, -1, 0};
    if (token->type != TOKEN_ERROR && token->chars >= check->source && token->chars + token->length <= check->sourceEnd) {
        place.offset = (int)(token->chars - check->source);
        place.length = token->length;
    }
    return place;
}

// The string with these bytes: the same one every time, so that two names
// are compared by their addresses. The VM keeps it, and whether a value is
// [given] under it, past the end of the check: a script checked after the
// program's main one (a test of a part of it) is held to the whole program's
// names.
static ObjString *keep(VM *vm, const char *chars, int length, bool given) {
    Value key = OBJ_VAL(noxCopyString(vm, chars, length));
    int position = noxMapFindPosition(vm->checkNames, key);
    if (position < 0) {
        noxPush(vm, key);  // The map grows.
        noxMapSet(vm, vm->checkNames, key, BOOL_VAL(given));
        noxPop(vm);
        position = noxMapFindPosition(vm->checkNames, key);
    }
    MapEntry *entry = &vm->checkNames->entries[position];
    if (given) {
        entry->value = BOOL_VAL(true);
    }
    return AS_STRING(entry->key);
}

static ObjString *nameOf(VM *vm, const Token *token) {
    return keep(vm, token->chars, token->length, false);
}

static GlobalFacts *factsOf(VM *vm, int slot) {
    Check *check = vm->check;
    if (slot >= check->globalCount) {
        int count = vm->globalValues.count > check->globalCount * 2 ? vm->globalValues.count : check->globalCount * 2;
        check->globals = GROW_ARRAY(vm, GlobalFacts, check->globals, check->globalCount, count);
        for (int i = check->globalCount; i < count; i++) {
            memset(&check->globals[i], 0, sizeof(GlobalFacts));
            check->globals[i].module = check->globals[i].function = check->globals[i].usedBy = -1;
        }
        check->globalCount = count;
    }
    return &check->globals[slot];
}

// Whether nothing, of the program or its host, declares the global variable
// in [slot] (-1: there is none).
static bool isUndefined(VM *vm, int slot) {
    return slot >= 0 && IS_UNDEFINED(vm->globalValues.values[slot]) && factsOf(vm, slot)->declarations == 0;
}

static void warnV(VM *vm, Place place, const char *format, va_list args) {
    char buffer[512];
    vsnprintf(buffer, sizeof(buffer), format, args);

    vm->check->findings++;
    // nox_error_span tells the callback where.
    vm->errorOffset = place.offset;
    vm->errorLength = place.length;
    vm->config.error(vm, NOX_ERROR_WARNING, vm->check->units.values[place.unit].name->chars, place.line, buffer);
    vm->errorOffset = -1;
    vm->errorLength = 0;
}

static void warn(VM *vm, Place place, const char *format, ...) {
    va_list args;
    va_start(args, format);
    warnV(vm, place, format, args);
    va_end(args);
}

void noxCheckWarn(VM *vm, const Token *where, const char *format, ...) {
    va_list args;
    va_start(args, format);
    warnV(vm, placeOf(vm, where), format, args);
    va_end(args);
}

/* Imports, and what a module gives out */

static Unit *addUnit(VM *vm, const char *name, int length) {
    ObjString *kept = keep(vm, name, length, false);
    Unit *unit = ADD(vm, Unit, vm->check->units);
    unit->name = kept;
    return unit;
}

int noxCheckImport(VM *vm, const char *path, int length, const Token *where, bool topLevel, int slot) {
    Check *check = vm->check;
    ObjString *name = keep(vm, path, length, false);
    // The script being checked is the first unit, and no module: it cannot
    // be imported, whatever its name.
    int module = 1;
    while (module < check->units.count && check->units.values[module].name != name) {
        module++;
    }
    if (module == check->units.count) {
        Value value;
        Unit *unit = addUnit(vm, path, length);
        unit->state = noxMapGet(vm->modules, OBJ_VAL(name), &value) ? UNIT_BUILT_IN : UNIT_WAITING;
        unit->imported = placeOf(vm, where);
    }

    if (topLevel) {
        Import *import = ADD(vm, Import, currentUnit(vm)->imports);
        import->module = module;
        import->slot = slot;
        import->place = placeOf(vm, where);
    }
    return module;
}

int *noxCheckGlobalImport(VM *vm, int slot) {
    return &factsOf(vm, slot)->module;
}

void noxCheckMember(VM *vm, int module, const Token *field, bool isWrite, int args) {
    ObjString *name = nameOf(vm, field);
    Member *member = ADD(vm, Member, currentUnit(vm)->members);
    member->module = module;
    member->field = name;
    member->place = placeOf(vm, field);
    member->isWrite = isWrite;
    member->args = args;
}

bool noxCheckIsModule(VM *vm) {
    return vm->check->current > 0;
}

void noxCheckExport(VM *vm, const Token *key, CheckVariable value, bool alone) {
    ObjString *name = nameOf(vm, key);
    Export *given = ADD(vm, Export, currentUnit(vm)->exports);
    given->name = name;
    given->place = placeOf(vm, key);
    given->value = value;
    given->alone = alone;
}

void noxCheckReturn(VM *vm, bool known, const Token *where) {
    Unit *unit = currentUnit(vm);
    if (unit->exportsKnown || unit->returns == 0) {
        unit->unknownReturn = placeOf(vm, where);
    }
    unit->exportsKnown = known && unit->returns == 0;
    unit->returns++;
}

// The key [name] of the map [unit] returns, or NULL.
static Export *findExport(const Unit *unit, const ObjString *name) {
    for (int i = 0; i < unit->exports.count; i++) {
        if (unit->exports.values[i].name == name) {
            return &unit->exports.values[i];
        }
    }
    return NULL;
}

// What the host registered as the module [unit]; NULL if that is no map.
static ObjMap *builtInModule(VM *vm, const Unit *unit) {
    Value module;
    return noxMapGet(vm->modules, OBJ_VAL(unit->name), &module) && IS_MAP(module) ? AS_MAP(module) : NULL;
}

// The value the module [unit] of the host has under [name], if any.
static bool builtInMember(VM *vm, const Unit *unit, ObjString *name, Value *value) {
    ObjMap *module = builtInModule(vm, unit);
    return module != NULL && noxMapGet(module, OBJ_VAL(name), value);
}

/* Functions and their calls */

int noxCheckFunction(VM *vm, int slot, int klass, int arity, int defaults) {
    Check *check = vm->check;
    Callable *function = ADD(vm, Callable, check->functions);
    function->klass = klass;
    function->arity = arity;
    function->defaults = defaults;
    if (slot >= 0) {
        factsOf(vm, slot)->function = check->functions.count - 1;
    }
    return check->functions.count - 1;
}

void noxCheckAssigned(VM *vm, int function) {
    if (function >= 0) {
        vm->check->functions.values[function].assigned = true;
    }
}

void noxCheckCall(VM *vm, const Token *name, CheckVariable variable, int args) {
    ObjString *kept = nameOf(vm, name);
    Call *call = ADD(vm, Call, vm->check->calls);
    call->name = kept;
    call->place = placeOf(vm, name);
    call->variable = variable;
    call->args = args;
}

void noxCheckArrow(VM *vm, const Token *name) {
    Place place = placeOf(vm, name);
    if (place.offset == vm->check->selfName) {
        return;  // `self->name(...)`: noxCheckSelf has its say.
    }
    ObjString *kept = nameOf(vm, name);
    Arrow *arrow = ADD(vm, Arrow, vm->check->arrows);
    arrow->name = kept;
    arrow->place = place;
}

void noxCheckField(VM *vm, const Token *name) {
    keep(vm, name->chars, name->length, true);
}

// The function or class a variable was declared as; NULL for any other.
static const Callable *declaredAs(VM *vm, CheckVariable variable) {
    int function = variable.slot >= 0 ? factsOf(vm, variable.slot)->function : variable.function;
    return function >= 0 ? &vm->check->functions.values[function] : NULL;
}

// Whether the variable that was declared as [function] may be something else
// by the time it is used.
static bool mayDiffer(VM *vm, CheckVariable variable, const Callable *function) {
    return function->assigned ||
           (variable.slot >= 0 && (vm->globalInfo.values[variable.slot].assigned || factsOf(vm, variable.slot)->declarations != 1));
}

/* Classes */

int noxCheckClass(VM *vm, const Token *name) {
    Check *check = vm->check;
    ObjString *kept = nameOf(vm, name);
    ClassInfo *info = ADD(vm, ClassInfo, check->classes);
    info->name = kept;
    info->unit = check->current;
    return check->classes.count - 1;
}

void noxCheckParent(VM *vm, int klass, const Token *name, int module, CheckVariable variable) {
    ClassInfo *info = &vm->check->classes.values[klass];
    info->parent = nameOf(vm, name);
    info->parentPlace = placeOf(vm, name);
    info->parentModule = module;
    info->parentVariable = variable;
}

void noxCheckClassMember(VM *vm, int klass, const Token *name, int arity, int defaults) {
    ObjString *kept = keep(vm, name->chars, name->length, true);
    ClassMember *member = ADD(vm, ClassMember, vm->check->classes.values[klass].members);
    member->name = kept;
    member->place = placeOf(vm, name);
    member->arity = arity;
    member->defaults = defaults;
}

void noxCheckSelf(VM *vm, int klass, const Token *name, int args) {
    ObjString *kept = nameOf(vm, name);
    SelfUse *use = ADD(vm, SelfUse, vm->check->classes.values[klass].uses);
    use->name = kept;
    use->place = placeOf(vm, name);
    use->args = args;
    vm->check->selfName = use->place.offset;
}

// What a class inherits from, as far as a check can tell.
typedef enum {
    PARENT_NONE,      // Nothing.
    PARENT_CHECKED,   // A class of a script the check compiled.
    PARENT_BUILT_IN,  // A class of a module registered with the VM.
    PARENT_NO_CLASS,  // Something else, which is reported.
    PARENT_UNKNOWN    // Of a script that failed to compile, say, or a name
                      // of nothing, which is reported as any such name is.
} ParentKind;

typedef struct {
    ParentKind kind;
    int checked;        // PARENT_CHECKED: its number.
    ObjClass *builtIn;  // PARENT_BUILT_IN. (Kept by its module.)
} Parent;

static Parent parentOf(VM *vm, int klass) {
    const Check *check = vm->check;
    const ClassInfo *info = &check->classes.values[klass];
    Parent parent = {PARENT_NONE, -1, NULL};
    if (info->parent == NULL) {
        return parent;
    }
    parent.kind = PARENT_NO_CLASS;
    CheckVariable variable = info->parentVariable;
    if (info->parentModule >= 0) {
        const Unit *module = &check->units.values[info->parentModule];
        const Export *key = module->exportsKnown ? findExport(module, info->parent) : NULL;
        Value value = NIL_VAL;
        bool builtIn = builtInMember(vm, module, info->parent, &value);
        if (IS_CLASS(value)) {
            parent.kind = PARENT_BUILT_IN;
            parent.builtIn = AS_CLASS(value);
        } else if (key != NULL) {
            variable = key->value;
        } else if (!builtIn) {
            parent.kind = PARENT_UNKNOWN;
        }
    } else if (isUndefined(vm, variable.slot)) {
        parent.kind = PARENT_UNKNOWN;
    }
    const Callable *declared = parent.kind == PARENT_NO_CLASS ? declaredAs(vm, variable) : NULL;
    if (declared != NULL && declared->klass >= 0) {
        parent.kind = mayDiffer(vm, variable, declared) ? PARENT_UNKNOWN : PARENT_CHECKED;
        parent.checked = declared->klass;
    }
    return parent;
}

// How many classes up a check looks: one may inherit from itself, by way of
// others.
#define MAX_ANCESTORS 64

// What the class [at] has as [name], its own or the nearest it inherits. NULL
// if no class of the program has it, with [at] what the last of them inherits
// from.
static const ClassMember *memberOf(VM *vm, Parent *at, const ObjString *name) {
    for (int depth = 0; depth < MAX_ANCESTORS && at->kind == PARENT_CHECKED; depth++) {
        const ClassInfo *info = &vm->check->classes.values[at->checked];
        for (int i = 0; i < info->members.count; i++) {
            if (info->members.values[i].name == name) {
                return &info->members.values[i];
            }
        }
        *at = parentOf(vm, at->checked);
    }
    return NULL;
}

/* How many arguments a call takes */

// From [min] to [max], or any number from [min] on (-1). [min] is -1 for
// what is not called, or is not known.
typedef struct {
    int min;
    int max;
} Arity;

static const Arity notKnown = {-1, -1};

static Arity arityOf(Value value) {
    Arity arity = notKnown;
    if (IS_CLOSURE(value)) {
        arity.max = AS_CLOSURE(value)->function->arity;
        arity.min = arity.max - AS_CLOSURE(value)->function->defaults;
    } else if (IS_NATIVE(value)) {
        arity.min = AS_NATIVE(value)->minArgs;
        arity.max = AS_NATIVE(value)->maxArgs;
    } else if (IS_CLASS(value)) {
        noxClassArity(AS_CLASS(value), &arity.min, &arity.max);
    }
    return arity;
}

// What the class [klass] has as [name], if a class of the program gives it that.
static const ClassMember *givenTo(VM *vm, int klass, const ObjString *name) {
    Parent at = {PARENT_CHECKED, klass, NULL};
    return memberOf(vm, &at, name);
}

// A class takes the arguments of its `init` without self, or, when neither
// it nor what it inherits from has one, a value for each field that no class
// on the way gives an initial one.
static Arity callableArity(VM *vm, const Callable *function) {
    Arity arity = {function->arity - function->defaults, function->arity};
    if (function->klass < 0) {
        return arity;
    }
    int required = 0;
    Parent at = {PARENT_CHECKED, function->klass, NULL};
    for (int depth = 0; depth < MAX_ANCESTORS && at.kind == PARENT_CHECKED; depth++) {
        const ClassInfo *info = &vm->check->classes.values[at.checked];
        for (int i = 0; i < info->members.count; i++) {
            const ClassMember *member = &info->members.values[i];
            if (member->arity > 0 && strcmp(member->name->chars, "init") == 0) {
                arity.max = member->arity - 1;
                arity.min = arity.max - member->defaults;
                return arity;
            }
            required += member->arity == NOX_CHECK_REQUIRED && givenTo(vm, function->klass, member->name) == member;
        }
        at = parentOf(vm, at.checked);
    }
    if (at.kind == PARENT_BUILT_IN) {
        noxClassArity(at.builtIn, &arity.min, &arity.max);
        for (int i = 0; i < at.builtIn->requiredCount; i++) {
            Value name = at.builtIn->fields->entries[at.builtIn->required[i]].key;
            required -= givenTo(vm, function->klass, AS_STRING(name)) != NULL;
        }
        required = at.builtIn->init == NULL ? required : 0;
    } else if (at.kind == PARENT_NONE) {
        arity.min = arity.max = 0;
    } else {
        return notKnown;
    }
    arity.min += required;
    arity.max += required;
    return arity;
}

static Arity variableArity(VM *vm, CheckVariable variable) {
    const Callable *function = declaredAs(vm, variable);
    if (function != NULL) {
        return mayDiffer(vm, variable, function) ? notKnown : callableArity(vm, function);
    }
    bool builtIn = variable.slot >= 0 && vm->globalInfo.values[variable.slot].constant < 0;
    return builtIn ? arityOf(vm->globalValues.values[variable.slot]) : notKnown;
}

static Arity memberArity(VM *vm, const Unit *module, ObjString *field) {
    Value value;
    if (module->state == UNIT_BUILT_IN) {
        return builtInMember(vm, module, field, &value) ? arityOf(value) : notKnown;
    }
    const Export *key = module->exportsKnown ? findExport(module, field) : NULL;
    return key != NULL ? variableArity(vm, key->value) : notKnown;
}

// Reports a call of [name] with [args] arguments (-1: it is not called) if
// they do not fit, as running it would.
static void reportArity(VM *vm, Place place, ObjString *name, Arity arity, int args) {
    if (args < 0 || arity.min < 0 || (args >= arity.min && (arity.max < 0 || args <= arity.max))) {
        return;
    }
    ArityText text;
    warn(vm, place, "Expect %s to '%s' but got %d.", noxArity(&text, arity.min, arity.max), name->chars, args);
}

/* The report */

// Reports `self.name` in the class [klass] if neither it nor what it
// inherits from has the name, or a call of it that does not fit.
static void reportSelf(VM *vm, int klass, const SelfUse *use) {
    Parent at = {PARENT_CHECKED, klass, NULL};
    const ClassMember *member = memberOf(vm, &at, use->name);
    Value value = NIL_VAL;
    if (member != NULL) {
        Arity arity = {member->arity - member->defaults, member->arity};
        reportArity(vm, use->place, use->name, arity, use->args);
    } else if (at.kind == PARENT_BUILT_IN && (noxMapGet(&at.builtIn->map, OBJ_VAL(use->name), &value) ||
                                              noxMapGet(at.builtIn->fields, OBJ_VAL(use->name), &value))) {
        reportArity(vm, use->place, use->name, arityOf(value), use->args);
    } else if (at.kind == PARENT_NONE || at.kind == PARENT_BUILT_IN) {
        warn(vm, use->place, "%s has no field or method '%s'.", vm->check->classes.values[klass].name->chars, use->name->chars);
    }
}

// Reports the class [klass] giving [member] another initial value when it is no
// field of what it inherits from, as running it would.
static void reportInherited(VM *vm, int klass, const ClassMember *member) {
    Parent at = parentOf(vm, klass);
    const ClassMember *inherited = memberOf(vm, &at, member->name);
    Value value;
    if (inherited != NULL ? inherited->arity >= 0
                          : at.kind == PARENT_NONE ||
                                (at.kind == PARENT_BUILT_IN && !noxMapGet(at.builtIn->fields, OBJ_VAL(member->name), &value))) {
        warn(vm, member->place, "%s inherits no field '%s'.", vm->check->classes.values[klass].name->chars, member->name->chars);
    }
}

static void reportClasses(VM *vm) {
    const Check *check = vm->check;
    for (int i = 0; i < check->classes.count; i++) {
        const ClassInfo *info = &check->classes.values[i];
        if (check->units.values[info->unit].state != UNIT_COMPILED) {
            continue;
        }
        if (parentOf(vm, i).kind == PARENT_NO_CLASS) {
            warn(vm, info->parentPlace, "%s can only inherit from a class of its script or of a module.", info->name->chars);
        }
        for (int j = 0; j < info->members.count; j++) {
            if (info->members.values[j].arity == NOX_CHECK_INHERITED) {
                reportInherited(vm, i, &info->members.values[j]);
            }
        }
        for (int j = 0; j < info->uses.count; j++) {
            reportSelf(vm, i, &info->uses.values[j]);
        }
    }
}

// Whether the map [value], if it is one, has [name]: a class has its
// functions and the fields of its objects.
static bool mapHas(Value value, ObjString *name) {
    Value found;
    return IS_MAP(value) && (noxMapLookup(AS_MAP(value), OBJ_VAL(name), &found) ||
                             (IS_CLASS(value) && AS_CLASS(value)->fields != NULL && noxMapGet(AS_CLASS(value)->fields, OBJ_VAL(name), &found)));
}

// Whether something the VM holds before the program runs has [name] to
// call: the functions of a built-in type or of a userdata type, a global
// variable of the host or what a registered module holds, if it is a map.
static bool builtInHas(VM *vm, ObjString *name) {
    Value found;
    for (int i = 0; i < NOX_TYPE_METHODS; i++) {
        if (vm->typeMethods[i] != NULL && noxMapGet(vm->typeMethods[i], OBJ_VAL(name), &found)) {
            return true;
        }
    }
    for (int i = 0; i < vm->userdataTypes.count; i++) {
        if (vm->userdataTypes.values[i].fields != NULL && noxMapGet(vm->userdataTypes.values[i].fields, OBJ_VAL(name), &found)) {
            return true;
        }
    }
    for (int i = 0; i < vm->globalValues.count; i++) {
        if (mapHas(vm->globalValues.values[i], name)) {
            return true;
        }
    }
    int next = 0;
    Value key, module;
    while (noxMapNext(vm->modules, &next, &key, &module)) {
        int position = 0;
        while (IS_MAP(module) && noxMapNext(AS_MAP(module), &position, &key, &found)) {
            if (mapHas(found, name)) {
                return true;
            }
        }
    }
    return false;
}

// `value->name(...)` calls what the value has as `name`. What the value
// is, nobody knows before the program runs; but a name that nothing of
// the whole program goes by is a slip of the pen. Not told when the names
// of a part of the program are not known: a script that could not be read,
// or a module of the host's that is no map (an editor knows no more of it
// than that it is there).
static void reportArrows(VM *vm) {
    const Check *check = vm->check;
    for (int i = 0; i < check->units.count; i++) {
        const Unit *unit = &check->units.values[i];
        if (unit->state == UNIT_FAILED || (unit->state == UNIT_BUILT_IN && builtInModule(vm, unit) == NULL)) {
            return;
        }
    }
    for (int i = 0; i < check->arrows.count; i++) {
        const Arrow *arrow = &check->arrows.values[i];
        Value given;
        noxMapGet(vm->checkNames, OBJ_VAL(arrow->name), &given);
        if (!AS_BOOL(given) && !builtInHas(vm, arrow->name)) {
            warn(vm, arrow->place, "Nothing in the program has a '%s' to call.", arrow->name->chars);
        }
    }
}

static void reportCalls(VM *vm) {
    const Check *check = vm->check;
    for (int i = 0; i < check->calls.count; i++) {
        const Call *call = &check->calls.values[i];
        if (check->units.values[call->place.unit].state == UNIT_COMPILED) {
            reportArity(vm, call->place, call->name, variableArity(vm, call->variable), call->args);
        }
    }
}

// Follows the imports from the unit [index], and reports the import that
// leads back to a module still being imported: running it is an error.
static void reportCircles(VM *vm, int index) {
    Unit *unit = &vm->check->units.values[index];
    unit->visit = 1;
    for (int i = 0; i < unit->imports.count; i++) {
        const Import *import = &unit->imports.values[i];
        const Unit *module = &vm->check->units.values[import->module];
        if (module->visit == 1) {
            warn(vm, import->place, "Cyclic import of module '%s'.", module->name->chars);
        } else if (module->visit == 0) {
            reportCircles(vm, import->module);
        }
    }
    unit->visit = 2;
}

static void reportMember(VM *vm, const Member *member) {
    const Unit *module = &vm->check->units.values[member->module];
    const char *name = module->name->chars;
    Value value;
    bool known = module->state == UNIT_BUILT_IN ? builtInModule(vm, module) != NULL : module->exportsKnown;
    bool has = findExport(module, member->field) != NULL || builtInMember(vm, module, member->field, &value);
    if (member->isWrite) {
        warn(vm, member->place, "A module cannot be changed (%s).", name);
    } else if (known && !has) {
        warn(vm, member->place, "Module '%s' has no '%s'.", name, member->field->chars);
    } else {
        reportArity(vm, member->place, member->field, memberArity(vm, module, member->field), member->args);
    }
}

// What takes the whole program to tell.
static void reportProgram(VM *vm) {
    const Check *check = vm->check;
    for (int i = 0; i < check->units.count; i++) {
        const Unit *unit = &check->units.values[i];
        if (unit->state == UNIT_FAILED) {
            continue;
        }

        // What a module gives out is read by name: one map written out.
        if (i > 0 && unit->state == UNIT_COMPILED && !unit->exportsKnown) {
            warn(vm, unit->unknownReturn, "A module gives out what it has with one map at its end" NOX_WRITE("return [= a, b];") ".");
        }

        for (int j = 0; j < unit->members.count; j++) {
            reportMember(vm, &unit->members.values[j]);
        }

        // An import of the top level is a global variable, which any
        // script may use: unused only if none does (a local one is told
        // when its scope ends). `import m as _m;` is imported for what it
        // does when it runs.
        for (int j = 0; j < unit->imports.count; j++) {
            int slot = unit->imports.values[j].slot;
            const char *name = slot >= 0 ? vm->globalInfo.values[slot].name->chars : "_";
            if (name[0] != '_' && factsOf(vm, slot)->usedBy < 0) {
                warn(vm, unit->imports.values[j].place, "'%s' is never used.", name);
            }
        }

        for (int j = 0; j < unit->globals.count; j++) {
            int slot = unit->globals.values[j].slot;
            if (isUndefined(vm, slot)) {
                warn(vm, unit->globals.values[j].place, "Undefined variable '%s'.", vm->globalInfo.values[slot].name->chars);
            }
        }
    }

    reportClasses(vm);
    reportCalls(vm);
    reportArrows(vm);
    reportCircles(vm, 0);
}

/* Names */

void noxCheckGlobalDeclared(VM *vm, int slot, const Token *name) {
    GlobalFacts *facts = factsOf(vm, slot);
    facts->declarations++;
    facts->declared = placeOf(vm, name);
    facts->function = -1;  // Until noxCheckFunction says more.
    noxCheckName(vm, name, name);
}

// Makes a name to tell; NULL if no one asked, or it has no text of its own.
static NameUse *addName(VM *vm, NameKind kind, const Token *name) {
    Place place = placeOf(vm, name);
    if (vm->check->nameFn == NULL || place.length == 0) {
        return NULL;
    }
    NameUse *use = ADD(vm, NameUse, vm->check->names);
    use->kind = kind;
    use->place = place;
    use->module = use->scopeEnd = -1;
    return use;
}

int noxCheckName(VM *vm, const Token *name, const Token *declared) {
    NameUse *use = addName(vm, NAME_LOCAL, name);
    if (use == NULL) {
        return -1;
    }
    use->declared = placeOf(vm, declared);
    return vm->check->names.count - 1;
}

void noxCheckScopeEnd(VM *vm, int name, const Token *last) {
    if (name >= 0) {
        // After what was just read (a brace), or at the end.
        Place place = placeOf(vm, last);
        int end = (int)(vm->check->sourceEnd - vm->check->source);
        vm->check->names.values[name].scopeEnd = place.offset >= 0 ? place.offset + place.length : end;
    }
}

void noxCheckGlobalUse(VM *vm, int slot, const Token *name) {
    GlobalFacts *facts = factsOf(vm, slot);
    if (facts->usedBy != vm->check->current) {
        // The first use of a name in a script is where it is reported.
        facts->usedBy = vm->check->current;
        GlobalUse *use = ADD(vm, GlobalUse, currentUnit(vm)->globals);
        use->slot = slot;
        use->place = placeOf(vm, name);
    }
    NameUse *use = addName(vm, NAME_GLOBAL, name);
    if (use != NULL) {
        use->target = slot;
    }
}

void noxCheckModuleName(VM *vm, const Token *path, int module) {
    NameUse *use = addName(vm, NAME_MODULE, path);
    if (use != NULL) {
        use->target = module;
    }
}

// The name [name], which was told last, or nearly: it is what was just
// compiled. NULL if it is not to be told.
static NameUse *justTold(VM *vm, const Token *name) {
    const Check *check = vm->check;
    Place place = placeOf(vm, name);
    for (int i = check->names.count - 1; i >= 0; i--) {
        if (check->names.values[i].place.offset == place.offset) {
            return &check->names.values[i];
        }
    }
    return NULL;
}

void noxCheckBinds(VM *vm, const Token *name, int module, bool fixed) {
    NameUse *use = justTold(vm, name);
    if (use != NULL) {
        use->module = module;
        use->fixed = fixed;
    }
}

void noxCheckAlone(VM *vm, const Token *name) {
    NameUse *use = justTold(vm, name);
    if (use != NULL) {
        use->alone = true;
    }
}

// A name at [place], with no declaration and no module yet.
static NoxName plainName(const Check *check, NoxNameKind kind, Place place) {
    NoxName name;
    memset(&name, 0, sizeof(name));
    name.kind = kind;
    name.chunk = check->units.values[place.unit].name->chars;
    name.line = place.line;
    name.offset = place.offset;
    name.length = place.length;
    name.declOffset = -1;
    name.scopeEnd = -1;
    return name;
}

static void setDeclared(const Check *check, NoxName *name, Place place) {
    name->declChunk = check->units.values[place.unit].name->chars;
    name->declOffset = place.offset;
    name->declLength = place.length;
}

// Tells the observer every name (see noxCheck).
static void tellNames(VM *vm) {
    const Check *check = vm->check;
    for (int i = 0; i < check->names.count; i++) {
        const NameUse *use = &check->names.values[i];
        NoxName name = plainName(check, use->kind == NAME_MODULE ? NOX_NAME_MODULE : NOX_NAME_VARIABLE, use->place);
        name.fixed = use->fixed;
        name.alone = use->alone;
        name.scopeEnd = use->scopeEnd;
        int module = use->kind == NAME_MODULE ? use->target : use->module;
        if (module >= 0) {
            name.module = check->units.values[module].name->chars;
        }
        if (use->kind == NAME_LOCAL) {
            setDeclared(check, &name, use->declared);
        } else if (use->kind == NAME_GLOBAL && factsOf(vm, use->target)->declarations > 0) {
            setDeclared(check, &name, factsOf(vm, use->target)->declared);
        }
        check->nameFn(vm, &name, check->nameData);
    }

    for (int i = 0; i < check->units.count; i++) {
        const Unit *unit = &check->units.values[i];
        // `shapes.area`: the key of the map the module returns.
        for (int j = 0; j < unit->members.count; j++) {
            const Member *member = &unit->members.values[j];
            const Unit *module = &check->units.values[member->module];
            const Export *key = module->state == UNIT_COMPILED ? findExport(module, member->field) : NULL;
            NoxName name = plainName(check, NOX_NAME_FIELD, member->place);
            name.module = module->name->chars;
            if (key != NULL) {
                setDeclared(check, &name, key->place);
            }
            check->nameFn(vm, &name, check->nameData);
        }
        // A key stands for itself.
        for (int j = 0; j < unit->exports.count && unit->state == UNIT_COMPILED; j++) {
            const Export *key = &unit->exports.values[j];
            NoxName name = plainName(check, NOX_NAME_FIELD, key->place);
            name.module = unit->name->chars;
            name.alone = key->alone;
            setDeclared(check, &name, key->place);
            check->nameFn(vm, &name, check->nameData);
        }
    }
}

/* The check */

static void compileUnit(VM *vm, int index, const char *source) {
    Check *check = vm->check;
    check->current = index;
    check->source = source;
    check->sourceEnd = source + strlen(source);
    check->selfName = -1;
    ObjFunction *function = noxCompile(vm, currentUnit(vm)->name->chars, source, index > 0);

    Unit *unit = currentUnit(vm);
    if (function == NULL) {
        // The compiler has said why.
        check->findings++;
        unit->state = UNIT_FAILED;
        unit->exportsKnown = false;
        return;
    }
    unit->state = UNIT_COMPILED;
    if (unit->returns == 0) {
        unit->exportsKnown = true;  // It returns nil: there is nothing to read of it.
    }
}

// Leaves the source of a module on the stack, as an import does. False,
// with nothing pushed, if there is none.
static bool pushSource(VM *vm, const char *name) {
    if (vm->config.load == NULL || !noxEnsureStack(vm, 2)) {
        return false;
    }
    bool found = noxPushSource(vm, name);

    // An error of the loader means no source; nothing is running that
    // could catch it.
    vm->errorState = ERROR_NONE;
    vm->errorHasValue = false;
    vm->errorValue = NIL_VAL;
    return found;
}

static void freeCheck(VM *vm, Check *check) {
    for (int i = 0; i < check->units.count; i++) {
        Unit *unit = &check->units.values[i];
        FREE_LIST(vm, Export, unit->exports);
        FREE_LIST(vm, Member, unit->members);
        FREE_LIST(vm, GlobalUse, unit->globals);
        FREE_LIST(vm, Import, unit->imports);
    }
    for (int i = 0; i < check->classes.count; i++) {
        FREE_LIST(vm, ClassMember, check->classes.values[i].members);
        FREE_LIST(vm, SelfUse, check->classes.values[i].uses);
    }
    FREE_LIST(vm, Unit, check->units);
    FREE_LIST(vm, ClassInfo, check->classes);
    FREE_LIST(vm, Callable, check->functions);
    FREE_LIST(vm, Call, check->calls);
    FREE_LIST(vm, Arrow, check->arrows);
    FREE_LIST(vm, NameUse, check->names);
    FREE_ARRAY(vm, GlobalFacts, check->globals, check->globalCount);
    FREE(vm, Check, check);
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
    if (vm->checkNames == NULL) {
        vm->checkNames = noxNewMap(vm);
    }

    Check *check = ALLOCATE(vm, Check);
    memset(check, 0, sizeof(Check));
    check->nameFn = nameFn;
    check->nameData = nameData;
    vm->check = check;

    addUnit(vm, name, (int)strlen(name));
    compileUnit(vm, 0, source);

    // Compiling a module may add the modules it imports to the end.
    for (int i = 1; i < check->units.count; i++) {
        Unit *unit = &check->units.values[i];
        if (unit->state != UNIT_WAITING) {
            continue;
        }
        if (!pushSource(vm, unit->name->chars)) {
            unit->state = UNIT_FAILED;
            warn(vm, unit->imported, "Cannot find module '%s'.", unit->name->chars);
            continue;
        }
        // The source stays on the stack while it is compiled.
        compileUnit(vm, i, noxCString(vm, AS_STRING(vm->exec.stackTop[-1])));
        vm->exec.stackTop--;
    }

    reportProgram(vm);
    if (nameFn != NULL) {
        tellNames(vm);
    }

    bool clean = check->findings == 0;
    freeCheck(vm, check);
    vm->check = NULL;
    if (vm->nativeDepth == 0 && vm->memoryFailed) {
        vm->memoryFailed = false;
        noxAcquireReserve(vm);
    }
    return clean;
}
