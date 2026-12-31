/*
 * Tests for the public C API (include/nox.h). Built and run by `make test`.
 */

#include <locale.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nox.h"

static int failures = 0;
static int checks = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        checks++;                                                            \
        if (!(condition)) {                                                  \
            failures++;                                                      \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #condition);                                             \
        }                                                                    \
    } while (0)

/* Captured output and errors. */

static char output[4096];
static char errors[4096];

static void append(char *buffer, const char *text) {
    size_t used = strlen(buffer);
    snprintf(buffer + used, 4096 - used, "%s", text);
}

static void captureWrite(NoxVM *vm, const char *text) {
    append(output, text);
}

static void captureError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    char buffer[600];
    switch (type) {
        case NOX_ERROR_SYNTAX:
            snprintf(buffer, sizeof(buffer), "[syntax %s:%d] %s\n", chunk, line, message);
            break;
        case NOX_ERROR_WARNING:
            snprintf(buffer, sizeof(buffer), "[warning %s:%d] %s\n", chunk, line, message);
            break;
        case NOX_ERROR_RUNTIME:
            snprintf(buffer, sizeof(buffer), "[runtime] %s\n", message);
            break;
        case NOX_ERROR_TRACE:
            snprintf(buffer, sizeof(buffer), "[trace %s:%d]\n", chunk != NULL ? chunk : "-", line);
            break;
    }
    append(errors, buffer);
}

/* A counting allocator, to check that everything is freed. */

static long liveAllocations = 0;

static void *countingReallocate(void *memory, size_t newSize, void *userData) {
    long *counter = (long *)userData;
    if (memory == NULL && newSize > 0) {
        (*counter)++;
    } else if (memory != NULL && newSize == 0) {
        (*counter)--;
    }

    if (newSize == 0) {
        free(memory);
        return NULL;
    }
    return realloc(memory, newSize);
}

static NoxVM *newTestVM(void) {
    output[0] = '\0';
    errors[0] = '\0';

    NoxConfig config;
    nox_init_config(&config);
    config.reallocate = countingReallocate;
    config.write = captureWrite;
    config.error = captureError;
    config.userData = &liveAllocations;

    NoxVM *vm = nox_new(&config);
    nox_open_base(vm);
    return vm;
}

/* Natives used by the tests. */

static int add(NoxVM *vm, int argc) {
    double a = nox_check_number(vm, 1);
    double b = nox_check_number(vm, 2);
    nox_push_number(vm, a + b);
    return 1;
}

static int fail(NoxVM *vm, int argc) {
    return nox_error(vm, "Failed with %d", 42);
}

// apply(f, x): calls the script function f with x from C.
static int apply(NoxVM *vm, int argc) {
    nox_push_value(vm, 1);
    nox_push_value(vm, 2);
    if (nox_call(vm, 1) != NOX_OK) {
        return 0;  // The error propagates on its own.
    }
    return 1;
}

static int finalized = 0;

static void finalizePoint(void *data) {
    finalized++;
}

typedef struct {
    double x, y;
} Point;

static int newPoint(NoxVM *vm, int argc) {
    Point *point = (Point *)nox_new_userdata(vm, sizeof(Point), "Point", finalizePoint);
    point->x = nox_check_number(vm, 1);
    point->y = nox_check_number(vm, 2);
    return 1;
}

static int pointX(NoxVM *vm, int argc) {
    Point *point = (Point *)nox_check_userdata(vm, 1, "Point");
    if (point == NULL) {
        return 0;
    }
    nox_push_number(vm, point->x);
    return 1;
}

// What a Point holds by itself: x and y.
static int pointGet(NoxVM *vm, int argc) {
    Point *point = (Point *)nox_check_userdata(vm, 1, "Point");
    const char *name = nox_to_string(vm, 2, NULL);
    if (point == NULL || name == NULL) {
        return nox_error_kind(vm, "name", "A point has no such field");
    }
    if (strcmp(name, "x") == 0) {
        nox_push_number(vm, point->x);
    } else if (strcmp(name, "y") == 0) {
        nox_push_number(vm, point->y);
    } else if (strcmp(name, "nothing") == 0) {
        return 0;
    } else {
        return nox_error_kind(vm, "name", "A point has no field '%s'", name);
    }
    return 1;
}

static int pointSet(NoxVM *vm, int argc) {
    Point *point = (Point *)nox_check_userdata(vm, 1, "Point");
    const char *name = nox_to_string(vm, 2, NULL);
    if (point == NULL || name == NULL || (strcmp(name, "x") != 0 && strcmp(name, "y") != 0)) {
        return nox_error_kind(vm, "name", "A point has no such field to set");
    }
    double value = nox_check_number(vm, 3);
    if (name[0] == 'x') {
        point->x = value;
    } else {
        point->y = value;
    }
    return 0;
}

// point + point, point + number and number + point: an operator of the
// type. A number on the left hands the question to the right operand, so
// either argument may be the number.
static int pointAdd(NoxVM *vm, int argc) {
    Point *a = (Point *)nox_test_userdata(vm, 1, "Point");
    Point *b = (Point *)nox_test_userdata(vm, 2, "Point");
    if ((a == NULL && !nox_is_number(vm, 1)) || (b == NULL && !nox_is_number(vm, 2))) {
        nox_check_userdata(vm, a == NULL && !nox_is_number(vm, 1) ? 1 : 2, "Point");
        return 0;
    }
    double ax = a != NULL ? a->x : nox_to_number(vm, 1);
    double ay = a != NULL ? a->y : nox_to_number(vm, 1);
    double bx = b != NULL ? b->x : nox_to_number(vm, 2);
    double by = b != NULL ? b->y : nox_to_number(vm, 2);
    Point *sum = (Point *)nox_new_userdata(vm, sizeof(Point), "Point", finalizePoint);
    sum->x = ax + bx;
    sum->y = ay + by;
    return 1;
}

static int pointNegate(NoxVM *vm, int argc) {
    Point *a = (Point *)nox_check_userdata(vm, 1, "Point");
    if (a == NULL) {
        return 0;
    }
    Point *result = (Point *)nox_new_userdata(vm, sizeof(Point), "Point", finalizePoint);
    result->x = -a->x;
    result->y = -a->y;
    return 1;
}

static int pointEqual(NoxVM *vm, int argc) {
    Point *a = (Point *)nox_check_userdata(vm, 1, "Point");
    Point *b = (Point *)nox_check_userdata(vm, 2, "Point");
    if (a == NULL || b == NULL) {
        return 0;
    }
    nox_push_bool(vm, a->x == b->x && a->y == b->y);
    return 1;
}

// Points are ordered by their x.
static int pointLess(NoxVM *vm, int argc) {
    Point *a = (Point *)nox_check_userdata(vm, 1, "Point");
    Point *b = (Point *)nox_check_userdata(vm, 2, "Point");
    if (a == NULL || b == NULL) {
        return 0;
    }
    nox_push_bool(vm, a->x < b->x);
    return 1;
}

// length(point): a function of the type, reading the point's own fields.
static int pointLength(NoxVM *vm, int argc) {
    Point *point = (Point *)nox_check_userdata(vm, 1, "Point");
    if (point == NULL) {
        return 0;
    }
    nox_push_number(vm, point->x * point->x + point->y * point->y);
    return 1;
}

/* Tests */

static void testOutputAndErrors(void) {
    NoxVM *vm = newTestVM();

    CHECK(nox_eval(vm, "script", "print(1 + 2);") == NOX_OK);
    CHECK(strcmp(output, "3\n") == 0);

    CHECK(nox_eval(vm, "script", "var;") == NOX_SYNTAX_ERROR);
    CHECK(strstr(errors, "[syntax script:1] Expect name near ';'.") != NULL);

    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "fun f() { return -nil; }\nf();") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] Operand must be a number (got nil).\n[trace f:1]\n[trace script:2]\n") != NULL);

    // The VM keeps working after errors.
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(\"still alive\");") == NOX_OK);
    CHECK(strcmp(output, "still alive\n") == 0);
    CHECK(nox_get_top(vm) == 0);

    nox_free(vm);
}

static void testNatives(void) {
    NoxVM *vm = newTestVM();
    nox_register(vm, "add", add);
    nox_register(vm, "fail", fail);

    CHECK(nox_eval(vm, "script", "print(add(2, 3));") == NOX_OK);
    CHECK(strcmp(output, "5\n") == 0);

    CHECK(nox_eval(vm, "script", "add(1, \"x\");") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] Bad argument #2 to 'add' (number expected, got string).") != NULL);

    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "add(1);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "(number expected, got no value)") != NULL);

    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "fail();") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] Failed with 42.") != NULL);

    nox_free(vm);
}

static void testCallFromC(void) {
    NoxVM *vm = newTestVM();

    CHECK(nox_eval(vm, "script", "fun greet(name) { return \"Hello, \" .. name; }") == NOX_OK);

    CHECK(nox_get_global(vm, "greet") == NOX_TYPE_FUNCTION);
    nox_push_string(vm, "Nox");
    CHECK(nox_call(vm, 1) == NOX_OK);
    CHECK(nox_get_top(vm) == 1);
    CHECK(strcmp(nox_to_string(vm, -1, NULL), "Hello, Nox") == 0);
    nox_pop(vm, 1);

    // A failing call is unwound and leaves the stack as it was.
    CHECK(nox_eval(vm, "script", "fun broken(x) { return x + nil; }") == NOX_OK);
    nox_push_number(vm, 7);  // Something below the call that must survive.
    nox_get_global(vm, "broken");
    nox_push_number(vm, 1);
    CHECK(nox_call(vm, 1) == NOX_RUNTIME_ERROR);
    CHECK(nox_get_top(vm) == 1);
    CHECK(nox_to_number(vm, -1) == 7);
    nox_set_top(vm, 0);

    // Calling a native directly.
    nox_register(vm, "add", add);
    nox_get_global(vm, "add");
    nox_push_number(vm, 40);
    nox_push_number(vm, 2);
    CHECK(nox_call(vm, 2) == NOX_OK);
    CHECK(nox_to_number(vm, -1) == 42);
    nox_pop(vm, 1);

    nox_free(vm);
}

static void testReentrancy(void) {
    NoxVM *vm = newTestVM();
    nox_register(vm, "apply", apply);

    CHECK(nox_eval(vm, "script",
                   "fun double(x) { return x * 2; }\n"
                   "fun twice(x) { return apply(double, apply(double, x)); }\n"
                   "print(apply(twice, 5));") == NOX_OK);
    CHECK(strcmp(output, "20\n") == 0);

    // An error deep inside C -> script -> C -> script reaches the host once.
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script",
                   "fun bad(x) { return x .. -x; }\n"
                   "fun outer(x) { return apply(bad, x); }\n"
                   "apply(outer, \"s\");") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] Operand must be a number (local 'x' is a string).") != NULL);
    CHECK(strstr(strstr(errors, "[runtime]") + 1, "[runtime]") == NULL);
    // The trace has the C functions between the script ones, as line 0.
    CHECK(strstr(errors, "[trace bad:1]\n[trace apply:0]\n[trace outer:2]\n[trace apply:0]\n[trace script:3]\n") != NULL);

    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(apply(double, 21));") == NOX_OK);
    CHECK(strcmp(output, "42\n") == 0);

    nox_free(vm);
}

static void testStackAndGlobals(void) {
    NoxVM *vm = newTestVM();

    nox_push_nil(vm);
    nox_push_bool(vm, false);
    nox_push_number(vm, 1.5);
    nox_push_lstring(vm, "a\0b", 3);
    CHECK(nox_get_top(vm) == 4);
    CHECK(nox_type(vm, 1) == NOX_TYPE_NIL);
    CHECK(nox_type(vm, -3) == NOX_TYPE_BOOL);
    CHECK(nox_type(vm, 3) == NOX_TYPE_NUMBER);
    CHECK(nox_type(vm, 4) == NOX_TYPE_STRING);
    CHECK(nox_type(vm, 5) == NOX_TYPE_NONE);
    CHECK(!nox_to_bool(vm, 2));
    CHECK(nox_to_bool(vm, 3));

    size_t length;
    CHECK(nox_to_string(vm, 4, &length) != NULL && length == 3);
    CHECK(nox_to_string(vm, 3, NULL) == NULL);
    CHECK(strcmp(nox_stringify(vm, 3, NULL), "1.5") == 0);
    CHECK(nox_get_top(vm) == 5);

    nox_set_top(vm, 2);
    CHECK(nox_get_top(vm) == 2);
    nox_set_top(vm, 6);
    CHECK(nox_type(vm, 6) == NOX_TYPE_NIL);
    nox_set_top(vm, 0);

    nox_push_number(vm, 99);
    nox_set_global(vm, "answer");
    CHECK(nox_get_top(vm) == 0);
    CHECK(nox_eval(vm, "script", "print(answer);") == NOX_OK);
    CHECK(strcmp(output, "99\n") == 0);
    CHECK(nox_get_global(vm, "missing") == NOX_TYPE_NIL);
    nox_pop(vm, 1);

    CHECK(nox_check_stack(vm, 10000));

    nox_free(vm);
}

static void testHandles(void) {
    NoxVM *vm = newTestVM();

    CHECK(nox_eval(vm, "script", "fun make() { var s = \"kept\"; fun get() { return s; } return get; }") == NOX_OK);
    nox_get_global(vm, "make");
    CHECK(nox_call(vm, 0) == NOX_OK);
    NoxHandle *get = nox_ref(vm, -1);
    nox_pop(vm, 1);

    // Produce plenty of garbage so the collector runs.
    CHECK(nox_eval(vm, "script", "make = nil; var i = 0; for i < 50000 { var g = \"garbage\" .. i; i = i + 1; }") == NOX_OK);

    nox_push_ref(vm, get);
    CHECK(nox_call(vm, 0) == NOX_OK);
    CHECK(strcmp(nox_to_string(vm, -1, NULL), "kept") == 0);
    nox_pop(vm, 1);
    nox_unref(vm, get);

    // A handle that is never released is freed with the VM.
    nox_push_string(vm, "leaked on purpose");
    nox_ref(vm, -1);
    nox_pop(vm, 1);

    nox_free(vm);
}

static void testUserdata(void) {
    finalized = 0;
    NoxVM *vm = newTestVM();
    nox_register(vm, "Point", newPoint);
    nox_register(vm, "pointX", pointX);

    CHECK(nox_eval(vm, "script", "var p = Point(3, 4); print(pointX(p)); print(p);") == NOX_OK);
    CHECK(strcmp(output, "3\nuserdata\n") == 0);

    CHECK(nox_eval(vm, "script", "pointX(\"nope\");") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "(Point expected, got string)") != NULL);

    // Without fields a userdata cannot be indexed.
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "p.x;") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "This userdata has no fields (global 'p' is a userdata)") != NULL);

    // The fields of a type: a map every Point reads from, also the ones
    // that exist already.
    nox_new_map(vm);
    nox_push_cfunction(vm, pointX, "x");
    nox_set_field(vm, -2, "x");
    nox_push_string(vm, "Point");
    nox_set_field(vm, -2, "kind");
    CHECK(nox_set_userdata_fields(vm, "Point"));
    CHECK(nox_get_top(vm) == 0);

    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "var q = Point(7, 8); print(p.x(p), q.x(q), q.kind, q[\"kind\"], q.missing);") == NOX_OK);
    CHECK(strcmp(output, "3 7 Point Point nil\n") == 0);

    // The fields survive collections, and scripts cannot assign to them.
    CHECK(nox_eval(vm, "script", "var junk = []; for i in range(5000) { junk[#junk] = [i]; } junk = nil;") == NOX_OK);
    nox_gc_collect(vm);
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(q.x(q)); try { q.kind = 1; } else e { print(e.kind); } print(q.kind);") == NOX_OK);
    CHECK(strcmp(output, "7\ntype\nPoint\n") == 0);

    // A missing function is an ordinary error.
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "q.move(q, 1);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Can only call functions and fibers (field 'move' is nil)") != NULL);

    // A arrow call passes the userdata itself as the first argument.
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(q->x(), p->x());") == NOX_OK);
    CHECK(strcmp(output, "7 3\n") == 0);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "q->move(1);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Can only call functions and fibers (method 'move' is nil)") != NULL);

    // Only a map will do, and another tag has no fields.
    nox_push_number(vm, 1);
    CHECK(!nox_set_userdata_fields(vm, "Point"));
    CHECK(nox_get_top(vm) == 0);
    nox_new_userdata(vm, 8, "Other", NULL);
    nox_push_string(vm, "x");
    CHECK(!nox_get_index(vm, -2));
    nox_pop(vm, 2);

    // Replacing the fields changes them for every Point.
    nox_new_map(vm);
    nox_push_number(vm, 2);
    nox_set_field(vm, -2, "dimensions");
    CHECK(nox_set_userdata_fields(vm, "Point"));
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(q.dimensions, q.kind);") == NOX_OK);
    CHECK(strcmp(output, "2 nil\n") == 0);

    // What each Point holds by itself goes through the type's get and set
    // functions; the shared fields come first.
    nox_new_map(vm);
    nox_push_cfunction(vm, pointLength, "length");
    nox_set_field(vm, -2, "length");
    CHECK(nox_set_userdata_fields(vm, "Point"));
    nox_set_userdata_access(vm, "Point", pointGet, pointSet);

    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(q.x, q.y, q[\"x\"], q.nothing, q.length(q)); q.x = 1; q.y += 2; print(q.x, q.y); q.x = 5; print(q.length(q));") == NOX_OK);
    CHECK(strcmp(output, "7 8 7 nil 113\n1 10\n125\n") == 0);

    // A arrow call finds the shared function and one the getter gives.
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(q->length()); try { q->x(); } else e { print(e.message); } try { q->z(); } else e { print(e.message); }") == NOX_OK);
    CHECK(strcmp(output, "125\nCan only call functions and fibers (got a number)\nA point has no field 'z'\n") == 0);

    // The host reads the shared fields only.
    nox_get_global(vm, "q");
    CHECK(nox_get_field(vm, -1, "length") == NOX_TYPE_FUNCTION);
    CHECK(nox_get_field(vm, -2, "x") == NOX_TYPE_NIL);
    CHECK(nox_get_class(vm, -3) == NOX_TYPE_NIL);
    nox_pop(vm, 4);

    // A place that calls a function of points, of objects and of maps in turn,
    // and of points once more after they have other fields.
    nox_new_map(vm);
    nox_push_string(vm, "shape");
    nox_set_field(vm, -2, "family");
    nox_push_cfunction(vm, pointLength, "length");
    nox_set_field(vm, -2, "length");
    output[0] = '\0';
    CHECK(nox_eval(vm, "script",
                   "class Line { var a = 1; fun other(self) { 0 } fun length(self) { self.a } }\n"
                   "fun lengths() { for shape in [q, Line(), [size = 9, length = fun(self) { self.size }], q] { shape->length() } }\n"
                   "print(lengths());") == NOX_OK);
    CHECK(strcmp(output, "[125, 1, 9, 125]\n") == 0);
    CHECK(nox_set_userdata_fields(vm, "Point"));
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(lengths(), q.family, q.x);") == NOX_OK);
    CHECK(strcmp(output, "[125, 1, 9, 125] shape 5\n") == 0);

    // Each point has its own, and they survive the collector moving on.
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "var points = for i in range(300) { Point(i, i * 2) }; var sum = 0; for point in points { point.x += 1; sum += point.x + point.y; } print(sum, p.x);") == NOX_OK);
    CHECK(strcmp(output, "134850 3\n") == 0);

    // Errors from get and set are ordinary errors, where the script is.
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "fun peek(point) { return point.z; }\ntry { peek(q); } else e { print(e.kind, e.message, e.line, e.trace[0].name); }\ntry { q.x = \"wide\"; } else e { print(e.kind); }\ntry { q.z = 1; } else e { print(e.message); }") == NOX_OK);
    CHECK(strcmp(output, "name A point has no field 'z' 1 peek\nargument\nA point has no such field to set\n") == 0);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "q.z;") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] A point has no field 'z'.\n[trace script:1]\n") != NULL);

    // Operators: functions of the shared fields named after the sign, as
    // in a class. The left operand's type is asked.
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "var a = Point(1, 2); var b = Point(10, 20); try { a + b; } else e { print(e.kind, e.message); } print(a == b, a != b, a == a);") == NOX_OK);
    CHECK(strcmp(output, "type Point has no operator '+'\nfalse true true\n") == 0);
    nox_new_map(vm);
    nox_push_cfunction(vm, pointLength, "length");
    nox_set_field(vm, -2, "length");
    nox_push_cfunction(vm, pointAdd, "+");
    nox_set_field(vm, -2, "+");
    nox_push_cfunction(vm, pointNegate, "-");
    nox_set_field(vm, -2, "unary -");
    nox_push_cfunction(vm, pointEqual, "==");
    nox_set_field(vm, -2, "==");
    nox_push_cfunction(vm, pointLess, "<");
    nox_set_field(vm, -2, "<");
    CHECK(nox_set_userdata_fields(vm, "Point"));
    output[0] = '\0';
    CHECK(nox_eval(vm, "script",
                   "var bag = [=];\n"
                   "var c = a + b; print(c.x, c.y); c = a + 5; print(c.x, c.y); c += b; print(c.x, c.y);\n"
                   "c = -a; print(c.x, c.y);\n"
                   "print(a == Point(1, 2), a != Point(1, 2), a == b, a != b, a == 1, a != nil, a == bag);\n"
                   "print(a < b, a > b, b > a, 1 < 2 < 3);\n"
                   "try { a - b; } else e { print(e.kind, e.message); }\n"
                   "print(a <= b, a <= a, b <= a, a >= b, a >= Point(1, 2));\n"
                   "c = 1 + a; print(c.x, c.y);\n"
                   "try { 1 - a; } else e { print(e.message); }\n"
                   "var spots = [b, Point(1, 2), Point(0, 0)];\n"
                   "print(Point(1, 2) in spots, Point(5, 5) in spots, Point(5, 5) not in spots);\n"
                   "try { a + \"x\"; } else e { print(e.kind); }\n"
                   "var sum = Point(0, 0); for i in range(1000) { sum = sum + Point(i, 1); } print(sum.x, sum.y);") == NOX_OK);
    CHECK(strcmp(output, "11 22\n6 7\n16 27\n-1 -2\ntrue false false true false true false\ntrue false true true\n"
                         "type Point has no operator '-'\ntrue true false false true\n2 3\nPoint has no operator '-'\ntrue false true\nargument\n499500 1000\n") == 0);
    // A userdata of a type without fields is compared and refused as before.
    nox_new_userdata(vm, 8, "Bare", NULL);
    nox_set_global(vm, "bare");
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(bare == bare, bare == a, a == bare); try { bare + 1; } else e { print(e.message); }") == NOX_OK);
    CHECK(strcmp(output, "true false false\nOperands must be numbers (global 'bare' is a userdata)\n") == 0);

    // The host's own reads see the shared fields only.
    nox_get_global(vm, "q");
    CHECK(nox_get_field(vm, -1, "length") == NOX_TYPE_FUNCTION);
    CHECK(nox_get_field(vm, -2, "x") == NOX_TYPE_NIL);
    nox_pop(vm, 3);

    // Without a set function assigning is an error; without get, a field
    // that is not shared is nil.
    nox_set_userdata_access(vm, "Point", NULL, NULL);
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(q.x); try { q.x = 1; } else e { print(e.message); }") == NOX_OK);
    CHECK(strcmp(output, "nil\nThe fields of this userdata cannot be assigned (global 'q' is a userdata)\n") == 0);

    // Unreachable points are finalized by the collector...
    CHECK(nox_eval(vm, "script", "points = nil; p = nil; q = nil; var i = 0; for i < 20000 { Point(i, i); i = i + 1; }") == NOX_OK);
    // (Where objects are small, as on 32-bit systems, the loop may not
    // have filled the heap enough for a cycle to finish.)
    nox_gc_collect(vm);
    CHECK(finalized > 0);

    // ...and the rest when the VM is freed.
    nox_free(vm);
    CHECK(finalized == 22318);
}

// sum(list): adds up the numbers of a list, iterating with nox_next.
static int sumList(NoxVM *vm, int argc) {
    if (!nox_is_list(vm, 1)) {
        return nox_error(vm, "Expected a list");
    }
    double total = 0;
    nox_push_nil(vm);
    while (nox_next(vm, 1)) {
        total += nox_to_number(vm, -1);
        nox_pop(vm, 1);  // Keep the key for the next step.
    }
    nox_push_number(vm, total);
    return 1;
}

static void testClasses(void) {
    NoxVM *vm = newTestVM();

    CHECK(nox_eval(vm, "script",
                   "class Enemy {\n"
                   "  var hp = 10;\n"
                   "  var items = [];\n"
                   "  var x;\n"
                   "  fun init(self, x) { self.x = x; }\n"
                   "  fun hit(self, n) { self.hp -= n; return self.hp; }\n"
                   "}\n"
                   "class Crate { var items = [1]; }") == NOX_OK);

    // The host makes an object by calling the class.
    nox_get_global(vm, "Enemy");
    CHECK(nox_type(vm, -1) == NOX_TYPE_MAP);
    nox_push_number(vm, 7);
    CHECK(nox_call(vm, 1) == NOX_OK);
    CHECK(nox_type(vm, -1) == NOX_TYPE_MAP);
    CHECK(nox_get_field(vm, -1, "x") == NOX_TYPE_NUMBER && nox_to_number(vm, -1) == 7);
    CHECK(nox_get_field(vm, -2, "items") == NOX_TYPE_LIST);
    CHECK(nox_get_field(vm, -3, "hit") == NOX_TYPE_FUNCTION);
    nox_pop(vm, 3);

    // Its fields are fixed for the host too, and it keeps its class.
    nox_push_number(vm, 3);
    CHECK(nox_set_field(vm, -2, "hp"));
    nox_push_number(vm, 3);
    CHECK(!nox_set_field(vm, -2, "speed"));
    CHECK(nox_get_field(vm, -1, "speed") == NOX_TYPE_NIL);
    CHECK(nox_get_class(vm, -2) == NOX_TYPE_MAP);
    CHECK(nox_get_field(vm, -1, "hit") == NOX_TYPE_FUNCTION);
    CHECK(nox_get_class(vm, -2) == NOX_TYPE_NIL);  // (A class is no object.)
    nox_pop(vm, 4);
    nox_set_global(vm, "made");
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(made, made is Enemy, made->hit(1));") == NOX_OK);
    CHECK(strcmp(output, "Enemy [hp = 2, items = [], x = 7] true 2\n") == 0);

    // A class with initializers and no init, and the wrong arguments.
    nox_get_global(vm, "Crate");
    CHECK(nox_call(vm, 0) == NOX_OK);
    CHECK(nox_get_field(vm, -1, "items") == NOX_TYPE_LIST);
    nox_pop(vm, 2);
    CHECK(nox_get_top(vm) == 0);
    nox_get_global(vm, "Enemy");
    errors[0] = '\0';
    CHECK(nox_call(vm, 0) == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Expect 1 argument to make Enemy but got 0") != NULL);
    CHECK(nox_get_top(vm) == 0);

    nox_free(vm);
}

static int shout(NoxVM *vm, int argc) {
    (void)argc;
    const char *text = nox_to_string(vm, 1, NULL);
    nox_push_string(vm, text != NULL && text[0] == 'h' ? "HEY" : "?");
    return 1;
}

static void testTypeMethods(void) {
    // Without the libraries the built-in types have no methods.
    NoxVM *vm = newTestVM();
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "\"hey\"->upper();") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "This value has no methods (got a string)") != NULL);

    // A module registered as string gives strings their methods.
    nox_new_map(vm);
    nox_push_cfunction(vm, shout, "shout");
    nox_set_field(vm, -2, "shout");
    nox_register_module(vm, "string");
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "var junk = for i in range(20000) { [i] }; junk = nil; print(\"hey\"->shout());") == NOX_OK);
    CHECK(strcmp(output, "HEY\n") == 0);
    nox_free(vm);
}

static int counter(NoxVM *vm, int argc) {
    // Upvalue 1 is the count so far, upvalue 2 the step.
    (void)argc;
    nox_push_upvalue(vm, 1);
    nox_push_upvalue(vm, 2);
    double next = nox_to_number(vm, -2) + nox_to_number(vm, -1);
    nox_pop(vm, 2);
    nox_push_number(vm, next);
    CHECK(nox_set_upvalue(vm, 1));
    // There is no third one: reading gives nil and writing fails.
    nox_push_upvalue(vm, 3);
    CHECK(nox_is_nil(vm, -1));
    CHECK(!nox_set_upvalue(vm, 3));
    nox_push_upvalue(vm, 0);
    CHECK(nox_is_nil(vm, -1));
    nox_pop(vm, 1);
    nox_push_number(vm, next);
    return 1;
}

static int greeting(NoxVM *vm, int argc) {
    (void)argc;
    nox_push_upvalue(vm, 1);
    return 1;
}

static void testNativeClosures(void) {
    NoxVM *vm = newTestVM();

    // Two counters from one C function, each with values of its own.
    nox_push_number(vm, 0);
    nox_push_number(vm, 1);
    nox_push_cclosure(vm, counter, "one", 2);
    CHECK(nox_get_top(vm) == 1);
    nox_set_global(vm, "one");
    nox_push_number(vm, 100);
    nox_push_number(vm, 10);
    nox_push_cclosure(vm, counter, "ten", 2);
    nox_set_global(vm, "ten");
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(one(), one(), ten(), one(), ten());") == NOX_OK);
    CHECK(strcmp(output, "1 2 110 3 120\n") == 0);

    // The values are kept alive by the function and by nothing else.
    nox_push_string(vm, "a greeting that is long enough not to be shared with others");
    nox_push_cclosure(vm, greeting, "greeting", 1);
    nox_set_global(vm, "greeting");
    nox_gc_collect(vm);
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "var junk = nil; for i in range(2000) { junk = [i, junk]; } junk = nil;") == NOX_OK);
    nox_gc_collect(vm);
    CHECK(nox_eval(vm, "script", "print(greeting());") == NOX_OK);
    CHECK(strcmp(output, "a greeting that is long enough not to be shared with others\n") == 0);

    // A value set while the collector is in the middle of a cycle survives.
    nox_push_nil(vm);
    nox_push_number(vm, 0);
    nox_push_cclosure(vm, counter, "late", 2);
    nox_set_global(vm, "late");

    // Outside a C function there are no such values.
    nox_push_upvalue(vm, 1);
    CHECK(nox_is_nil(vm, -1));
    CHECK(!nox_set_upvalue(vm, 1));
    CHECK(nox_get_top(vm) == 0);

    // A plain C function has none, and asking for more than the stack holds
    // takes what is there.
    nox_push_cfunction(vm, greeting, "plain");
    nox_set_global(vm, "plain");
    nox_push_number(vm, 7);
    nox_push_cclosure(vm, greeting, "seven", 5);
    CHECK(nox_get_top(vm) == 1);
    nox_set_global(vm, "seven");
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(plain(), seven());") == NOX_OK);
    CHECK(strcmp(output, "nil 7\n") == 0);
    nox_free(vm);
}

static void testNativeArity(void) {
    NoxVM *vm = newTestVM();

    // Until told otherwise a C function takes any number of arguments.
    nox_push_cfunction(vm, shout, "shout");
    output[0] = '\0';
    nox_set_global(vm, "shout");
    CHECK(nox_eval(vm, "script", "print(shout(\"hi\", 1, 2));") == NOX_OK);
    CHECK(strcmp(output, "HEY\n") == 0);

    nox_get_global(vm, "shout");
    CHECK(nox_set_arity(vm, -1, 1, 1));
    nox_pop(vm, 1);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "shout(\"hi\", 1);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Expect 1 argument to 'shout' but got 2") != NULL);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "shout();") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Expect 1 argument to 'shout' but got 0") != NULL);
    // The error is an ordinary one of kind "arity".
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "try { shout(); } else e { print(e.kind); }") == NOX_OK);
    CHECK(strcmp(output, "arity\n") == 0);

    nox_get_global(vm, "shout");
    CHECK(nox_set_arity(vm, -1, 1, 3));
    nox_pop(vm, 1);
    CHECK(nox_eval(vm, "script", "shout(\"hi\", 1, 2);") == NOX_OK);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "shout(\"hi\", 1, 2, 3);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Expect 1 to 3 arguments to 'shout' but got 4") != NULL);

    nox_get_global(vm, "shout");
    CHECK(nox_set_arity(vm, -1, 2, -1));
    nox_pop(vm, 1);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "shout(\"hi\");") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Expect at least 2 arguments to 'shout' but got 1") != NULL);

    // The host is held to it as well.
    nox_get_global(vm, "shout");
    errors[0] = '\0';
    CHECK(nox_call(vm, 0) == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Expect at least 2 arguments to 'shout' but got 0") != NULL);
    nox_set_top(vm, 0);

    // Only C functions have an arity to set.
    nox_push_number(vm, 1);
    CHECK(!nox_set_arity(vm, -1, 0, 0));
    nox_pop(vm, 1);
    CHECK(nox_eval(vm, "script", "fun f() {}") == NOX_OK);
    nox_get_global(vm, "f");
    CHECK(!nox_set_arity(vm, -1, 0, 0));
    nox_pop(vm, 1);
    nox_free(vm);
}

static void testRedeclare(void) {
    // A name is declared once in a script, but every script the host runs
    // may declare it again: a REPL line or a reloaded file replaces it.
    NoxVM *vm = newTestVM();
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "var a = 1; var a = 2;") == NOX_SYNTAX_ERROR);
    CHECK(strstr(errors, "'a' is already declared in this script") != NULL);
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "var a = 1; fun f() { return a; }") == NOX_OK);
    CHECK(nox_eval(vm, "script", "var a = 2; print(a, f());") == NOX_OK);
    CHECK(strcmp(output, "2 2\n") == 0);
    // A script that failed to compile does not block the name.
    CHECK(nox_eval(vm, "script", "var b = 1; var b = 2;") == NOX_SYNTAX_ERROR);
    CHECK(nox_eval(vm, "script", "var b = 3; print(b);") == NOX_OK);
    CHECK(strcmp(output, "2 2\n3\n") == 0);
    nox_free(vm);
}

static void testClosedModules(void) {
    NoxVM *vm = newTestVM();

    // A registered map is closed to scripts and to the host.
    nox_new_map(vm);
    nox_push_number(vm, 60);
    nox_set_field(vm, -2, "fps");
    nox_push_value(vm, -1);
    nox_register_module(vm, "game");
    nox_push_number(vm, 30);
    CHECK(!nox_set_field(vm, -2, "fps"));
    CHECK(nox_get_field(vm, -1, "fps"));
    CHECK(nox_to_number(vm, -1) == 60);
    nox_set_top(vm, 0);

    // The host gets a module back by its name; one nobody registered or
    // imported is nil.
    CHECK(nox_get_module(vm, "game") == NOX_TYPE_MAP);
    CHECK(nox_get_field(vm, -1, "fps") == NOX_TYPE_NUMBER);
    CHECK(nox_to_number(vm, -1) == 60);
    CHECK(nox_get_module(vm, "no_such_module") == NOX_TYPE_NIL);
    nox_set_top(vm, 0);

    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "import game; game.fps = 30;") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "A module cannot be changed (game)") != NULL);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "import game; print(game.speed);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Module 'game' has no 'speed'") != NULL);
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "import game; print(game.fps, \"fps\" in game);") == NOX_OK);
    CHECK(strcmp(output, "60 true\n") == 0);

    // A constant global: scripts read it, the host may still replace it.
    nox_push_number(vm, 1);
    nox_set_global(vm, "level");
    nox_set_constant(vm, "level");
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "level = 2;") == NOX_SYNTAX_ERROR);
    CHECK(strstr(errors, "Cannot assign to 'level': it is built in") != NULL);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "var level = 2;") == NOX_SYNTAX_ERROR);
    CHECK(strstr(errors, "'level' is built in and cannot be declared again") != NULL);
    nox_push_number(vm, 3);
    nox_set_global(vm, "level");
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(level);") == NOX_OK);
    CHECK(strcmp(output, "3\n") == 0);

    // The base functions are constants as soon as they are opened.
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "print = nil;") == NOX_SYNTAX_ERROR);
    CHECK(strstr(errors, "Cannot assign to 'print': it is built in") != NULL);
    nox_free(vm);
}

static void testChosenLibraries(void) {
    // A host opens only the modules it wants its scripts to have.
    NoxVM *vm = newTestVM();
    nox_open_core(vm);
    nox_open_string(vm);

    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "import string; print(string.upper(\"a\"), \"b\"->upper(), type(1));") == NOX_OK);
    CHECK(strcmp(output, "A B number\n") == 0);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "import math;") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "math") != NULL);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "[1]->push(2);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "This value has no methods (got a list)") != NULL);

    // One more can be opened later.
    nox_open_list(vm);
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "var l = [1]; l->push(2); print(l);") == NOX_OK);
    CHECK(strcmp(output, "[1, 2]\n") == 0);
    nox_free(vm);
}

static int span(NoxVM *vm, int argc) {
    // span(from, to, step): how many steps; step may be left out.
    (void)argc;
    int from = nox_check_integer(vm, 1);
    int to = nox_check_integer(vm, 2);
    int step = nox_opt_integer(vm, 3, 1);
    double scale = nox_opt_number(vm, 4, 1.0);
    if (nox_has_error(vm)) {
        return 0;
    }
    nox_push_number(vm, (to - from) / step * scale);
    return 1;
}

static int checksText(NoxVM *vm, int argc) {
    // A string argument that is not there is NULL, of no length.
    (void)argc;
    size_t length = 7;
    const char *text = nox_check_string(vm, 1, &length);
    CHECK((text == NULL) == nox_has_error(vm));
    CHECK(text != NULL ? length == strlen(text) : length == 0);
    if (length > 3) {
        return nox_error_argument(vm, 1, "%s is longer than %d", text, 3);
    }
    return 0;
}

static int checksList(NoxVM *vm, int argc) {
    // A type with no check of its own.
    (void)argc;
    CHECK(nox_check_type(vm, 1, NOX_TYPE_LIST) != nox_has_error(vm));
    return 0;
}

static const NoxFunction toolFunctions[] = {
    {"list", checksList, 1, 1},
    {"text", checksText, 1, 1},
    {"span", span, 2, 4},
    {"shout", shout, 1, 1},
    {NULL, NULL, 0, 0},
};

static void testLibraryHelpers(void) {
    NoxVM *vm = newTestVM();
    CHECK(!nox_has_error(vm));

    // A module from a table: names, functions and argument counts.
    nox_new_library(vm, "tool", toolFunctions);
    nox_push_number(vm, 7);
    nox_set_field(vm, -2, "lucky");
    nox_register_module(vm, "tool");
    CHECK(nox_get_top(vm) == 0);

    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "import tool; print(tool.span(0, 10), tool.span(0, 10, 2), tool.span(0, 10, nil, 0.5), tool.shout(\"hi\"), tool.lucky);") == NOX_OK);
    CHECK(strcmp(output, "10 5 5 HEY 7\n") == 0);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "import tool; tool.span(0, 1.5);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Bad argument #2 to 'tool.span' (integer expected)") != NULL);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "import tool; tool.span(\"a\", 1);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Bad argument #1 to 'tool.span' (integer expected, got string)") != NULL);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "import tool; tool.span(0, 1, \"x\");") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Bad argument #3 to 'tool.span' (integer expected, got string)") != NULL);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "import tool; tool.span(0);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Expect 2 to 4 arguments to 'tool.span' but got 1") != NULL);
    CHECK(!nox_has_error(vm));
    CHECK(nox_eval(vm, "script", "import tool; tool.text(\"abc\");") == NOX_OK);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "import tool; tool.text([1]);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] Bad argument #1 to 'tool.text' (string expected, got list)") != NULL);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "import tool; tool.text(\"abcd\");") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] Bad argument #1 to 'tool.text' (abcd is longer than 3)") != NULL);

    CHECK(nox_eval(vm, "script", "import tool; tool.list([1]);") == NOX_OK);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "import tool; tool.list([a = 1]);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] Bad argument #1 to 'tool.list' (list expected, got map)") != NULL);

    // Insert and remove by position; negative ones count from the end.
    nox_new_list(vm);
    for (int i = 1; i <= 3; i++) {
        nox_push_number(vm, i);
        nox_append(vm, -2);
    }
    nox_push_number(vm, 0);
    CHECK(nox_insert(vm, 1, 0));   // [0, 1, 2, 3]
    nox_push_number(vm, 9);
    CHECK(nox_insert(vm, 1, 4));   // [0, 1, 2, 3, 9]: the length appends.
    nox_push_number(vm, 8);
    CHECK(nox_insert(vm, 1, -1));  // [0, 1, 2, 3, 8, 9]
    nox_push_number(vm, 5);
    CHECK(!nox_insert(vm, 1, 7));
    CHECK(nox_get_top(vm) == 1);
    CHECK(strcmp(nox_stringify(vm, 1, NULL), "[0, 1, 2, 3, 8, 9]") == 0);

    CHECK(nox_remove(vm, 1, 0));
    CHECK(nox_to_number(vm, -1) == 0);
    nox_pop(vm, 1);
    CHECK(nox_remove(vm, 1, -1));
    CHECK(nox_to_number(vm, -1) == 9);
    nox_pop(vm, 1);
    CHECK(!nox_remove(vm, 1, 4));
    CHECK(nox_is_nil(vm, -1));
    nox_pop(vm, 1);
    CHECK(strcmp(nox_stringify(vm, 1, NULL), "[1, 2, 3, 8]") == 0);
    nox_set_top(vm, 0);

    // Neither works on anything but a list.
    nox_new_map(vm);
    nox_push_number(vm, 1);
    CHECK(!nox_insert(vm, 1, 0));
    CHECK(!nox_remove(vm, 1, 0));
    nox_set_top(vm, 0);

    // Each VM has a random generator of its own, seeded the same way.
    NoxVM *other = newTestVM();
    nox_open_core(vm);
    nox_open_math(vm);
    nox_open_core(other);
    nox_open_math(other);
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "import math; math.seed(1); math.random(); print(math.random(100));") == NOX_OK);
    CHECK(nox_eval(other, "script", "import math; math.seed(1); math.random(); print(math.random(100));") == NOX_OK);
    char first[32], second[32];
    CHECK(sscanf(output, "%31s %31s", first, second) == 2);
    CHECK(strcmp(first, second) == 0);
    nox_free(other);
    nox_free(vm);
}

static void testOperators(void) {
    // Operator functions run for values the host hands over as well.
    NoxVM *vm = newTestVM();
    output[0] = '\0';
    CHECK(nox_eval(vm, "script",
                   "class Vec { var x = 0; fun init(self, x) { self.x = x; }"
                   " fun +(self, other) { return Vec(self.x + other.x); }"
                   " fun ==(self, other) { return self.x == other.x; } }"
                   "fun add(a, b) { return a + b; }"
                   "var v = Vec(1) + Vec(2); print(v, v == Vec(3), v != Vec(3));") == NOX_OK);
    CHECK(strcmp(output, "Vec [x = 3] true false\n") == 0);

    nox_get_global(vm, "add");
    nox_get_global(vm, "v");
    nox_get_global(vm, "v");
    CHECK(nox_call(vm, 2) == NOX_OK);
    CHECK(strcmp(nox_stringify(vm, -1, NULL), "Vec [x = 6]") == 0);
    nox_pop(vm, 2);
    nox_free(vm);
}

static void testCollections(void) {
    NoxVM *vm = newTestVM();

    // Build [10, 20, 30] from C and hand it to a script.
    nox_new_list(vm);
    for (int i = 1; i <= 3; i++) {
        nox_push_number(vm, i * 10);
        CHECK(nox_append(vm, -2));
    }
    CHECK(nox_is_list(vm, -1));
    CHECK(nox_len(vm, -1) == 3);
    CHECK(strcmp(nox_type_name(nox_type(vm, -1)), "list") == 0);

    // A value for something that is not a list is popped all the same,
    // as nox_insert and nox_set_index pop theirs.
    int top = nox_get_top(vm);
    nox_push_number(vm, 1);
    nox_push_number(vm, 2);
    CHECK(!nox_append(vm, -2));
    CHECK(nox_get_top(vm) == top + 1);
    nox_pop(vm, 1);

    // Read and write by index; -1 counts from the end.
    nox_push_number(vm, -1);
    CHECK(nox_get_index(vm, 1));
    CHECK(nox_to_number(vm, -1) == 30);
    nox_pop(vm, 1);
    nox_push_number(vm, 0);
    nox_push_number(vm, 15);
    CHECK(nox_set_index(vm, 1));
    // Out of bounds fails without raising, and pushes nil.
    nox_push_number(vm, 9);
    CHECK(!nox_get_index(vm, 1));
    CHECK(nox_is_nil(vm, -1));
    nox_pop(vm, 1);
    CHECK(nox_get_top(vm) == 1);

    nox_set_global(vm, "items");
    nox_register(vm, "sum", sumList);
    CHECK(nox_eval(vm, "t", "print(items, sum(items));") == NOX_OK);
    CHECK(strcmp(output, "[15, 20, 30] 65\n") == 0);

    // Maps: fields from C, read back from a script and iterated in order.
    nox_new_map(vm);
    nox_push_string(vm, "nox");
    CHECK(nox_set_field(vm, 1, "name"));
    nox_push_number(vm, 1);
    CHECK(nox_set_field(vm, 1, "version"));
    nox_push_string(vm, "gone");
    nox_push_nil(vm);
    CHECK(nox_set_index(vm, 1));  // Storing nil stores nothing.
    nox_push_nil(vm);
    nox_push_number(vm, 1);
    CHECK(!nox_set_index(vm, 1));  // A nil key is refused.
    CHECK(nox_len(vm, 1) == 2);
    CHECK(nox_get_field(vm, 1, "name") == NOX_TYPE_STRING);
    CHECK(strcmp(nox_to_string(vm, -1, NULL), "nox") == 0);
    CHECK(nox_get_field(vm, 1, "missing") == NOX_TYPE_NIL);
    nox_pop(vm, 2);

    int seen = 0;
    nox_push_nil(vm);
    while (nox_next(vm, 1)) {
        const char *key = nox_to_string(vm, -2, NULL);
        CHECK(key != NULL && strcmp(key, seen == 0 ? "name" : "version") == 0);
        seen++;
        nox_pop(vm, 1);
    }
    CHECK(seen == 2);
    CHECK(nox_get_top(vm) == 1);

    // A map made by a script, read from C.
    nox_pop(vm, 1);
    CHECK(nox_eval(vm, "t", "var config = [width = 640, title = \"demo\"];") == NOX_OK);
    CHECK(nox_get_global(vm, "config") == NOX_TYPE_MAP);
    CHECK(nox_get_field(vm, -1, "width") == NOX_TYPE_NUMBER);
    CHECK(nox_to_number(vm, -1) == 640);
    nox_pop(vm, 2);

    // Strings can be read by index; numbers cannot be indexed.
    nox_push_string(vm, "abc");
    nox_push_number(vm, 1);
    CHECK(nox_get_index(vm, -2));
    CHECK(strcmp(nox_to_string(vm, -1, NULL), "b") == 0);
    CHECK(nox_len(vm, -2) == 3);
    nox_push_number(vm, 5);
    CHECK(nox_len(vm, -1) == -1);
    CHECK(nox_get_field(vm, -1, "x") == NOX_TYPE_NIL);

    nox_free(vm);
}

// raiseMap(): raises a map value from C.
static int raiseMap(NoxVM *vm, int argc) {
    nox_new_map(vm);
    nox_push_number(vm, 7);
    nox_set_field(vm, -2, "code");
    return nox_raise(vm);
}

// failKind(): an error with a kind of the host's own.
static int failKind(NoxVM *vm, int argc) {
    return nox_error_kind(vm, "io", "Cannot open '%s'", "save.dat");
}

// raiseKind(value): raises the value as an error of kind "host".
static int raiseKind(NoxVM *vm, int argc) {
    nox_push_value(vm, 1);
    return nox_raise_kind(vm, "host");
}

// inspect(e): the kind of an error value read from C, or "not an error".
static int inspect(NoxVM *vm, int argc) {
    if (!nox_is_error(vm, 1) || nox_type(vm, 1) != NOX_TYPE_ERROR) {
        nox_push_string(vm, "not an error");
        return 1;
    }
    nox_get_field(vm, 1, "kind");
    return 1;
}

// reraise(e): raises a caught error again from C.
static int reraise(NoxVM *vm, int argc) {
    nox_push_value(vm, 1);
    return nox_raise(vm);
}

static void testTryCatch(void) {
    NoxVM *vm = newTestVM();
    nox_register(vm, "raiseMap", raiseMap);
    nox_register(vm, "fail", fail);
    nox_register(vm, "apply", apply);

    nox_register(vm, "failKind", failKind);
    nox_register(vm, "raiseKind", raiseKind);
    nox_register(vm, "inspect", inspect);
    nox_register(vm, "reraise", reraise);

    // A value raised from C is the value of the error the try block catches.
    CHECK(nox_eval(vm, "t", "try { raiseMap(); } else e { print(e.value.code); }") == NOX_OK);
    CHECK(strcmp(output, "7\n") == 0);
    CHECK(errors[0] == '\0');

    // nox_error messages are caught as errors of kind "error".
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "try { fail(); } else e { print(e); }") == NOX_OK);
    CHECK(strcmp(output, "Failed with 42\n") == 0);
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "try { fail(); } else e { print(e.kind, e.message, e.line); }") == NOX_OK);
    CHECK(strcmp(output, "error Failed with 42 1\n") == 0);

    // nox_error_kind and nox_raise_kind set the kind scripts branch on.
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "try { failKind(); } else e { print(e.kind, e.message); }") == NOX_OK);
    CHECK(strcmp(output, "io Cannot open 'save.dat'\n") == 0);
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "try { raiseKind(7); } else e { print(e.kind, e.value + 1); }") == NOX_OK);
    CHECK(strcmp(output, "host 8\n") == 0);
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "try { range(nil); } else e { print(e.kind); }") == NOX_OK);
    CHECK(strcmp(output, "argument\n") == 0);

    // C reads an error like a map, and tells it apart by its type.
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "try { failKind(); } else e { print(inspect(e), inspect(1)); }") == NOX_OK);
    CHECK(strcmp(output, "io not an error\n") == 0);

    // An error raised again from C keeps its kind and its trace.
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "fun deep() { failKind(); }\ntry { try { deep(); } else e { reraise(e); } } else e { print(e.kind, e.trace[0].name); }") == NOX_OK);
    CHECK(strcmp(output, "io deep\n") == 0);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "t", "try { deep(); } else e { reraise(e); }") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] Cannot open 'save.dat'.") != NULL);
    CHECK(strstr(errors, "deep") != NULL);
    errors[0] = '\0';

    // An error in a script function called back from C (through apply)
    // unwinds through the native to the script's try block, unreported.
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "try { apply(fun(x) { error(x * 2); }, 21); } else e { print(e); }") == NOX_OK);
    CHECK(strcmp(output, "42\n") == 0);
    CHECK(errors[0] == '\0');

    // A try block inside the callback catches there, and apply returns.
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "print(apply(fun(x) { try { error(x); } else e { return e.value + 1; } }, 1));") == NOX_OK);
    CHECK(strcmp(output, "2\n") == 0);

    // Uncaught, a raised value is reported with its string form.
    CHECK(nox_eval(vm, "t", "raiseMap();") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] [\"code\" = 7].") != NULL);

    // The VM is still usable, with nothing left on the stack.
    errors[0] = '\0';
    CHECK(nox_eval(vm, "t", "try { error(1); } else {}") == NOX_OK);
    CHECK(errors[0] == '\0');
    CHECK(nox_get_top(vm) == 0);

    nox_free(vm);
}

// A loader serving modules from memory, as an embedder might.
static int loads = 0;

static bool memoryLoader(NoxVM *vm, const char *name) {
    loads++;
    if (strcmp(name, "greet") == 0 && loads > 1) {
        // The file changed on disk since it was first loaded.
        nox_push_string(vm, "return [say = fun(who) { return \"hello \" .. who; }];");
        return true;
    }
    if (strcmp(name, "greet") == 0) {
        nox_push_string(vm, "var greeting = \"hi\"; return [say = fun(who) { return greeting .. \" \" .. who; }];");
        return true;
    }
    if (strcmp(name, "refuse") == 0) {
        return nox_error(vm, "Module 'refuse' is not allowed");
    }
    if (strcmp(name, "stumble") == 0) {
        nox_eval(vm, "loader", "error(\"No luck\");");
        nox_push_string(vm, "return [];");
        return true;
    }
    return false;
}

static void testImport(void) {
    output[0] = '\0';
    errors[0] = '\0';

    NoxConfig config;
    nox_init_config(&config);
    config.reallocate = countingReallocate;
    config.write = captureWrite;
    config.error = captureError;
    config.userData = &liveAllocations;
    config.load = memoryLoader;

    NoxVM *vm = nox_new(&config);
    nox_open_base(vm);

    CHECK(nox_eval(vm, "t", "import greet; print(greet.say(\"nox\"));") == NOX_OK);
    CHECK(strcmp(output, "hi nox\n") == 0);
    CHECK(nox_eval(vm, "t", "import greet;") == NOX_OK);
    CHECK(loads == 1);  // Cached.

    // A forgotten module is loaded again by the next import. A script that
    // holds the old one keeps it.
    CHECK(nox_eval(vm, "t", "import greet; var old = greet;") == NOX_OK);
    CHECK(nox_forget_module(vm, "greet"));
    CHECK(!nox_forget_module(vm, "greet"));
    CHECK(!nox_forget_module(vm, "never_loaded"));
    CHECK(nox_get_module(vm, "greet") == NOX_TYPE_NIL);
    nox_pop(vm, 1);
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "import greet; print(greet.say(\"nox\"), old.say(\"nox\"));") == NOX_OK);
    CHECK(strcmp(output, "hello nox hi nox\n") == 0);
    CHECK(loads == 2);
    CHECK(nox_eval(vm, "t", "import greet;") == NOX_OK);
    CHECK(loads == 2);

    CHECK(nox_eval(vm, "t", "import nothing;") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Cannot find module 'nothing'.") != NULL);

    // A loader can refuse with an error of its own.
    CHECK(nox_eval(vm, "t", "import refuse;") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Module 'refuse' is not allowed.") != NULL);
    CHECK(nox_get_top(vm) == 0);

    // An error of a script that the loader ran ends the import, as it ends a
    // call of a function of the host.
    output[0] = '\0';
    errors[0] = '\0';
    nox_register(vm, "apply", apply);
    CHECK(nox_eval(vm, "t", "apply(fun(x) { import stumble; print(\"went on\"); }, 1);") == NOX_RUNTIME_ERROR);
    CHECK(strcmp(output, "") == 0);
    CHECK(strstr(errors, "No luck") != NULL);
    CHECK(strstr(errors, "Cannot find module") == NULL);
    CHECK(nox_get_top(vm) == 0);
    nox_free(vm);

    // Without a loader nothing can be imported.
    vm = newTestVM();
    CHECK(nox_eval(vm, "t", "import greet;") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "without a module loader") != NULL);
    nox_free(vm);
}

static void testStandardLibrary(void) {
    NoxVM *vm = newTestVM();
    nox_open_libs(vm);

    CHECK(nox_eval(vm, "t", "import math; import string; print(string.upper(\"ok\"), math.floor(2.5), type([]));") == NOX_OK);
    CHECK(strcmp(output, "OK 2 list\n") == 0);

    // A native module registered by the host, imported without a loader.
    nox_new_map(vm);
    nox_push_cfunction(vm, add, "game.add");
    nox_set_field(vm, -2, "add");
    nox_register_module(vm, "game");
    CHECK(nox_get_top(vm) == 0);
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "import game; print(game.add(2, 3));") == NOX_OK);
    CHECK(strcmp(output, "5\n") == 0);

    nox_free(vm);
}

/* nox_check */

static int checkLoads = 0;

static bool checkLoader(NoxVM *vm, const char *name) {
    checkLoads++;
    if (strcmp(name, "shapes") == 0) {
        nox_push_string(vm,
                        "import math;\n"
                        "fun area(w, h) { return w * h; }\n"
                        "class Shape {\n"
                        "  var x;\n"
                        "  fun move(self, dx) { self.x += dx; }\n"
                        "}\n"
                        "return [area = area, tau = math.pi * 2, Shape = Shape];\n");
        return true;
    }
    if (strcmp(name, "a") == 0) {
        nox_push_string(vm, "import b;\nreturn [b = b];\n");
        return true;
    }
    if (strcmp(name, "b") == 0) {
        nox_push_string(vm, "import a;\nreturn [a = a];\n");
        return true;
    }
    if (strcmp(name, "loose") == 0) {
        nox_push_string(vm, "var made = [a = 1];\nreturn made;\n");
        return true;
    }
    if (strcmp(name, "later") == 0) {
        // Imported inside a function: runs only when it is called, so no circle.
        nox_push_string(vm, "fun get() { import back; return back; }\nreturn [get = get];\n");
        return true;
    }
    if (strcmp(name, "back") == 0) {
        nox_push_string(vm, "import later;\nreturn [later = later];\n");
        return true;
    }
    if (strcmp(name, "loops") == 0) {
        // The commas of the loop are not those of the map.
        nox_push_string(vm, "var m = [a = 1];\nreturn [all = for k, v in m { v }, m = m];\n");
        return true;
    }
    if (strcmp(name, "named") == 0) {
        nox_push_string(vm, "var m = [a = 1];\nfun get(n) { return n; }\nreturn [= m, get, all = for k, v in m { v }, in = 2, get2 = get,];\n");
        return true;
    }
    if (strcmp(name, "places") == 0) {
        nox_push_string(vm, "class Place { var x, y; var kept = 0; }\nfun make(x) { return Place(x, 0); }\nreturn [= Place, make];\n");
        return true;
    }
    if (strcmp(name, "broken") == 0) {
        nox_push_string(vm, "return [;\n");
        return true;
    }
    if (strcmp(name, "refuse") == 0) {
        return nox_error(vm, "Not allowed");
    }
    return false;
}

static NoxVM *newCheckVM(void) {
    output[0] = '\0';
    errors[0] = '\0';
    checkLoads = 0;

    NoxConfig config;
    nox_init_config(&config);
    config.reallocate = countingReallocate;
    config.write = captureWrite;
    config.error = captureError;
    config.userData = &liveAllocations;
    config.load = checkLoader;

    NoxVM *vm = nox_new(&config);
    nox_open_libs(vm);
    return vm;
}

static void testCheck(void) {
    // A clean program: nothing is reported and nothing runs.
    NoxVM *vm = newCheckVM();
    CHECK(nox_check(vm, "main", "import shapes;\nprint(shapes.area(2, 3), shapes.tau);\n") ||
          (printf("%s", errors), false));
    CHECK(strcmp(output, "") == 0);
    CHECK(checkLoads == 1);
    nox_free(vm);

    // Every kind of finding, each where it is.
    vm = newCheckVM();
    const char *script =
        "import shapes;\n"                             // 1
        "import missing;\n"                            // 2
        "import string;\n"                             // 3
        "fun f(a, _b) {\n"                             // 4
        "  var spare = 1;\n"                           // 5
        "  var _quiet = 2;\n"                          // 6
        "  return a;\n"                                // 7
        "  print(a);\n"                                // 8
        "}\n"                                          // 9
        "print(shapes.aera(1), string.uper(\"x\"));\n"  // 10
        "print(nobody, f(1));\n"                       // 11
        "for i in 0..2 { continue; print(i); }\n"      // 12
        "import a;\n"                                  // 13
        "fun twice(n) { n * 2; }\n"                    // 14
        "shapes == 1 or print;\n"                      // 15
        "fun dropped(n) { n; f(n, 1); }\n"             // 16
        "shapes and f(1, 2);\n";                       // 17
    CHECK(!nox_check(vm, "main", script));
    CHECK(strcmp(output, "") == 0);
    CHECK(strstr(errors, "[warning main:2] Cannot find module 'missing'.") != NULL);
    CHECK(strstr(errors, "[warning main:5] 'spare' is never used.") != NULL);
    CHECK(strstr(errors, "_quiet") == NULL && strstr(errors, "_b") == NULL);
    CHECK(strstr(errors, "[warning main:8] Unreachable code after 'return'.") != NULL);
    CHECK(strstr(errors, "[warning main:10] Module 'shapes' has no 'aera'.") != NULL);
    CHECK(strstr(errors, "[warning main:10] Module 'string' has no 'uper'.") != NULL);
    CHECK(strstr(errors, "[warning main:11] Undefined variable 'nobody'.") != NULL);
    CHECK(strstr(errors, "[warning main:12] Unreachable code after 'continue'.") != NULL);
    CHECK(strstr(errors, "Cyclic import of module 'a'.") != NULL);
    CHECK(strstr(errors, "[warning main:14] This value is never used.") != NULL);
    CHECK(strstr(errors, "[warning main:15] This value is never used.") != NULL);
    CHECK(strstr(errors, "[warning main:16] This value is never used.") != NULL);
    CHECK(strstr(errors, "[warning main:17]") == NULL);  // A call has its reasons.
    nox_free(vm);

    // A module may give out what it has by name alone, `[= m, get]`.
    vm = newCheckVM();
    CHECK(nox_check(vm, "main", "import named;\nprint(named.m, named.get(1), named.all, named.in, named.get2(1));\n") ||
          (printf("%s", errors), false));
    CHECK(!nox_check(vm, "main", "import named;\nprint(named.got, named.get(), named.get2());\n"));
    CHECK(strstr(errors, "[warning main:2] Module 'named' has no 'got'.") != NULL || (printf("%s", errors), false));
    CHECK(strstr(errors, "'get'") != NULL && strstr(errors, "'get2'") != NULL);
    nox_free(vm);

    // `self.name` in a method: a field or function of the class or of a
    // class it inherits from; and what a class inherits from is a class.
    vm = newCheckVM();
    CHECK(!nox_check(vm, "main",
                     "import shapes;\n"                                                  // 1
                     "class Circle is shapes.Shape {\n"                                  // 2
                     "  var r;\n"                                                        // 3
                     "  fun init(self, r) { self.r = r; self.x = 0; self.rr = r; }\n"   // 4
                     "  fun area(self) { return self->size() * self->round(); }\n"      // 5
                     "  fun size(self) { var f = fun() { return self.no; }; return f(); }\n"  // 6
                     "  fun zero() { var v = Circle(0); return v.qq; }\n"               // 7
                     "}\n"                                                               // 8
                     "class Ring is Circle {\n"                                          // 9
                     "  fun inner(self) { return self.r - self.x - self.gone; }\n"       // 10
                     "}\n"                                                               // 11
                     "class Free is Nobody {\n"                                          // 12
                     "  fun f(self) { return self.anything; }\n"                         // 13
                     "}\n"                                                               // 14
                     "class Odd is shapes.Nothing {}\n"                                  // 15
                     "var zoo = [Base = Circle];\n"                                      // 16
                     "class Wild is zoo.Base {}\n"                                       // 17
                     "class Low is zoo {}\n"                                             // 18
                     "print(Circle(1)->area(), Ring(1)->inner(), Free(1)->f(), Circle.zero());\n"));
    CHECK(strstr(errors, "[warning main:4] Circle has no field or method 'rr'.") != NULL);
    CHECK(strstr(errors, "[warning main:5] Circle has no field or method 'round'.") != NULL);
    CHECK(strstr(errors, "[warning main:10] Ring has no field or method 'gone'.") != NULL);
    CHECK(strstr(errors, "'x'") == NULL && strstr(errors, "'no'") == NULL && strstr(errors, "'qq'") == NULL);
    CHECK(strstr(errors, "'anything'") == NULL && strstr(errors, "'size'") == NULL);
    CHECK(strstr(errors, "[warning main:12] Undefined variable 'Nobody'.") != NULL);
    CHECK(strstr(errors, "[warning main:15] Module 'shapes' has no 'Nothing'.") != NULL);
    CHECK(strstr(errors, "Free") == NULL && strstr(errors, "Odd") == NULL);  // Each told once.
    CHECK(strstr(errors, "[warning main:17] Wild can only inherit from a class of its script or of a module.") != NULL);
    CHECK(strstr(errors, "[warning main:18] Low can only inherit from a class of its script or of a module.") != NULL);
    nox_free(vm);

    // value->name(...): a name nothing of the program goes by is told.
    // A member of a class, a key of a map, a field assigned to and a
    // function of a built-in type are names; a field only read is not.
    // What self lacks, its class tells alone.
    vm = newCheckVM();
    CHECK(!nox_check(vm, "main",
                     "class Dog {\n"                                              // 1
                     "  var name;\n"                                              // 2
                     "  fun bark(self) { return self->brak(); }\n"                // 3
                     "}\n"                                                        // 4
                     "var d = Dog();\n"                                           // 5
                     "var m = [speak = fun(self) { return 1; }];\n"               // 6
                     "m.sing = fun(self) { return 2; };\n"                        // 7
                     "print(d->bark(), d->name(), m->speak(), m->sing());\n"      // 8
                     "print(\"x\"->upper(), [1]->push(2), m.dance);\n"          // 9
                     "print(d->brak(), m->dance(),\n"                             // 10
                     "  \"x\"->uper());\n"));                                   // 11
    CHECK(strstr(errors, "[warning main:3] Dog has no field or method 'brak'.") != NULL);
    CHECK(strstr(errors, "[warning main:3] Nothing in the program") == NULL);
    CHECK(strstr(errors, "[warning main:10] Nothing in the program has a 'brak' to call.") != NULL);
    CHECK(strstr(errors, "[warning main:10] Nothing in the program has a 'dance' to call.") != NULL);
    CHECK(strstr(errors, "[warning main:11] Nothing in the program has a 'uper' to call.") != NULL);
    CHECK(strstr(errors, "main:8") == NULL && strstr(errors, "main:9") == NULL);
    // The names stay with the VM: a script of the same program checked
    // after it (a test of a part) is held to them, and to its own.
    CHECK(!nox_check(vm, "part", "fun f(a) {\n  return a->bark() + a->speak() + a->howl();\n}\nprint(f);\n"));
    CHECK(strstr(errors, "[warning part:2] Nothing in the program has a 'howl' to call.") != NULL);
    CHECK(strstr(errors, "'bark' to call") == NULL && strstr(errors, "'speak' to call") == NULL);
    nox_free(vm);
    // With a script that cannot be read the names are not all known.
    vm = newCheckVM();
    CHECK(!nox_check(vm, "main", "import broken;\nprint(broken->anything());\n"));
    CHECK(strstr(errors, "to call") == NULL);
    nox_free(vm);

    // An import of the top level is unused only if no script uses it.
    vm = newCheckVM();
    CHECK(!nox_check(vm, "main", "import string;\nimport math as m;\nimport json as _json;\nprint(m.pi);\n"));
    CHECK(strstr(errors, "[warning main:1] 'string' is never used.") != NULL);
    CHECK(strstr(errors, "'m'") == NULL && strstr(errors, "_json") == NULL);
    nox_free(vm);

    // Syntax errors are reported as such, in a module too; a module that
    // could not be compiled is not asked for names.
    vm = newCheckVM();
    CHECK(!nox_check(vm, "main", "import broken;\nprint(broken.x);\n"));
    CHECK(strstr(errors, "[syntax broken:1]") != NULL);
    CHECK(strstr(errors, "has no") == NULL);
    nox_free(vm);

    // A loader's error means the module cannot be found; nothing is left pending.
    vm = newCheckVM();
    CHECK(!nox_check(vm, "main", "import refuse;\nprint(refuse);\n"));
    CHECK(strstr(errors, "Cannot find module 'refuse'.") != NULL);
    CHECK(!nox_has_error(vm));
    nox_free(vm);

    // An import inside a function closes no circle. A module is closed:
    // no script gives it a field.
    vm = newCheckVM();
    CHECK(!nox_check(vm, "main",
                     "import later;\n"
                     "import shapes;\n"
                     "shapes.extra = 1;\n"
                     "print(later.get, shapes.extra);\n"));
    CHECK(strstr(errors, "Cyclic") == NULL);
    CHECK(strstr(errors, "[warning main:3] A module cannot be changed (shapes).") != NULL);
    CHECK(strstr(errors, "[warning main:4] Module 'shapes' has no 'extra'.") != NULL);
    nox_free(vm);

    // A call with another number of arguments than the function takes: of
    // the script, of a module, of a class through self, built in.
    vm = newCheckVM();
    CHECK(!nox_check(vm, "main",
                     "import shapes;\n"                                         // 1
                     "fun two(a, b) { return a + b; }\n"                        // 2
                     "fun later(a) { return a; }\n"                             // 3
                     "class C {\n"                                              // 4
                     "  fun m(self, x) { return self->m(x, 1); }\n"             // 5
                     "}\n"                                                      // 6
                     "fun f() { fun inner(x) { return x; } return inner(); }\n"  // 7
                     "var moved = fun(a) { return a; };\n"                      // 8
                     "fun changed(a) { return a; }\n"                           // 9
                     "changed = moved;\n"                                       // 10
                     "print(two(1), shapes.area(1, 2, 3), str(), changed(), moved(), two(1, 2), later(1));\n"
                     "print(two(..[1, 2]), shapes.area(1, ..[2]), str(..[1]), two(1, 2, ..[]));\n"));  // 12
    CHECK(strstr(errors, "[warning main:5] Expect 2 arguments to 'm' but got 3.") != NULL);
    CHECK(strstr(errors, "[warning main:7] Expect 1 argument to 'inner' but got 0.") != NULL);
    CHECK(strstr(errors, "[warning main:11] Expect 2 arguments to 'two' but got 1.") != NULL);
    CHECK(strstr(errors, "[warning main:11] Expect 2 arguments to 'area' but got 3.") != NULL);
    CHECK(strstr(errors, "[warning main:11] Expect 1 argument to 'str' but got 0.") != NULL);
    CHECK(strstr(errors, "'changed'") == NULL && strstr(errors, "'moved'") == NULL && strstr(errors, "'later'") == NULL);
    CHECK(strstr(errors, "main:12") == NULL);  // How many a list to spread has is not known.
    nox_free(vm);

    // The commas of an expression with blocks are its own, in the arguments
    // of a call and in the values a module returns.
    vm = newCheckVM();
    CHECK(!nox_check(vm, "main",
                     "import loops;\n"                                            // 1
                     "fun one(x) { return x; }\n"                                 // 2
                     "var m = [a = 1];\n"                                         // 3
                     "print(one(for k, v in m { v }), one(if m.a { 1 } else { one([1, 2]) },));\n"  // 4
                     "print(one(for k, v in m { v }, 2), loops.all, loops.m);\n"  // 5
                     "print(loops.gone);\n"));                                    // 6
    CHECK(strstr(errors, "main:4") == NULL && strstr(errors, "loops:") == NULL);
    CHECK(strstr(errors, "[warning main:5] Expect 1 argument to 'one' but got 2.") != NULL);
    CHECK(strstr(errors, "[warning main:6] Module 'loops' has no 'gone'.") != NULL);
    nox_free(vm);

    // Parameters with a default value may be left out, and no others.
    vm = newCheckVM();
    CHECK(!nox_check(vm, "main",
                     "fun f(a, b = [1, 2], c = nil) { return [a, b, c]; }\n"   // 1
                     "class C {\n"                                             // 2
                     "  fun m(self, x = 1) { return self->m() + self->m(x); }\n"  // 3
                     "  fun n(self) { return self->m(1, 2); }\n"               // 4
                     "}\n"                                                     // 5
                     "print(f(1), f(1, 2), f(1, 2, 3), C);\n"                  // 6
                     "print(f(),\n"                                            // 7
                     "  f(1, 2, 3, 4));\n"));                                  // 8
    CHECK(strstr(errors, "[warning main:4] Expect 1 to 2 arguments to 'm' but got 3.") != NULL);
    CHECK(strstr(errors, "[warning main:7] Expect 1 to 3 arguments to 'f' but got 0.") != NULL);
    CHECK(strstr(errors, "[warning main:8] Expect 1 to 3 arguments to 'f' but got 4.") != NULL);
    CHECK(strstr(errors, "main:3") == NULL && strstr(errors, "main:6") == NULL);
    nox_free(vm);

    // Making an object is a call: of what the init takes after self, or of
    // a value for each field without an initial one, inherited ones first.
    vm = newCheckVM();
    CHECK(!nox_check(vm, "main",
                     "import places;\n"                                            // 1
                     "class Trap is places.Place { var harm; }\n"                   // 2
                     "class Party { var names; fun init(self, names, n = 1) { self.names = [names, n]; } }\n"  // 3
                     "class Band is Party { var tune; }\n"                          // 4
                     "print(Trap(1, 2, 3), Party(1), Band(1, 2), places.Place(1, 2), places.make(1));\n"  // 5
                     "print(Trap(1, 2));\n"                                         // 6
                     "print(Party());\n"                                            // 7
                     "print(Band(1, 2, 3));\n"                                      // 8
                     "print(places.Place(1));\n"                                    // 9
                     "class Lost is places.Nobody { var a; }\n"                     // 10
                     "print(Lost());\n"                                             // 11
                     "class Moved { var a; }\n"                                     // 12
                     "Moved = Party;\n"                                             // 13
                     "print(Moved(1, 2));\n"));                                     // 14
    CHECK(strstr(errors, "main:5") == NULL && strstr(errors, "main:11") == NULL && strstr(errors, "main:14") == NULL);
    CHECK(strstr(errors, "[warning main:6] Expect 3 arguments to 'Trap' but got 2.") != NULL);
    CHECK(strstr(errors, "[warning main:7] Expect 1 to 2 arguments to 'Party' but got 0.") != NULL);
    CHECK(strstr(errors, "[warning main:8] Expect 1 to 2 arguments to 'Band' but got 3.") != NULL);
    CHECK(strstr(errors, "[warning main:9] Expect 2 arguments to 'Place' but got 1.") != NULL);
    nox_free(vm);

    // `name = value;` in a class: a field of what it inherits from, which
    // no call asks for then.
    vm = newCheckVM();
    CHECK(!nox_check(vm, "main",
                     "import places;\n"                                               // 1
                     "class Trap is places.Place { x = 1; var harm; }\n"              // 2
                     "class Pit is Trap { harm = 2; x = 3; fun f(self) { self.x } }\n"  // 3
                     "print(Trap(1, 2), Pit(1), Pit(1)->f());\n"                      // 4
                     "print(Pit());\n"                                                // 5
                     "class Hole is Pit { var w = 1; f = 1; w = 2; q = 3; y = 4; }\n"  // 6
                     "class Lost is places.Nobody { any = 1; }\n"                     // 7
                     "print(Hole(), Lost());\n"));                                    // 8
    CHECK(strstr(errors, "main:4") == NULL && strstr(errors, "main:8") == NULL);
    CHECK(strstr(errors, "[warning main:5] Expect 1 argument to 'Pit' but got 0.") != NULL);
    CHECK(strstr(errors, "[warning main:6] Hole inherits no field 'f'.") != NULL);
    CHECK(strstr(errors, "[warning main:6] Hole inherits no field 'w'.") != NULL);
    CHECK(strstr(errors, "[warning main:6] Hole inherits no field 'q'.") != NULL);
    CHECK(strstr(errors, "'x'") == NULL && strstr(errors, "'y'") == NULL && strstr(errors, "'any'") == NULL);
    nox_free(vm);

    // A class of a module registered with the VM is one to inherit from too.
    vm = newCheckVM();
    CHECK(nox_eval(vm, "kit", "class Base { var a, b; var c = 1; fun f(self) { self.a } }") == NOX_OK);
    nox_new_map(vm);
    nox_get_global(vm, "Base");
    CHECK(nox_set_field(vm, -2, "Base"));
    nox_register_module(vm, "kit");
    CHECK(!nox_check(vm, "main",
                     "import kit;\n"                                                  // 1
                     "class One is kit.Base { b = 5; c = 2; }\n"                      // 2
                     "print(One(1)->f(), One());\n"                                   // 3
                     "class Two is One { a = 5; f = 2; d = 1; }\n"                    // 4
                     "print(Two());\n"));                                             // 5
    CHECK(strstr(errors, "[warning main:3] Expect 1 argument to 'One' but got 0.") != NULL);
    CHECK(strstr(errors, "[warning main:4] Two inherits no field 'f'.") != NULL);
    CHECK(strstr(errors, "[warning main:4] Two inherits no field 'd'.") != NULL);
    CHECK(strstr(errors, "main:2") == NULL && strstr(errors, "main:5") == NULL && strstr(errors, "'a'") == NULL);
    nox_free(vm);

    // A module gives out a map written out, so that its names are known.
    vm = newCheckVM();
    CHECK(!nox_check(vm, "main", "import loose;\nprint(loose.a);\n"));
    CHECK(strstr(errors, "[warning loose:2] A module gives out what it has with one map at its end; write 'return [= a, b];'.") != NULL);
    nox_free(vm);

    // The globals a host defines, and a script's own, are known.
    vm = newCheckVM();
    nox_push_number(vm, 1);
    nox_set_global(vm, "hostValue");
    CHECK(nox_check(vm, "main", "print(hostValue, mine);\nvar mine = 2;\nfun g() { return mine; }\nprint(g);\n") ||
          (printf("%s", errors), false));
    nox_free(vm);
}

/* nox_error_span */

static char spans[1024];

static void spanError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    int offset = 7;
    int length = 7;
    bool found = nox_error_span(vm, &offset, &length);
    size_t used = strlen(spans);
    snprintf(spans + used, sizeof(spans) - used, "%d:%d %s %d %d|", type, line, found ? "at" : "none", offset, length);
}

static void testErrorSpan(void) {
    NoxConfig config;
    nox_init_config(&config);
    config.error = spanError;
    NoxVM *vm = nox_new(&config);
    nox_open_libs(vm);

    // A syntax error marks its token; the lexer's own, the text it read.
    spans[0] = '\0';
    CHECK(nox_eval(vm, "t", "var a = 1;\nvar b = a +;") == NOX_SYNTAX_ERROR);
    CHECK(strcmp(spans, "0:2 at 22 1|") == 0 || (printf("%s\n", spans), false));
    spans[0] = '\0';
    CHECK(nox_eval(vm, "t", "print(\"open") == NOX_SYNTAX_ERROR);
    CHECK(strncmp(spans, "0:1 at 6 5|", 11) == 0 || (printf("%s\n", spans), false));
    // At the end of the source: an empty span there.
    spans[0] = '\0';
    CHECK(nox_eval(vm, "t", "print(1") == NOX_SYNTAX_ERROR);
    CHECK(strcmp(spans, "0:1 at 7 0|") == 0 || (printf("%s\n", spans), false));

    // A finding of a check marks the name it is about.
    spans[0] = '\0';
    CHECK(!nox_check(vm, "c", "import math;\nprint(math.pie);\n"));
    CHECK(strcmp(spans, "3:2 at 24 3|") == 0 || (printf("%s\n", spans), false));

    // A runtime error has no place in a source; nor does anything outside
    // a callback.
    spans[0] = '\0';
    CHECK(nox_eval(vm, "t", "error(\"no\");") == NOX_RUNTIME_ERROR);
    CHECK(strncmp(spans, "1:-1 none -1 0|", 15) == 0 || (printf("%s\n", spans), false));
    int offset = 7;
    int length = 7;
    CHECK(!nox_error_span(vm, &offset, &length) && offset == -1 && length == 0);
    nox_free(vm);
}

// What nox_check_names tells, each name as chunk:offset+length>where it
// is declared, and the module an import binds it to; = for a name alone.
static char names[2048];

static void collectName(NoxVM *vm, const NoxName *name, void *data) {
    (void)vm;
    CHECK(data == names);
    size_t used = strlen(names);
    snprintf(names + used, sizeof(names) - used, "%s:%d+%d>%s:%d%s%s%s%s|", name->chunk, name->offset, name->length,
             name->declChunk != NULL ? name->declChunk : "-", name->declOffset, name->module != NULL ? " " : "",
             name->module != NULL ? name->module : "", name->fixed ? "!" : "", name->alone ? "=" : "");
}

static void kindOfName(NoxVM *vm, const NoxName *name, void *data) {
    (void)vm;
    size_t used = strlen(names);
    snprintf(names + used, sizeof(names) - used, "%s:%d %d %d|", name->chunk, name->offset, (int)name->kind, name->scopeEnd);
    CHECK(data == names);
}

static void testCheckNames(void) {
    NoxConfig config;
    nox_init_config(&config);
    config.error = captureError;
    config.load = memoryLoader;
    loads = 0;
    NoxVM *vm = nox_new(&config);
    nox_open_libs(vm);

    strcpy(names, "|");
    CHECK(nox_check_names(vm, "t", "import greet;\nvar n = 1;\nprint(greet.say(\"x\"), n);\n", collectName, names));
    // The import declares greet, bound to the module and named as it.
    CHECK(strstr(names, "|t:7+5>t:7 greet!|") != NULL || (printf("%s\n", names), false));
    CHECK(strstr(names, "|t:31+5>t:7|") != NULL);         // greet in print(...)
    CHECK(strstr(names, "|t:18+1>t:18|") != NULL);        // var n
    CHECK(strstr(names, "|t:47+1>t:18|") != NULL);        // n
    CHECK(strstr(names, "|t:25+5>-:-1|") != NULL);        // print: built in
    CHECK(strstr(names, "|t:37+3>greet:29 greet|") != NULL);    // .say: the key
    CHECK(strstr(names, "|greet:29+3>greet:29 greet|") != NULL);
    CHECK(strstr(names, "greet:4+8>greet:4|") != NULL);   // A local of the module.

    // `as`: the variable can be renamed; its path names the module.
    strcpy(names, "|");
    CHECK(nox_check_names(vm, "u", "import greet as g;\nprint(g);\n", collectName, names));
    CHECK(strstr(names, "u:7+5>-:-1 greet|") != NULL || (printf("%s\n", names), false));
    CHECK(strstr(names, "|u:16+1>u:16 greet|") != NULL);
    CHECK(strstr(names, "|u:25+1>u:16|") != NULL);

    // The key and the value of a map at once: the variable, told as such.
    strcpy(names, "|");
    CHECK(nox_check_names(vm, "x", "fun f(a) { return [= a, b = a]; }\nprint(f);\n", collectName, names));
    CHECK(strstr(names, "|x:21+1>x:6=|") != NULL || (printf("%s\n", names), false));
    CHECK(strstr(names, "|x:28+1>x:6|") != NULL);

    // What kind each is, and where a local's scope ends.
    strcpy(names, "|");
    CHECK(nox_check_names(vm, "w", "import greet;\nfun f(a) { return a; }\nprint(greet.say, f);\n", kindOfName, names));
    CHECK(strstr(names, "|w:7 0 -1|") != NULL);    // greet
    CHECK(strstr(names, "|w:20 0 36|") != NULL || (printf("%s\n", names), false));   // a, to the end of f
    CHECK(strstr(names, "|w:49 1 -1|") != NULL);   // .say

    // nox_check tells nothing, and no one.
    CHECK(nox_check(vm, "v", "var a = 1; print(a);"));
    nox_free(vm);
}

static void testLoad(void) {
    NoxVM *vm = newTestVM();
    nox_open_libs(vm);

    // Compiling runs nothing.
    CHECK(nox_load(vm, "chunk", "print(\"ran\"); return 6 * 7;") == NOX_OK);
    CHECK(nox_get_top(vm) == 1);
    CHECK(nox_type(vm, -1) == NOX_TYPE_FUNCTION);
    CHECK(strcmp(output, "") == 0);

    // Calling it runs the script and gives what it returned, every time.
    nox_push_value(vm, -1);
    CHECK(nox_call(vm, 0) == NOX_OK);
    CHECK(nox_to_number(vm, -1) == 42);
    CHECK(strcmp(output, "ran\n") == 0);
    nox_pop(vm, 1);
    CHECK(nox_call(vm, 0) == NOX_OK);
    CHECK(nox_to_number(vm, -1) == 42);
    CHECK(strcmp(output, "ran\nran\n") == 0);
    nox_pop(vm, 1);

    // A script without a return gives nil.
    CHECK(nox_load(vm, "chunk", "var loaded = 1;") == NOX_OK);
    CHECK(nox_call(vm, 0) == NOX_OK);
    CHECK(nox_is_nil(vm, -1));
    nox_pop(vm, 1);

    // A syntax error is reported and pushes nothing.
    CHECK(nox_load(vm, "chunk", "var = ;") == NOX_SYNTAX_ERROR);
    CHECK(nox_get_top(vm) == 0);
    CHECK(strstr(errors, "Expect") != NULL);

    nox_free(vm);
}

static void testRanges(void) {
    NoxVM *vm = newTestVM();
    nox_open_libs(vm);

    CHECK(nox_new_range(vm, 0, 10, 2));
    CHECK(nox_type(vm, -1) == NOX_TYPE_RANGE);
    CHECK(strcmp(nox_type_name(nox_type(vm, -1)), "range") == 0);
    CHECK(nox_len(vm, -1) == 5);
    CHECK(strcmp(nox_stringify(vm, -1, NULL), "range(0, 10, 2)") == 0);
    nox_pop(vm, 1);  // The string form.

    // Scripts walk a range made in C.
    nox_set_global(vm, "r");
    CHECK(nox_eval(vm, "t", "var sum = 0; for i in r { sum += i; }") == NOX_OK);
    CHECK(nox_get_global(vm, "sum") == NOX_TYPE_NUMBER);
    CHECK(nox_to_number(vm, -1) == 20);
    nox_pop(vm, 1);

    // A zero or NaN step makes no range and pushes nothing.
    int top = nox_get_top(vm);
    CHECK(!nox_new_range(vm, 0, 10, 0));
    CHECK(!nox_new_range(vm, 0, 10, strtod("nan", NULL)));
    CHECK(nox_get_top(vm) == top);

    // A NaN bound with any payload reads back as the plain NaN, never as
    // a value of another kind: these bits would be an object with NaN
    // boxing.
    uint64_t bits = UINT64_C(0xfffc000000000010);
    double odd;
    memcpy(&odd, &bits, sizeof(odd));
    CHECK(nox_new_range(vm, odd, odd, 1));
    CHECK(strcmp(nox_stringify(vm, -1, NULL), "range(nan, nan)") == 0);
    nox_pop(vm, 2);  // The string form and the range.

    nox_free(vm);
}

static void testFibers(void) {
    NoxVM *vm = newTestVM();
    nox_open_libs(vm);

    CHECK(nox_eval(vm, "t", "fun gen(x) { var y = yield x + 1; yield y * 2; return \"end\"; }") == NOX_OK);
    CHECK(nox_get_global(vm, "gen") == NOX_TYPE_FUNCTION);
    CHECK(nox_new_fiber(vm, -1));
    CHECK(nox_get_top(vm) == 2);
    CHECK(nox_is_fiber(vm, -1));
    CHECK(nox_type(vm, -1) == NOX_TYPE_FIBER);
    CHECK(!nox_fiber_done(vm, -1));

    // Resumed from C with nox_call, like any callable.
    nox_push_value(vm, -1);
    nox_push_number(vm, 10);
    CHECK(nox_call(vm, 1) == NOX_OK);
    CHECK(nox_to_number(vm, -1) == 11);
    nox_pop(vm, 1);

    nox_push_value(vm, -1);
    nox_push_number(vm, 4);
    CHECK(nox_call(vm, 1) == NOX_OK);
    CHECK(nox_to_number(vm, -1) == 8);
    nox_pop(vm, 1);

    nox_push_value(vm, -1);
    CHECK(nox_call(vm, 0) == NOX_OK);
    CHECK(strcmp(nox_to_string(vm, -1, NULL), "end") == 0);
    nox_pop(vm, 1);
    CHECK(nox_fiber_done(vm, -1));

    // Resuming a finished fiber fails and leaves the stack as it was.
    nox_push_value(vm, -1);
    CHECK(nox_call(vm, 0) == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Cannot resume a finished fiber.") != NULL);
    CHECK(nox_get_top(vm) == 2);

    // Natives and too many parameters are refused.
    nox_get_global(vm, "print");
    CHECK(!nox_new_fiber(vm, -1));
    CHECK(nox_eval(vm, "t", "fun two(a, b) {}") == NOX_OK);
    nox_get_global(vm, "two");
    CHECK(!nox_new_fiber(vm, -1));
    CHECK(nox_get_top(vm) == 4);
    nox_set_top(vm, 0);

    // A fiber kept only by the host survives collections between resumes.
    CHECK(nox_eval(vm, "t", "var keep = fiber(fun() { var l = [1, 2, 3]; for x in l { yield x; } }); keep();") == NOX_OK);
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "for i in [1, 2, 3, 4, 5, 6, 7, 8] { var junk = [i, str(i), [=]]; } print(keep(), keep(), keep->done());") == NOX_OK);
    CHECK(strcmp(output, "2 3 false\n") == 0);

    nox_free(vm);
}

// wait(seconds): yields what it waits for; the host resumes the fiber later.
static int waitNative(NoxVM *vm, int argc) {
    nox_check_number(vm, 1);
    nox_push_value(vm, 1);
    return nox_yield(vm);
}

// Reports an error and asks to yield: the error wins.
static int yieldAndFail(NoxVM *vm, int argc) {
    nox_push_number(vm, 1);
    nox_yield(vm);
    return nox_error(vm, "failed first");
}

// Calls its argument, which may be a native that yields.
static int callIt(NoxVM *vm, int argc) {
    nox_push_value(vm, 1);
    if (nox_call(vm, 0) != NOX_OK) return 0;
    return 1;
}

static int yieldNothing(NoxVM *vm, int argc) {
    nox_push_nil(vm);
    return nox_yield(vm);
}

static void testNativeYield(void) {
    NoxVM *vm = newTestVM();
    nox_open_libs(vm);
    nox_register(vm, "wait", waitNative);
    nox_register(vm, "yieldAndFail", yieldAndFail);
    nox_register(vm, "callIt", callIt);
    nox_register(vm, "pause", yieldNothing);

    // The fiber stops at the call; the value it is resumed with is the
    // result of the call.
    CHECK(nox_eval(vm, "t",
                   "var log = [];"
                   "fun script() {"
                   "  var a = wait(2);"
                   "  log->push(a);"
                   "  var b = wait(5) + wait(7);"
                   "  log->push(b);"
                   "  return \"end\";"
                   "}") == NOX_OK);
    CHECK(nox_get_global(vm, "script") == NOX_TYPE_FUNCTION);
    CHECK(nox_new_fiber(vm, -1));

    nox_push_value(vm, -1);
    CHECK(nox_call(vm, 0) == NOX_OK);
    CHECK(nox_to_number(vm, -1) == 2);
    CHECK(!nox_fiber_done(vm, -2));
    nox_pop(vm, 1);

    nox_push_value(vm, -1);
    nox_push_string(vm, "first");
    CHECK(nox_call(vm, 1) == NOX_OK);
    CHECK(nox_to_number(vm, -1) == 5);
    nox_pop(vm, 1);

    nox_push_value(vm, -1);
    nox_push_number(vm, 10);
    CHECK(nox_call(vm, 1) == NOX_OK);
    CHECK(nox_to_number(vm, -1) == 7);
    nox_pop(vm, 1);

    nox_push_value(vm, -1);
    nox_push_number(vm, 20);
    CHECK(nox_call(vm, 1) == NOX_OK);
    CHECK(strcmp(nox_to_string(vm, -1, NULL), "end") == 0);
    CHECK(nox_fiber_done(vm, -2));
    nox_set_top(vm, 0);

    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "print(log);") == NOX_OK);
    CHECK(strcmp(output, "[\"first\", 30]\n") == 0);

    // From scripts it is a yield like any other: in loops, as a generator,
    // inside try blocks and deep in the calls of the fiber.
    output[0] = '\0';
    CHECK(nox_eval(vm, "t",
                   "fun deep(n) { if n == 0 { return wait(1); } return deep(n - 1) + 1; }"
                   "var f = fiber(fun() { try { print(deep(3)); wait(2); error(\"x\"); } else e { print(wait(3)); } });"
                   "print(f(), f(10), f(), f(\"caught\"), f->done());"
                   "for seconds in fiber(fun() { wait(1); wait(2); }) { print(seconds); }"
                   "var arrow = fiber(fun() { return [w = wait].w(4); });"
                   "print(arrow(), arrow(5));") == NOX_OK);
    CHECK(strcmp(output, "13\ncaught\n1 2 3 nil true\n1\n2\n4 5\n") == 0);

    // Outside of a fiber there is nothing to suspend.
    errors[0] = '\0';
    CHECK(nox_eval(vm, "t", "wait(1);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Cannot yield outside of a fiber.") != NULL);
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "try { wait(1); } else e { print(e.kind); }") == NOX_OK);
    CHECK(strcmp(output, "fiber\n") == 0);
    nox_get_global(vm, "wait");
    nox_push_number(vm, 1);
    CHECK(nox_call(vm, 1) == NOX_RUNTIME_ERROR);
    CHECK(nox_get_top(vm) == 0);

    // A native called by another native cannot suspend the one in between.
    output[0] = '\0';
    CHECK(nox_eval(vm, "t",
                   "var g = fiber(fun() { try { callIt(pause); } else e { print(e.message); } return 1; });"
                   "print(g(), g->done());"
                   "import list;"
                   "var h = fiber(fun() { list.sort([2, 1], fun(a, b) { pause(); return a < b; }); });"
                   "try { h(); } else e { print(e.message); }") == NOX_OK);
    CHECK(strcmp(output, "Cannot yield across a native call\n1 true\nCannot yield across a native call\n") == 0);

    // An error reported by the same native comes first, and no yield is
    // left behind for the next native.
    output[0] = '\0';
    CHECK(nox_eval(vm, "t",
                   "var k = fiber(fun() { try { yieldAndFail(); } else e { print(e.message); } print(type(1)); return 2; });"
                   "print(k(), k->done());") == NOX_OK);
    CHECK(strcmp(output, "failed first\nnumber\n2 true\n") == 0);

    // A fiber suspended by a native is collected like any other.
    CHECK(nox_eval(vm, "t", "var kept = fiber(fun() { var l = [1, 2]; return wait(1) + l[1]; }); kept();") == NOX_OK);
    nox_gc_collect(vm);
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "print(kept(40));") == NOX_OK);
    CHECK(strcmp(output, "42\n") == 0);

    nox_free(vm);
}

static char hookLog[4096];
static int hookCount;

static void logHook(NoxVM *vm, int event, int line) {
    NoxFrame frame;
    char entry[128];
    hookCount++;
    if (!nox_get_frame(vm, 0, &frame)) return;
    if (event == NOX_HOOK_CALL && strcmp(frame.function, "add") == 0) {
        // Entered: the arguments are there to see.
        CHECK(nox_get_local(vm, 0, 1) != NULL && strcmp(nox_get_local(vm, 0, 0), "a") == 0);
        nox_pop(vm, 2);
    }
    snprintf(entry, sizeof(entry), "%s %s:%d\n", event == NOX_HOOK_CALL ? "call" : event == NOX_HOOK_RETURN ? "return" : "line", frame.function, line);
    if (strlen(hookLog) + strlen(entry) < sizeof(hookLog)) strcat(hookLog, entry);
    CHECK(frame.line == line);
    CHECK(nox_get_top(vm) == 0);
}

// On line 3 of `inner`: lists the locals, walks the stack and changes one.
static void inspectHook(NoxVM *vm, int event, int line) {
    NoxFrame frame;
    if (!nox_get_frame(vm, 0, &frame) || strcmp(frame.function, "inner") != 0 || line != 3) return;

    for (int i = 0;; i++) {
        const char *name = nox_get_local(vm, 0, i);
        if (name == NULL) break;
        char entry[128];
        snprintf(entry, sizeof(entry), "%s=%s ", name, nox_stringify(vm, -1, NULL));
        strcat(hookLog, entry);
        nox_pop(vm, 2);  // The value and its string form.
    }
    for (int level = 0; nox_get_frame(vm, level, &frame); level++) {
        char entry[128];
        snprintf(entry, sizeof(entry), "| %s@%s:%d ", frame.function, frame.module, frame.line);
        strcat(hookLog, entry);
    }
    CHECK(!nox_get_frame(vm, 99, &frame));
    CHECK(nox_get_local(vm, 0, 99) == NULL);
    CHECK(nox_get_local(vm, 99, 0) == NULL);
    CHECK(nox_get_local(vm, 1, 0) != NULL);  // `outer`'s parameter.
    CHECK(nox_to_number(vm, -1) == 5);
    nox_pop(vm, 1);

    nox_push_number(vm, 100);
    CHECK(nox_set_local(vm, 0, 1));  // b
    nox_push_number(vm, 1);
    CHECK(!nox_set_local(vm, 0, 99));
    CHECK(nox_get_top(vm) == 0);
    nox_set_hook(vm, NULL, 0);  // From inside the hook: stops at once.
    hookCount = -1;
}

static void returnHook(NoxVM *vm, int event, int line) {
    NoxFrame frame, caller;
    CHECK(nox_get_frame(vm, 0, &frame));
    CHECK(frame.line == line);
    strcat(hookLog, frame.function);
    if (nox_get_frame(vm, 1, &caller)) {
        strcat(hookLog, "<");
        strcat(hookLog, caller.function);
    }
    strcat(hookLog, " ");
    CHECK(nox_get_local(vm, 0, 0) != NULL);  // Its variables are still there.
    nox_pop(vm, 1);
    CHECK(nox_get_top(vm) == 0);
}
static void countHook(NoxVM *vm, int event, int line) {
    if (++hookCount == 50) nox_interrupt(vm);
}

// An uncaught error, heard of before the stack unwinds: its message and
// the variables of the function it was raised in.
static void errorHook(NoxVM *vm, int event, int line) {
    CHECK(event == NOX_HOOK_ERROR);
    CHECK(nox_get_error(vm) == NOX_TYPE_ERROR);
    nox_get_field(vm, -1, "message");
    char entry[128];
    const char *local = nox_get_local(vm, 0, 0);
    snprintf(entry, sizeof(entry), "%s@%d %s=%s ", nox_to_string(vm, -2, NULL), line, local != NULL ? local : "-",
             local != NULL ? nox_stringify(vm, -1, NULL) : "");
    strcat(hookLog, entry);
    nox_set_top(vm, 0);
    // Watch expressions, worked out without calling anything.
    CHECK(nox_debug_watch(vm, 0, "n * 2 + #\"ab\" - 1 == 9 and (n > 0 or nobody)"));
    CHECK(nox_to_bool(vm, -1));
    nox_pop(vm, 1);
    CHECK(!nox_debug_watch(vm, 0, "nobody + 1"));
    CHECK(strcmp(nox_to_string(vm, -1, NULL), "No variable 'nobody' here.") == 0);
    nox_pop(vm, 1);
    CHECK(!nox_debug_watch(vm, 0, "n n"));
    nox_pop(vm, 1);
    CHECK(nox_get_top(vm) == 0);
}

// Sets the logging hook from a native, as a breakpoint function would.
static int startTracing(NoxVM *vm, int argc) {
    nox_set_hook(vm, logHook, NOX_HOOK_LINE);
    return 0;
}

static int stopTracing(NoxVM *vm, int argc) {
    nox_set_hook(vm, NULL, 0);
    return 0;
}

// The profiler counts calls and line runs and names where they were; its
// report is a string, and debug mode goes back to what it was.
static void testProfile(void) {
    NoxVM *vm = newTestVM();
    nox_open_libs(vm);
    CHECK(!nox_profile_stop(vm, 0));  // None runs.
    CHECK(nox_get_top(vm) == 0);
    CHECK(nox_profile_start(vm));
    CHECK(!nox_profile_start(vm));  // One at a time.
    CHECK(nox_eval(vm, "p",
                   "fun twice(n) {\n"
                   "  return n * 2;\n"
                   "}\n"
                   "var total = 0;\n"
                   "for i in range(7) { total = total + twice(i); }\n") == NOX_OK);
    // Its coverage: every line that can run, with how often it ran.
    CHECK(nox_profile_coverage(vm, NULL, NULL));
    const char *lcov = nox_to_string(vm, -1, NULL);
    CHECK(lcov != NULL && strcmp(lcov, "SF:p\nDA:1,8\nDA:2,7\nDA:4,1\nDA:5,15\nLH:4\nLF:4\nend_of_record\n") == 0);
    nox_pop(vm, 1);
    CHECK(nox_profile_stop(vm, 5));
    const char *report = nox_to_string(vm, -1, NULL);
    CHECK(report != NULL && strstr(report, "  7  twice (p:1)\n") != NULL);
    CHECK(report != NULL && strstr(report, "  1  top level of p\n") != NULL);
    CHECK(report != NULL && strstr(report, "  7  p:2\n") != NULL);
    nox_pop(vm, 1);
    CHECK(!nox_profile_stop(vm, 0));
    CHECK(!nox_profile_coverage(vm, NULL, NULL));

    // NOX_HOOK_ERROR: errors no try catches, also without debug mode; not
    // a caught one, and not one the host stops the script with.
    hookLog[0] = '\0';
    nox_set_hook(vm, errorHook, NOX_HOOK_ERROR);
    CHECK(nox_eval(vm, "e", "try { error(\"caught\"); } else { }\nfun f(n) {\n  return n + nil;\n}\nf(4);") ==
          NOX_RUNTIME_ERROR);
    CHECK(strstr(hookLog, "caught") == NULL);
    CHECK(strstr(hookLog, "@3 n=4 ") != NULL);
    nox_set_step_limit(vm, 1000);
    hookLog[0] = '\0';
    CHECK(nox_eval(vm, "e", "for { }") == NOX_RUNTIME_ERROR);
    CHECK(hookLog[0] == '\0');
    nox_set_step_limit(vm, 0);
    nox_set_hook(vm, NULL, 0);

    // Debug mode is off again: code loaded now has no marks.
    hookCount = 0;
    nox_set_hook(vm, countHook, NOX_HOOK_CALL | NOX_HOOK_LINE);
    CHECK(nox_eval(vm, "q", "fun f() { return 1; }\nf();") == NOX_OK);
    nox_set_hook(vm, NULL, 0);
    CHECK(hookCount == 0);

    // Only lines that run count: not a comment the top level starts at.
    // A VM that ends while it profiles frees the profile (the sanitizers
    // tell if not).
    CHECK(nox_profile_start(vm));
    CHECK(nox_eval(vm, "s", "// A note.\nvar x = 1;") == NOX_OK);
    CHECK(nox_profile_coverage(vm, NULL, NULL));
    lcov = nox_to_string(vm, -1, NULL);
    CHECK(lcov != NULL && strcmp(lcov, "SF:s\nDA:2,1\nLH:1\nLF:1\nend_of_record\n") == 0);
    nox_pop(vm, 1);
    // The time of each line, as JSON: the file's lines with their runs.
    CHECK(nox_profile_lines(vm, NULL, NULL));
    const char *times = nox_to_string(vm, -1, NULL);
    CHECK(times != NULL && strncmp(times, "{\"seconds\": ", 12) == 0 && strstr(times, "\"s\": [[2, 1, ") != NULL);
    nox_free(vm);
}

// Formats [source] and checks the result is [expected] and stays so.
static void checkFormat(NoxVM *vm, const char *source, const char *expected) {
    CHECK(nox_format(vm, source));
    const char *result = nox_to_string(vm, -1, NULL);
    CHECK(result != NULL && strcmp(result, expected) == 0);
    if (result == NULL || strcmp(result, expected) != 0) {
        fprintf(stderr, "formatted:\n%s\nexpected:\n%s\n", result != NULL ? result : "(null)", expected);
    }
    CHECK(nox_format(vm, expected));
    CHECK(strcmp(nox_to_string(vm, -1, NULL), expected) == 0);
    nox_pop(vm, 2);
}

// The formatter writes code the one way, keeping its line breaks.
static void testFormat(void) {
    NoxVM *vm = newTestVM();
    checkFormat(vm, "", "");
    checkFormat(vm, "\n\n  var  a=1 ;\n\n\n\nprint( a+-1 ,#[a] ) ;\n\n",
                "var a = 1;\n\nprint(a + -1, #[a]);\n");
    // The dots before a list to spread stand by it.
    checkFormat(vm, "f( .. a,.. b..c );\n", "f(..a, ..b .. c);\n");
    // A field named by a keyword is called and indexed as any other.
    checkFormat(vm, "debug.break ( );\nprint(event.in [0], x->match (1));\n",
                "debug.break();\nprint(event.in[0], x->match(1));\n");
    // Blocks, brackets opened together, and a statement going on.
    checkFormat(vm,
                "fun f(x){\n"
                "if x>0 and\n"
                "x<9 {\n"
                "return [x,\n"
                "fun(y){ y*2 }(x)];\n"
                "}\n"
                "return f([[\n"
                "1]]);\n"
                "}\n",
                "fun f(x) {\n"
                "  if x > 0 and\n"
                "      x < 9 {\n"
                "    return [x,\n"
                "      fun(y) { y * 2 }(x)];\n"
                "  }\n"
                "  return f([[\n"
                "    1]]);\n"
                "}\n");
    // Maps, slices, methods, operators of classes, strings as they were.
    checkFormat(vm,
                "var m=[ = ];var n=[a=1,b=[1, 2][ : 1]];\n"
                "class P is Q { fun +(self,o){ self } fun init(self){ self->go(1) . x; } }\n"
                "print(\"%(1+2 : 5)  x \" .. -m.a);\n",
                "var m = [=]; var n = [a = 1, b = [1, 2][ : 1]];\n"
                "class P is Q { fun +(self, o) { self } fun init(self) { self->go(1).x; } }\n"
                "print(\"%(1+2 : 5)  x \" .. -m.a);\n");
    // A string is as any other however long it is.
#define WORDS "as many words as a line has room for, and then some more "
    checkFormat(vm, "f( \"%(a)" WORDS WORDS WORDS "\" ,1 ) ;\n", "f(\"%(a)" WORDS WORDS WORDS "\", 1);\n");
#undef WORDS
    // Comments: on their lines, lined up at the ends of lines, in code.
    checkFormat(vm,
                "  // A note.\n"
                "var a = 1; // One.\n"
                "var bb = 2;    // Two,\n"
                "               // and more.\n"
                "\n"
                "var c = /* see */ 3;   /* Three. */\n"
                "{\n"
                "// Inside.\n"
                "}\n",
                "// A note.\n"
                "var a = 1;   // One.\n"
                "var bb = 2;  // Two,\n"
                "             // and more.\n"
                "\n"
                "var c = /* see */ 3; /* Three. */\n"
                "{\n"
                "  // Inside.\n"
                "}\n");
    // Windows line ends stay.
    checkFormat(vm, "var a=1;\r\n\r\n\r\nprint( a ); // A.\r\n", "var a = 1;\r\n\r\nprint(a);  // A.\r\n");
    // The line ends are those between code, not those inside a comment
    // (a blank first line goes, and the comment's own lines stay).
    checkFormat(vm, "\r\n/*\n  a\n*/\r\nprint(1);\r\n", "/*\n  a\n*/\r\nprint(1);\r\n");
    // A source that is no tokens is not formatted.
    CHECK(!nox_format(vm, "print(\"no end);"));
    const char *message = nox_to_string(vm, -1, NULL);
    CHECK(message != NULL && strstr(message, "Unterminated string.") != NULL);
    nox_pop(vm, 1);
    CHECK(nox_get_top(vm) == 0);
    nox_free(vm);
}

static char outlined[256];

static void tellSymbol(NoxVM *vm, const NoxSymbol *symbol, int index, void *data) {
    const char *source = (const char *)data;
    (void)vm;
    snprintf(outlined + strlen(outlined), sizeof(outlined) - strlen(outlined), "%d:%d %.*s %d-%d %d;", index,
             (int)symbol->kind, symbol->length, source + symbol->offset, symbol->start, symbol->end, symbol->parent);
}

// The outline: declarations at the top level and in classes, with where
// they start and end.
static void testOutline(void) {
    NoxVM *vm = newTestVM();
    const char *source = "def A = 1;\nclass P is Q {\n  var x, y;\n  fun ==(a, b) { { } }\n}\n"
                         "fun f() { var local; fun inner() { } }\nvar g = fun() { }; fun(){ }();\n";
    outlined[0] = '\0';
    CHECK(nox_outline(vm, source, tellSymbol, (void *)source));
    CHECK(strcmp(outlined, "0:5 A 0-10 -1;1:1 P 11-62 -1;2:3 x 28-37 1;3:3 y 28-37 1;4:2 == 40-60 1;"
                           "5:0 f 63-101 -1;6:4 g 102-120 -1;") == 0);
    if (strcmp(outlined, "0:5 A 0-10 -1;1:1 P 11-62 -1;2:3 x 28-37 1;3:3 y 28-37 1;4:2 == 40-60 1;"
                         "5:0 f 63-101 -1;6:4 g 102-120 -1;") != 0) {
        fprintf(stderr, "outlined: %s\n", outlined);
    }
    // Another initial value for a field a class inherits is one of its fields.
    outlined[0] = '\0';
    source = "class A is B {\n  x = [y = 1];\n  fun = 2;\n  fun f() { x = 1; }\n}\nx = 2;";
    CHECK(nox_outline(vm, source, tellSymbol, (void *)source));
    CHECK(strcmp(outlined, "0:1 A 0-63 -1;1:3 x 17-29 0;2:2 f 43-61 0;") == 0);
    // Names in brackets are variables each.
    outlined[0] = '\0';
    source = "var a, [b, c] = 1, [2, 3];";
    CHECK(nox_outline(vm, source, tellSymbol, (void *)source));
    CHECK(strcmp(outlined, "0:4 a 0-26 -1;1:4 b 0-26 -1;2:4 c 0-26 -1;") == 0);
    outlined[0] = '\0';
    CHECK(!nox_outline(vm, "fun f() { }\nprint(\"no end);", tellSymbol, (void *)"fun f() { }"));
    CHECK(strcmp(outlined, "0:0 f 0-11 -1;") == 0);
    CHECK(nox_get_top(vm) == 0);
    nox_free(vm);
}

static char bracketed[256];

static void tellBracket(NoxVM *vm, int open, int close, void *data) {
    (void)vm, (void)data;
    size_t used = strlen(bracketed);
    snprintf(bracketed + used, sizeof(bracketed) - used, "%d-%d;", open, close);
}

// The brackets, as each closes; none in strings or comments.
static void testBrackets(void) {
    NoxVM *vm = newTestVM();
    bracketed[0] = '\0';
    CHECK(nox_brackets(vm, "fun f(a) {\n  // }\n  print([a, \"(\"]);\n}\n", tellBracket, NULL));
    CHECK(strcmp(bracketed, "5-7;26-33;25-34;9-37;") == 0);
    if (strcmp(bracketed, "5-7;26-33;25-34;9-37;") != 0) fprintf(stderr, "bracketed: %s\n", bracketed);
    bracketed[0] = '\0';
    CHECK(nox_brackets(vm, "f(( {]) }", tellBracket, NULL));
    CHECK(strcmp(bracketed, "2-6;") == 0);
    bracketed[0] = '\0';
    CHECK(!nox_brackets(vm, "f(1)\nprint(\"no end);", tellBracket, NULL));
    CHECK(strcmp(bracketed, "1-3;") == 0);
    CHECK(nox_get_top(vm) == 0);
    nox_free(vm);
}

static char said[256];

static void sayElsewhere(NoxVM *vm, const char *text, void *data) {
    (void)vm, (void)data;
    snprintf(said + strlen(said), sizeof(said) - strlen(said), "%s", text);
}

// The commands a test gives the debugger, one per call, NULL ending them.
static const char *const *debugCommands;

static bool readCommand(NoxVM *vm, char *line, size_t size, void *data) {
    (void)vm;
    (*(int *)data)++;
    if (*debugCommands == NULL) return false;
    snprintf(line, size, "%s\n", *debugCommands++);
    return true;
}

// Pauses the script the third time it is asked.
static int pollsLeft;

static bool pausePoll(NoxVM *vm, void *data) {
    (void)vm, (void)data;
    return --pollsLeft == 0;
}

// The debugger stops at the first line, at breakpoints and at
// debug.break(), and its commands show the stack and the variables.
static void testDebugger(void) {
    NoxVM *vm = newTestVM();
    nox_open_libs(vm);
    int reads = 0;
    static const char *const commands[] = {
        "b 3", "c",                     // Stopped at line 1, then at the breakpoint in twice.
        "l", "w", "f 1", "p total", "", // The locals, the stack, the caller's variable twice.
        "d 1", "o",                     // Out of twice, back in the loop.
        "c",                            // On to debug.break().
        "p total", "zz", "q",           // Then it is stopped.
        NULL,
    };
    debugCommands = commands;
    NoxDebugIO io = {readCommand, NULL, &reads, NULL};
    CHECK(nox_debug_attach(vm, &io));
    CHECK(!nox_debug_attach(vm, &io));
    CHECK(!nox_profile_start(vm));  // They share the hook.
    CHECK(nox_eval(vm, "d",
                   "import debug;\n"
                   "fun twice(n) {\n"
                   "  return n * 2;\n"
                   "}\n"
                   "var total = 0;\n"
                   "for i in range(3) { total = total + twice(i); }\n"
                   "debug.break();\n"
                   "print(\"not reached\");\n") == NOX_RUNTIME_ERROR);
    CHECK(strstr(output, "Stepped to top level of d, line 1\n") != NULL);
    CHECK(strstr(output, "Breakpoint at twice (d:2), line 3\n") != NULL);
    CHECK(strstr(output, "n = 0\n") != NULL);
    CHECK(strstr(output, "> #0 twice (d:2), line 3\n  #1 top level of d, line 6\n") != NULL);
    CHECK(strstr(output, "total = 0\ntotal = 0\n") != NULL);  // The empty line did it again.
    CHECK(strstr(output, "Returned to top level of d, line 6\n") != NULL);
    CHECK(strstr(output, "debug.break() in top level of d, line 7\ntotal = 6\n") != NULL);
    CHECK(strstr(output, "No command 'zz'") != NULL);
    CHECK(strstr(output, "not reached") == NULL);
    CHECK(reads == 13);
    CHECK(nox_get_top(vm) == 0);

    // Asked while the script runs on, the host pauses it.
    CHECK(nox_debug_attach(vm, NULL));
    static const char *const paused[] = {"c", "p i", "c", NULL};
    debugCommands = paused;
    reads = 0;
    pollsLeft = 3;
    NoxDebugIO polled = {readCommand, NULL, &reads, pausePoll};
    CHECK(nox_debug_attach(vm, &polled));
    CHECK(nox_eval(vm, "p", "var i = 0;\nfor i < 100000 { i = i + 1; }\n") == NOX_OK);
    CHECK(strstr(output, "Paused at top level of p, line 2\n") != NULL);
    CHECK(reads == 3);

    // A value as it is shown in a line: short, and cut between characters.
    char text[1 + 2 * 100 + 1] = "x";
    for (int i = 0; i < 100; i++) {
        memcpy(text + 1 + 2 * i, "\xC3\xA9", 3);
    }
    size_t length;
    nox_push_string(vm, text + 1);  // 200 bytes.
    CHECK(strcmp(nox_debug_show(vm, -1, &length), text + 1) == 0 && length == 200);
    nox_push_string(vm, text);
    CHECK(strcmp(nox_debug_show(vm, -1, &length) + 197, "\xC3\xA9...") == 0 && length == 202);
    nox_pop(vm, 4);

    // Detached, debug.break() does nothing and the profiler may run.
    CHECK(nox_debug_attach(vm, NULL));
    CHECK(nox_eval(vm, "e", "import debug; debug.break(); print(debug.trace());") == NOX_OK);
    CHECK(strstr(output, "top level of e, line 1\n") != NULL);
    CHECK(reads == 3);
    CHECK(nox_profile_start(vm));
    CHECK(nox_profile_stop(vm, 0));
    nox_pop(vm, 1);

    // The end of the commands lets the script run on; a VM that ends with
    // a debugger attached frees it.
    // What it says may go elsewhere than the script's output.
    debugCommands = commands + 13;
    io.write = sayElsewhere;
    said[0] = '\0';
    CHECK(nox_debug_attach(vm, &io));
    CHECK(nox_eval(vm, "f", "var x = 1;\nprint(\"ran\", x);") == NOX_OK);
    CHECK(strstr(output, "ran 1") != NULL);
    CHECK(strcmp(said, "Stepped to top level of f, line 1\n") == 0);
    CHECK(strstr(output, "top level of f") == NULL);
    nox_free(vm);
}

// nox_where, as a crash handler calls it: from C, while a script runs.
static char whereText[40];
static size_t whereLength;
static int whereNative(NoxVM *vm, int argc) {
    (void)argc;
    whereLength = nox_where(vm, whereText, sizeof(whereText));
    return 0;
}

static void testWhere(void) {
    NoxVM *vm = newTestVM();
    char none[4] = "abc";
    CHECK(nox_where(vm, none, sizeof(none)) == 0 && none[0] == '\0');
    nox_register(vm, "where", whereNative);
    CHECK(nox_eval(vm, "w", "fun f() {\n  where();\n}\nf();") == NOX_OK);
    CHECK(strcmp(whereText, "f (w:2), line 2\ntop level of w, line 4\n") == 0);
    CHECK(whereLength == strlen(whereText));

    // Cut to fit, never past the buffer.
    CHECK(nox_eval(vm, "w", "fun f() {\n  g();\n}\nfun g() {\n  where();\n}\nfor i in range(9) {\n  f();\n}") ==
          NOX_OK);
    CHECK(whereLength == sizeof(whereText) - 1 && strlen(whereText) == whereLength);
    nox_free(vm);
}

// nox_set_report: an uncaught error is written down with the variables
// of each function running; a caught one or a host stop is not.
static void testErrorReport(void) {
    NoxVM *vm = newTestVM();
    CHECK(nox_error_report(vm) == NULL);
    CHECK(nox_eval(vm, "r", "var x = 1 + nil;") == NOX_RUNTIME_ERROR);
    CHECK(nox_error_report(vm) == NULL);  // Off by default.

    nox_set_report(vm, true);
    CHECK(nox_eval(vm, "r",
                   "fun f(n, text) {\n"
                   "  var list = [1, \"a\\\"b\\n\"];\n"
                   "  return n + nil;\n"
                   "}\n"
                   "f(4, \"\xc3\xa9\");") == NOX_RUNTIME_ERROR);
    const char *report = nox_error_report(vm);
    CHECK(report != NULL && strncmp(report, "{\"nox\": \"" NOX_VERSION_STRING "\", \"kind\": \"type\", ", 30) == 0);
    CHECK(report != NULL && strstr(report, "\"frames\": [{\"function\": \"f\", \"module\": \"r\", \"line\": 3, "
                                           "\"locals\": {\"n\": \"4\", \"text\": \"\xc3\xa9\", "
                                           "\"list\": \"[1, \\\"a\\\\\\\"b\\\\n\\\"]\"}}, "
                                           "{\"function\": \"r\", \"module\": \"r\", \"line\": 5, \"locals\": {}}]}") != NULL);

    // Long values are cut, not inside a UTF-8 sequence.
    CHECK(nox_eval(vm, "s", "fun f() {\n  var s = \"\";\n  for i in range(150) {\n    s = s .. \"\xc3\xa9\";\n  }\n  return s + 1;\n}\nf();") ==
          NOX_RUNTIME_ERROR);
    report = nox_error_report(vm);
    const char *value = report != NULL ? strstr(report, "\"s\": \"") : NULL;
    CHECK(value != NULL && strncmp(value + 6 + 200, "...\"", 4) == 0);

    // The last report stays through a caught error and a stopped script.
    CHECK(nox_eval(vm, "c", "try { error(\"caught\"); } else { }") == NOX_OK);
    nox_set_step_limit(vm, 1000);
    CHECK(nox_eval(vm, "c", "for { }") == NOX_RUNTIME_ERROR);
    nox_set_step_limit(vm, 0);
    CHECK(nox_error_report(vm) == report);

    nox_set_report(vm, false);
    CHECK(nox_error_report(vm) == NULL);
    nox_free(vm);
}

// A source fails, for testReduce, if it still has both "boom" and "!".
static int reduceTries;
static bool failsWithBoom(const char *source, void *data) {
    (void)data;
    reduceTries++;
    return strstr(source, "boom") != NULL && strchr(source, '!') != NULL;
}

// nox_reduce takes out lines, then tokens, while the source still fails.
static void testReduce(void) {
    NoxVM *vm = newTestVM();
    CHECK(!nox_reduce(vm, "var a = 1;\n", failsWithBoom, NULL));
    CHECK(nox_get_top(vm) == 0);
    CHECK(nox_reduce(vm,
                     "var a = 1;\n"
                     "fun f(x) {\n"
                     "  return boom(x) + \"keep\";  // A comment.\n"
                     "}\n"
                     "var b = [1, 2, 3];\n"
                     "print(\"!\" .. \"%(b)\");\n",
                     failsWithBoom, NULL));
    const char *reduced = nox_to_string(vm, -1, NULL);
    CHECK(reduced != NULL && strcmp(reduced, " boom\"!\"\n") == 0);
    nox_pop(vm, 1);

    // A token that cannot be read (here an unterminated string) leaves
    // the lines.
    reduceTries = 0;
    CHECK(nox_reduce(vm, "x\nboom \"!\nx\n", failsWithBoom, NULL));
    CHECK(strcmp(nox_to_string(vm, -1, NULL), "boom \"!\n") == 0);
    CHECK(reduceTries < 20);
    nox_pop(vm, 1);
    nox_free(vm);
}

static void testHook(void) {
    NoxVM *vm = newTestVM();
    nox_open_libs(vm);
    nox_set_debug(vm, true);

    CHECK(nox_eval(vm, "t",
                   "fun add(a, b) {\n"
                   "  return a + b;\n"
                   "}\n"
                   "fun run() {\n"
                   "  var total = 0;\n"
                   "  for i in range(2) {\n"
                   "    total = add(total, i);\n"
                   "  }\n"
                   "  return total;\n"
                   "}\n") == NOX_OK);

    // Calls and returns, in order: a call with the line the function
    // starts on, a return with the line it returns from.
    hookLog[0] = '\0';
    nox_set_hook(vm, logHook, NOX_HOOK_CALL | NOX_HOOK_RETURN);
    nox_get_global(vm, "run");
    CHECK(nox_call(vm, 0) == NOX_OK);
    CHECK(nox_to_number(vm, -1) == 1);
    nox_pop(vm, 1);
    CHECK(strcmp(hookLog, "call run:4\ncall add:1\nreturn add:2\ncall add:1\nreturn add:2\nreturn run:9\n") == 0);

    // Lines: every statement as it starts, and the loop's own line again
    // every time it goes around.
    hookLog[0] = '\0';
    nox_set_hook(vm, logHook, NOX_HOOK_LINE);
    nox_get_global(vm, "run");
    CHECK(nox_call(vm, 0) == NOX_OK);
    nox_pop(vm, 1);
    CHECK(strcmp(hookLog, "line run:5\nline run:6\nline run:7\nline add:2\nline run:6\nline run:7\nline add:2\nline run:6\nline run:9\n") == 0);

    // Removed: nothing is reported.
    hookLog[0] = '\0';
    nox_set_hook(vm, NULL, 0);
    nox_get_global(vm, "run");
    CHECK(nox_call(vm, 0) == NOX_OK);
    nox_pop(vm, 1);
    CHECK(hookLog[0] == '\0');
    nox_set_hook(vm, logHook, 0);  // No events is no hook.
    CHECK(nox_eval(vm, "t", "run();") == NOX_OK);
    CHECK(hookLog[0] == '\0');

    // Looking at the functions that are running and their variables.
    CHECK(nox_eval(vm, "t",
                   "fun inner(a) {\n"
                   "  var b = a * 2;\n"
                   "  var c = [a, b];\n"
                   "  { var d = 1; }\n"
                   "  return b;\n"
                   "}\n"
                   "fun outer(x) {\n"
                   "  return inner(x + 1);\n"
                   "}\n") == NOX_OK);
    hookLog[0] = '\0';
    hookCount = 0;
    nox_set_hook(vm, inspectHook, NOX_HOOK_LINE);
    nox_get_global(vm, "outer");
    nox_push_number(vm, 5);
    CHECK(nox_call(vm, 1) == NOX_OK);
    CHECK(nox_to_number(vm, -1) == 100);  // The hook changed b.
    nox_pop(vm, 1);
    CHECK(strcmp(hookLog, "a=6 b=12 | inner@t:3 | outer@t:8 ") == 0);
    CHECK(hookCount == -1);  // And was not called again once removed.

    // A hook can stop a script that would never end.
    hookCount = 0;
    errors[0] = '\0';
    nox_set_hook(vm, countHook, NOX_HOOK_LINE);
    CHECK(nox_eval(vm, "t", "for true { }") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "Interrupted") != NULL);
    nox_set_hook(vm, NULL, 0);

    // Set and removed by natives while the script runs.
    nox_register(vm, "startTracing", startTracing);
    nox_register(vm, "stopTracing", stopTracing);
    hookLog[0] = '\0';
    CHECK(nox_eval(vm, "t",
                   "var n = 1;\n"
                   "startTracing();\n"
                   "n += 1;\n"
                   "n += 1;\n"
                   "stopTracing();\n"
                   "n += 1;\n") == NOX_OK);
    CHECK(strcmp(hookLog, "line t:3\nline t:4\nline t:5\n") == 0);

    // Fibers, errors caught by try and class construction under a hook.
    hookLog[0] = '\0';
    hookCount = 0;
    output[0] = '\0';
    nox_set_hook(vm, logHook, NOX_HOOK_CALL | NOX_HOOK_RETURN | NOX_HOOK_LINE);
    CHECK(nox_eval(vm, "t",
                   "class P { var x = [1][0]; fun init(self) { self.x += 1; } }\n"
                   "var f = fiber(fun() { yield 1; yield 2; });\n"
                   "fun fail() { error(\"no\"); }\n"
                   "try { fail(); } else e { print(f(), f(), P().x, e.message); }\n") == NOX_OK);
    CHECK(strcmp(output, "1 2 2 no\n") == 0);
    CHECK(hookCount > 10);
    nox_set_hook(vm, NULL, 0);

    // A return hook runs before the function is gone.
    hookLog[0] = '\0';
    nox_set_hook(vm, returnHook, NOX_HOOK_RETURN);
    nox_get_global(vm, "outer");
    nox_push_number(vm, 5);
    CHECK(nox_call(vm, 1) == NOX_OK);
    CHECK(nox_to_number(vm, -1) == 12);
    nox_pop(vm, 1);
    CHECK(strcmp(hookLog, "inner<outer outer ") == 0);
    nox_set_hook(vm, NULL, 0);

    // Only scripts compiled under nox_set_debug report anything.
    nox_set_debug(vm, false);
    CHECK(nox_eval(vm, "t", "fun plain(a) {\n  var b = a;\n  return add(b, 1);\n}\n") == NOX_OK);
    hookLog[0] = '\0';
    nox_set_hook(vm, logHook, NOX_HOOK_CALL | NOX_HOOK_RETURN | NOX_HOOK_LINE);
    nox_get_global(vm, "plain");
    nox_push_number(vm, 1);
    CHECK(nox_call(vm, 1) == NOX_OK);
    nox_pop(vm, 1);
    CHECK(strcmp(hookLog, "call add:1\nline add:2\nreturn add:2\n") == 0);
    nox_set_hook(vm, NULL, 0);

    nox_free(vm);
}

static void testStringViews(void) {
    NoxVM *vm = newTestVM();
    nox_open_libs(vm);

    // `whole` is appended in place onto `part`, which then shares its buffer;
    // C still sees `part` as a NUL-terminated string of its own length.
    CHECK(nox_eval(vm, "t", "var part = \"0123456789012345678901234567890123456789\" .. \"-part\"; var whole = part .. \"-whole\";") == NOX_OK);
    size_t length = 0;
    nox_get_global(vm, "part");
    const char *part = nox_to_string(vm, -1, &length);
    CHECK(length == 45);
    CHECK(part != NULL && strlen(part) == 45);
    CHECK(part != NULL && strcmp(part + 40, "-part") == 0);
    nox_get_global(vm, "whole");
    const char *whole = nox_to_string(vm, -1, &length);
    CHECK(length == 51);
    CHECK(whole != NULL && strcmp(whole + 40, "-part-whole") == 0);
    nox_pop(vm, 2);

    nox_free(vm);
}

/* A string the host pushes is the same key as that text anywhere else. */
static void testStringKeys(void) {
    NoxVM *vm = newTestVM();
    nox_open_libs(vm);

    // Set by a pushed string, found by a name in C and in a script.
    nox_new_map(vm);
    nox_push_string(vm, "pushed");
    nox_push_number(vm, 1);
    CHECK(nox_set_index(vm, -3));
    CHECK(nox_get_field(vm, -1, "pushed") == NOX_TYPE_NUMBER && nox_to_number(vm, -1) == 1);
    nox_pop(vm, 1);
    nox_set_global(vm, "fromHost");
    CHECK(nox_eval(vm, "t", "assert(fromHost.pushed == 1 and fromHost[\"push\" .. \"ed\"] == 1);"
                            "var fromScript = [=]; fromScript[\"comp\" .. \"uted\"] = 2; fromScript.named = 3;") == NOX_OK);

    // Set by a script, by a computed string and by a name; found by a
    // pushed string.
    nox_get_global(vm, "fromScript");
    nox_push_lstring(vm, "computed and more", 8);
    CHECK(nox_get_index(vm, -2) && nox_to_number(vm, -1) == 2);
    nox_pop(vm, 1);
    nox_push_string(vm, "named");
    CHECK(nox_get_index(vm, -2) && nox_to_number(vm, -1) == 3);
    nox_pop(vm, 1);
    CHECK(nox_get_field(vm, -1, "computed") == NOX_TYPE_NUMBER);
    nox_pop(vm, 2);

    // Two pushed strings with the same text are equal values.
    nox_push_string(vm, "twice");
    nox_set_global(vm, "one");
    nox_push_string(vm, "twice");
    nox_set_global(vm, "other");
    CHECK(nox_eval(vm, "t", "var byOne = [=]; byOne[one] = 1; assert(one == other and one == \"twice\" and byOne[other] == 1 and byOne.twice == 1);") == NOX_OK);

    nox_free(vm);
}

static void testCollector(void) {
    NoxVM *vm = newTestVM();
    nox_register(vm, "Point", newPoint);

    // A full collection frees what is unreachable, right away.
    CHECK(nox_eval(vm, "script", "var keep = []; for i in range(2000) { keep[i] = [i, \"item \" .. i]; }") == NOX_OK);
    nox_gc_collect(vm);
    size_t full = nox_gc_bytes(vm);
    CHECK(full > 0);
    CHECK(nox_eval(vm, "script", "keep = nil;") == NOX_OK);
    nox_gc_collect(vm);
    CHECK(nox_gc_bytes(vm) < full / 2);

    // Stopped, nothing is collected however much is allocated...
    finalized = 0;
    nox_gc_stop(vm);
    size_t before = nox_gc_bytes(vm);
    CHECK(nox_eval(vm, "script", "for i in range(20000) { var p = Point(i, i); var junk = [i, i]; }") == NOX_OK);
    CHECK(finalized == 0);
    CHECK(nox_gc_bytes(vm) > before + 1024 * 1024);

    // ...until the host steps the collector itself, a slice at a time. A
    // cycle that was under way finishes first; the one after it frees
    // everything that was already garbage when it began.
    int steps = 0;
    int cycles = 0;
    while (cycles < 2 && steps < 1000000) {
        if (nox_gc_step(vm, 16)) {
            cycles++;
        }
        steps++;
    }
    CHECK(cycles == 2);
    CHECK(steps > 10);  // It took many slices, not one long pause.
    CHECK(finalized == 20000);
    CHECK(nox_gc_bytes(vm) < before + 64 * 1024);

    // Scripts run normally in between the slices of a cycle.
    CHECK(nox_eval(vm, "script", "var live = for i in range(3000) { [value = i] };") == NOX_OK);
    bool ok = true;
    for (int i = 0; i < 400; i++) {
        nox_gc_step(vm, 1);
        if (nox_eval(vm, "script", "live[#live] = [value = #live]; live[0] = [value = 0];") != NOX_OK) {
            ok = false;
        }
    }
    CHECK(ok);
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "var sum = 0; for item in live { sum += item.value; } print(sum);") == NOX_OK);
    CHECK(strcmp(output, "5778300\n") == 0);

    // Started again, it keeps the heap bounded by itself.
    nox_gc_start(vm);
    nox_gc_tune(vm, 150, 800);
    nox_gc_tune(vm, 0, 0);  // Zero keeps the settings.
    nox_gc_collect(vm);
    size_t settled = nox_gc_bytes(vm);
    CHECK(nox_eval(vm, "script", "for i in range(200000) { var junk = [i, i, i]; }") == NOX_OK);
    CHECK(nox_gc_bytes(vm) < settled * 3 + 4 * 1024 * 1024);

    nox_free(vm);
}

static bool cycleEnded = false;

// Called from deep in a script: a slice of collection while frames wait.
static int stepCollector(NoxVM *vm, int argc) {
    if (nox_gc_step(vm, 1)) {
        cycleEnded = true;
    }
    return 0;
}

// A value the host pushes between two calls, where a call before had
// frames, is marked: the collector once took those slots for marked
// already, as they were when the frames waited there, and freed it.
static void testHostSlotsBetweenCalls(void) {
    NoxVM *vm = newTestVM();
    nox_register(vm, "step", stepCollector);
    CHECK(nox_eval(vm, "script", "var keep = for i in range(20000) { [i] }; fun deep(n) { if n > 0 { deep(n - 1); } else { step(); } }") == NOX_OK);
    nox_gc_stop(vm);
    nox_gc_collect(vm);
    nox_gc_step(vm, 1);  // A cycle begins.

    // Many slots under the frames of the first call.
    for (int i = 0; i < 16; i++) {
        nox_push_nil(vm);
    }
    nox_get_global(vm, "deep");
    nox_push_number(vm, 8);
    CHECK(nox_call(vm, 1) == NOX_OK);

    // The same slots, now holding a list only the stack has.
    nox_set_top(vm, 0);
    nox_new_list(vm);
    nox_push_string(vm, "still here");
    CHECK(nox_append(vm, 1));

    // The cycle ends during calls with frames over the list.
    cycleEnded = false;
    for (int i = 0; i < 100000 && !cycleEnded; i++) {
        nox_get_global(vm, "deep");
        nox_push_number(vm, 3);
        nox_call(vm, 1);
        nox_pop(vm, 1);
    }
    CHECK(cycleEnded);
    CHECK(nox_len(vm, 1) == 1);
    nox_push_number(vm, 0);
    CHECK(nox_get_index(vm, 1));
    CHECK(nox_to_string(vm, -1, NULL) != NULL && strcmp(nox_to_string(vm, -1, NULL), "still here") == 0);
    nox_free(vm);
}

static void testSeparateVMs(void) {
    NoxVM *a = newTestVM();
    NoxVM *b = newTestVM();

    nox_eval(a, "a", "var who = \"a\";");
    nox_eval(b, "b", "var who = \"b\";");

    CHECK(nox_get_global(a, "who") == NOX_TYPE_STRING);
    CHECK(strcmp(nox_to_string(a, -1, NULL), "a") == 0);
    CHECK(nox_get_global(b, "who") == NOX_TYPE_STRING);
    CHECK(strcmp(nox_to_string(b, -1, NULL), "b") == 0);

    nox_free(a);
    nox_free(b);
}

// A host may set a locale where the C library writes "1,5": scripts still
// read and write numbers with a '.'. Skipped where no such locale is
// installed (CI installs de_DE.UTF-8 on Linux; macOS and Windows have it).
static void testForeignLocale(void) {
    static const char *names[] = {"de_DE.UTF-8", "de_DE.utf8", "hu_HU.UTF-8", "fr_FR.UTF-8", "de-DE", "German", NULL};
    const char *chosen = NULL;
    for (int i = 0; names[i] != NULL && chosen == NULL; i++) {
        if (setlocale(LC_ALL, names[i]) != NULL && strcmp(localeconv()->decimal_point, ".") != 0) {
            chosen = names[i];
        }
    }
    if (chosen == NULL) {
        setlocale(LC_ALL, "C");
        printf("API tests: no locale with a decimal comma, skipped that test\n");
        return;
    }

    NoxVM *vm = newTestVM();
    nox_open_libs(vm);
    nox_open_json(vm);
    const char *script =
        "import json;\n"
        "print(1.5, 2.5e-3, 1_000.25, -0.1);\n"
        "print(num(\"1.25\"), num(\"1,25\"));\n"
        "print(json.encode([0.1, 1.5e300]), json.decode(\"[1.5, 2e-3]\"));\n"
        "print(\"%(3.14159:.2)\", \"%(2.5:8.3)\");\n";
    CHECK(nox_eval(vm, "locale", script) == NOX_OK);
    CHECK(strcmp(output,
                 "1.5 0.0025 1000.25 -0.1\n"
                 "1.25 nil\n"
                 "[0.1,1.5e+300] [1.5, 0.002]\n"
                 "3.14    2.500\n") == 0);
    nox_free(vm);
    setlocale(LC_ALL, "C");
}

// stop(): asks the VM to interrupt the script that called it.
static int stop(NoxVM *vm, int argc) {
    nox_interrupt(vm);
    return 0;
}

static void testHostProtection(void) {
    NoxVM *vm = newTestVM();
    nox_register(vm, "stop", stop);
    nox_register(vm, "apply", apply);

    // After a failed call the host can look at the error itself.
    CHECK(nox_eval(vm, "t", "fun f() {\n  error([code = 7], \"io\");\n}\nf();") == NOX_RUNTIME_ERROR);
    CHECK(nox_get_error(vm) == NOX_TYPE_ERROR);
    CHECK(nox_is_error(vm, -1));
    CHECK(nox_get_field(vm, -1, "kind") == NOX_TYPE_STRING);
    CHECK(strcmp(nox_to_string(vm, -1, NULL), "io") == 0);
    nox_pop(vm, 1);
    CHECK(nox_get_field(vm, -1, "line") == NOX_TYPE_NUMBER);
    CHECK(nox_to_number(vm, -1) == 2);
    nox_pop(vm, 1);
    CHECK(nox_get_field(vm, -1, "value") == NOX_TYPE_MAP);
    CHECK(nox_get_field(vm, -1, "code") == NOX_TYPE_NUMBER);
    CHECK(nox_to_number(vm, -1) == 7);
    nox_pop(vm, 2);
    CHECK(nox_get_field(vm, -1, "trace") == NOX_TYPE_LIST);
    CHECK(nox_len(vm, -1) == 2);
    nox_pop(vm, 2);
    CHECK(nox_get_top(vm) == 0);

    // A runtime error of the VM's own is there too, with its kind.
    CHECK(nox_eval(vm, "t", "var x = nil + 1;") == NOX_RUNTIME_ERROR);
    CHECK(nox_get_error(vm) == NOX_TYPE_ERROR);
    nox_get_field(vm, -1, "kind");
    CHECK(strcmp(nox_to_string(vm, -1, NULL), "type") == 0);
    nox_pop(vm, 2);

    // A call that succeeds, or does not compile, leaves no error.
    CHECK(nox_eval(vm, "t", "var ok = 1;") == NOX_OK);
    CHECK(nox_get_error(vm) == NOX_TYPE_NIL);
    nox_pop(vm, 1);
    CHECK(nox_eval(vm, "t", "var;") == NOX_SYNTAX_ERROR);
    CHECK(nox_get_error(vm) == NOX_TYPE_NIL);
    nox_pop(vm, 1);

    // nox_interrupt stops a script that would run forever, and no try
    // block catches it: not around the loop, not around the call into C.
    errors[0] = '\0';
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "stop();\nfor { try { for { } } else { print(\"caught\"); } }") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] Interrupted.") != NULL);
    CHECK(output[0] == '\0');
    CHECK(nox_get_error(vm) == NOX_TYPE_ERROR);
    nox_get_field(vm, -1, "kind");
    CHECK(strcmp(nox_to_string(vm, -1, NULL), "interrupt") == 0);
    nox_pop(vm, 2);
    CHECK(nox_eval(vm, "t", "stop();\ntry { apply(fun(x) { for { } }, 1); } else { print(\"caught\"); }") == NOX_RUNTIME_ERROR);
    CHECK(output[0] == '\0');

    // The VM is usable afterwards, and try blocks work again.
    CHECK(nox_eval(vm, "t", "try { error(1); } else e { print(e.kind); }") == NOX_OK);
    CHECK(strcmp(output, "error\n") == 0);
    CHECK(nox_get_top(vm) == 0);

    // A step limit stops runaway loops and runaway recursion alike; every
    // call the host makes gets the whole limit.
    nox_set_step_limit(vm, 100000);
    errors[0] = '\0';
    CHECK(nox_eval(vm, "t", "for { }") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] Step limit reached.") != NULL);
    nox_set_step_limit(vm, 20000);  // Fewer than the deepest recursion allowed.
    errors[0] = '\0';
    CHECK(nox_eval(vm, "t", "fun spin(n) { try { return spin(n + 1); } else { return spin(0); } }\nspin(0);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] Step limit reached.") != NULL);
    // Operators that call one another count too: here `==` asks `!=`,
    // which asks `==`, twice as many each level down.
    errors[0] = '\0';
    CHECK(nox_eval(vm, "t",
                   "class N { var v; var n; fun init(self, n) { self.v = n; self.n = n; }\n"
                   "  fun ==(self, o) { if self.v != o.v { return false; }\n"
                   "    if self.n == nil or o.n == nil { return self.n == o.n; }\n"
                   "    return not (self.n != o.n); } }\n"
                   "fun chain() { var x = N(nil); for i in range(50) { x = N(x); } return x; }\n"
                   "print(chain() == chain());") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] Step limit reached.") != NULL);
    nox_set_step_limit(vm, 100000);
    output[0] = '\0';
    for (int i = 0; i < 5; i++) {
        CHECK(nox_eval(vm, "t", "var n = 0; for i in range(50000) { n += i; }") == NOX_OK);
    }
    nox_set_step_limit(vm, 0);
    CHECK(nox_eval(vm, "t", "var m = 0; for i in range(300000) { m += i; }") == NOX_OK);

    nox_free(vm);

    // A heap limit stops a script that keeps too much memory alive.
    NoxConfig config;
    nox_init_config(&config);
    config.write = captureWrite;
    config.error = captureError;
    config.maxHeap = 256 * 1024;
    vm = nox_new(&config);
    nox_open_base(vm);

    errors[0] = '\0';
    // A large allocation that would cross the limit is an error the script
    // can catch; the limit itself stops it, whatever it catches.
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "var s = \"0123456789abcdef0123456789abcdef0123456789abcdef\";\ntry { for { s ..= s; } } else e { print(e.kind, e.message); }") == NOX_OK);
    CHECK(strcmp(output, "memory Out of memory\n") == 0);
    // So is a text that would go on for ever: a list that holds another
    // twice, which holds another twice, and so on.
    nox_open_json(vm);
    output[0] = '\0';
    CHECK(nox_eval(vm, "t",
                   "import json;\nvar a = [1];\nfor i in range(60) { a = [a, a]; }\n"
                   "for f in [fun() { return \"%(a)\"; }, fun() { json.encode(a); }] { try { f(); } else e { print(e.kind); } }") == NOX_OK);
    CHECK(strcmp(output, "memory\nmemory\n") == 0);
    CHECK(nox_eval(vm, "t", "fun hog() { var all = nil; for { try { all = [all, 1, 2]; } else { } } }\ntry { hog(); } else { }") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "[runtime] Out of memory: the heap limit was reached.") != NULL);
    CHECK(nox_get_error(vm) == NOX_TYPE_ERROR);
    nox_get_field(vm, -1, "kind");
    CHECK(strcmp(nox_to_string(vm, -1, NULL), "memory") == 0);
    nox_pop(vm, 2);

    // Once it is stopped its memory is garbage, and garbage alone never
    // trips the limit.
    CHECK(nox_eval(vm, "t", "for i in range(20000) { var junk = [i, i, i]; }") == NOX_OK);
    output[0] = '\0';
    CHECK(nox_eval(vm, "t", "print(\"fine\");") == NOX_OK);
    CHECK(strcmp(output, "fine\n") == 0);

    nox_free(vm);
}

// The version is written twice in nox.h: as numbers and as a string.
static void testVersion(void) {
    char version[64];
    sprintf(version, "%d.%d.%d", NOX_VERSION_MAJOR, NOX_VERSION_MINOR, NOX_VERSION_PATCH);
    CHECK(strcmp(version, NOX_VERSION_STRING) == 0);
}

/* clone and serial with a userdata type that says how it is copied,
   saved and loaded: the way a host's grid or random generator joins a
   snapshot of the whole game. */

static int pointClone(NoxVM *vm, int argc) {
    Point *point = (Point *)nox_check_userdata(vm, 1, "Point");
    if (point == NULL) {
        return 0;
    }
    Point *copy = (Point *)nox_new_userdata(vm, sizeof(Point), "Point", finalizePoint);
    *copy = *point;
    return 1;
}

static int pointSave(NoxVM *vm, int argc) {
    Point *point = (Point *)nox_check_userdata(vm, 1, "Point");
    if (point == NULL) {
        return 0;
    }
    nox_new_list(vm);
    nox_push_number(vm, point->x);
    nox_append(vm, -2);
    nox_push_number(vm, point->y);
    nox_append(vm, -2);
    return 1;
}

static int pointLoad(NoxVM *vm, int argc) {
    nox_push_value(vm, 1);
    nox_push_number(vm, 0);
    nox_get_index(vm, -2);
    nox_push_value(vm, 1);
    nox_push_number(vm, 1);
    nox_get_index(vm, -2);
    Point *point = (Point *)nox_new_userdata(vm, sizeof(Point), "Point", finalizePoint);
    point->x = nox_to_number(vm, -4);
    point->y = nox_to_number(vm, -2);
    return 1;
}

static void testSnapshots(void) {
    NoxVM *vm = newTestVM();
    nox_open_libs(vm);
    nox_register(vm, "Point", newPoint);
    nox_register(vm, "pointX", pointX);

    // Without functions of its type a userdata is shared by clone and
    // cannot be written by serial.
    CHECK(nox_eval(vm, "script", "import serial; var p = Point(3, 4); var l = clone([p, p]); print(l[0] == p, l[1] == p);") == NOX_OK);
    CHECK(strcmp(output, "true true\n") == 0);
    CHECK(nox_eval(vm, "script", "serial.encode(p);") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "A userdata 'Point' has no save function") != NULL);

    nox_new_map(vm);
    nox_push_cfunction(vm, pointClone, "clone");
    nox_set_field(vm, -2, "clone");
    nox_push_cfunction(vm, pointSave, "save");
    nox_set_field(vm, -2, "save");
    nox_push_cfunction(vm, pointLoad, "load");
    nox_set_field(vm, -2, "load");
    CHECK(nox_set_userdata_fields(vm, "Point"));

    // clone copies it once, also where it is held twice.
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "var c = clone([p, p]); print(c[0] == p, c[0] == c[1], pointX(c[0]));") == NOX_OK);
    CHECK(strcmp(output, "false true 3\n") == 0);

    // serial writes what save gives and reads it back with load.
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "var text = serial.encode([p, p]); print(text); var b = serial.decode(text); print(b[0] == b[1], pointX(b[0]));") == NOX_OK);
    CHECK(strcmp(output, "{\"serial\":1,\"root\":[0],\"nodes\":[[\"list\",[1],[1]],[\"userdata\",\"Point\",[3,4]]]}\ntrue 3\n") == 0);

    // A type without load cannot be read back.
    errors[0] = '\0';
    CHECK(nox_eval(vm, "script", "serial.decode(\"{\\\"serial\\\":1,\\\"root\\\":[0],\\\"nodes\\\":[[\\\"userdata\\\",\\\"Other\\\",1]]}\");") == NOX_RUNTIME_ERROR);
    CHECK(strstr(errors, "A userdata 'Other' has no load function") != NULL);

    // What clone and decode make survives collections.
    CHECK(nox_eval(vm, "script", "var keep = []; for i in range(300) { keep->push(clone([p, [i]])); keep->push(serial.decode(serial.encode([p, [i]]))); } var junk = nil;") == NOX_OK);
    nox_gc_collect(vm);
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(pointX(keep[598][0]), keep[599][1][0]);") == NOX_OK);
    CHECK(strcmp(output, "3 299\n") == 0);

    // For same it is only itself until its type has an `==` to ask.
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(same([p], [p]), same([p], clone([p])));") == NOX_OK);
    CHECK(strcmp(output, "true false\n") == 0);
    nox_new_map(vm);
    nox_push_cfunction(vm, pointClone, "clone");
    nox_set_field(vm, -2, "clone");
    nox_push_cfunction(vm, pointEqual, "==");
    nox_set_field(vm, -2, "==");
    CHECK(nox_set_userdata_fields(vm, "Point"));
    output[0] = '\0';
    CHECK(nox_eval(vm, "script", "print(same([p], clone([p])), same([p], [Point(3, 5)]), same([p], [3]));") == NOX_OK);
    CHECK(strcmp(output, "true false false\n") == 0);
    nox_free(vm);
}

int main(void) {
    testVersion();
    testOutputAndErrors();
    testNatives();
    testCallFromC();
    testReentrancy();
    testStackAndGlobals();
    testHandles();
    testUserdata();
    testClasses();
    testTypeMethods();
    testOperators();
    testLibraryHelpers();
    testChosenLibraries();
    testClosedModules();
    testNativeClosures();
    testNativeArity();
    testRedeclare();
    testCollections();
    testTryCatch();
    testImport();
    testCheck();
    testErrorSpan();
    testCheckNames();
    testStandardLibrary();
    testLoad();
    testRanges();
    testFibers();
    testNativeYield();
    testWhere();
    testErrorReport();
    testReduce();
    testHook();
    testProfile();
    testFormat();
    testOutline();
    testBrackets();
    testDebugger();
    testStringViews();
    testStringKeys();
    testCollector();
    testHostSlotsBetweenCalls();
    testHostProtection();
    testSeparateVMs();
    testForeignLocale();
    testSnapshots();

    CHECK(liveAllocations == 0);

    if (failures > 0) {
        fprintf(stderr, "API tests: %d of %d checks failed\n", failures, checks);
        return 1;
    }

    printf("API tests: %d checks passed\n", checks);
    return 0;
}
