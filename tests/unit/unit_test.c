/*
 * Tests for the inside of Nox: what the public API (tests/api) and the
 * scripts in tests/ cannot see. Built against the headers of src/ and run
 * by `make test`.
 *
 * The rest uses values, strings, tables, maps and the collector directly,
 * and checks what the VM looks like after a run.
 */

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "nox.h"

#include "chunk.h"
#include "debug.h"
#include "fmath.h"
#include "lexer.h"
#include "map.h"
#include "memory.h"
#include "object.h"
#include "profile.h"
#include "table.h"
#include "vm.h"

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

/* Compiling a piece of source and listing its bytecode. */

static char errors[1024];

static void captureError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    size_t used = strlen(errors);
    snprintf(errors + used, sizeof(errors) - used, "%d: %s\n", line, message);
}

static void ignoreWrite(NoxVM *vm, const char *text) {
}

static NoxVM *openVM(void) {
    NoxConfig config;
    nox_init_config(&config);
    config.write = ignoreWrite;
    config.error = captureError;
    errors[0] = '\0';
    // No libraries: the globals of a test then number from zero.
    return nox_new(&config);
}

// The function called [name] among the constants of [function], however
// deep; NULL when there is none. An empty name is [function] itself.
static ObjFunction *findFunction(ObjFunction *function, const char *name) {
    if (name[0] == '\0') {
        return function;
    }
    for (int i = 0; i < function->chunk.constants.count; i++) {
        Value constant = function->chunk.constants.values[i];
        if (!IS_FUNCTION(constant)) {
            continue;
        }
        ObjFunction *inner = AS_FUNCTION(constant);
        if (inner->identifier != NULL && strcmp(inner->identifier->chars, name) == 0) {
            return inner;
        }
        inner = findFunction(inner, name);
        if (inner != NULL) {
            return inner;
        }
    }
    return NULL;
}

// The lexer and bytecode tests pin down the tokens a piece of source is cut
// into and what the compiler emits for it. They are meant to break when
// that changes: look at the new listing, and if it is what was intended,
// update the test.
//
// The disassembler's listing made easy to write down in a test: the line
// number column and the "OP_" prefix dropped, runs of spaces made one, and
// instructions separated by "; " instead of new lines. With [operands]
// false only the names of the instructions are left.
static void tidyListing(const char *listing, bool operands, char *out, size_t size) {
    size_t used = 0;
    out[0] = '\0';

    while (*listing != '\0') {
        const char *end = strchr(listing, '\n');
        size_t length = (end != NULL) ? (size_t)(end - listing) : strlen(listing);
        char line[512];
        snprintf(line, sizeof(line), "%.*s", (int)length, listing);
        listing += length + ((end != NULL) ? 1 : 0);

        // "0004    | OP_ADD_CONST     1 '2'": offset, line, name, operands.
        // The upvalue lines of OP_CLOSURE have "|" for a line and no name.
        char *name = strstr(line, "OP_");
        if (name == NULL) {
            if (!operands) {
                continue;
            }
            name = strchr(line, '|');
            name = (name != NULL) ? name + 1 : line;
        } else {
            name += 3;
        }

        if (used > 0) {
            used += (size_t)snprintf(out + used, size - used, operands ? "; " : " ");
        }
        if (operands) {
            used += (size_t)snprintf(out + used, size - used, "%.4s", line);
        }
        bool space = operands;
        for (char *c = name; *c != '\0' && used < size - 2; c++) {
            if (*c == ' ') {
                if (!operands) {
                    break;
                }
                space = true;
                continue;
            }
            if (space) {
                out[used++] = ' ';
                space = false;
            }
            out[used++] = *c;
        }
        out[used] = '\0';
    }
}

static char listed[8192];

// Compile [source] and list the function called [name] in it ("" for the
// top level) into [listed]. A syntax error lists as "error".
static const char *list(const char *source, const char *name, bool operands) {
    static char raw[8192];
    NoxVM *vm = openVM();

    snprintf(listed, sizeof(listed), "error");
    if (nox_load(vm, "unit", source) == NOX_OK) {
        ObjFunction *function = findFunction(AS_CLOSURE(vm->exec.stackTop[-1])->function, name);
        if (function != NULL) {
            noxListChunk(vm, &function->chunk, raw, sizeof(raw));
            tidyListing(raw, operands, listed, sizeof(listed));
        } else {
            snprintf(listed, sizeof(listed), "no function '%s'", name);
        }
    }

    nox_free(vm);
    return listed;
}

static void checkListing(const char *file, int line, const char *source, const char *name, bool operands, const char *expected) {
    const char *actual = list(source, name, operands);
    checks++;
    if (strcmp(actual, expected) != 0) {
        failures++;
        fprintf(stderr, "%s:%d: bytecode of `%s`%s%s differs\n  expected: %s\n  actual:   %s\n", file, line, source,
                name[0] != '\0' ? " in " : "", name, expected, actual);
        if (errors[0] != '\0') {
            fprintf(stderr, "  %s", errors);
        }
    }
}

// The names of the instructions [source] compiles to at the top level.
#define CODE(source, expected) checkListing(__FILE__, __LINE__, source, "", false, expected)
// The same for the function called [name] in [source].
#define CODE_IN(source, name, expected) checkListing(__FILE__, __LINE__, source, name, false, expected)
// The whole listing: offsets and operands too.
#define LISTING(source, expected) checkListing(__FILE__, __LINE__, source, "", true, expected)
#define LISTING_IN(source, name, expected) checkListing(__FILE__, __LINE__, source, name, true, expected)

// The line table of a chunk: runs of an offset and a line.
static void testLines(void) {
    NoxVM *vm = openVM();
    Chunk chunk;
    noxInitChunk(&chunk);
    CHECK(noxChunkLine(&chunk, 0) == 0);

    // Three bytes on line 1, two on line 2, one on line 7, one on line 2.
    static const int lines[] = {1, 1, 1, 2, 2, 7, 2};
    for (int i = 0; i < 7; i++) {
        noxWriteChunk(vm, &chunk, (uint8_t)i, lines[i]);
    }
    CHECK(chunk.lines.count == 8);
    for (int i = 0; i < 7; i++) {
        CHECK(noxChunkLine(&chunk, i) == lines[i]);
    }

    // Dropping the end drops the runs that start there, and only those.
    noxTruncateChunk(&chunk, 4);
    CHECK(chunk.code.count == 4 && chunk.lines.count == 4);
    CHECK(noxChunkLine(&chunk, 2) == 1 && noxChunkLine(&chunk, 3) == 2);
    noxTruncateChunk(&chunk, 3);
    CHECK(chunk.lines.count == 2);

    // Moving the end to another line splits a run, or joins the one before.
    noxWriteChunk(vm, &chunk, 0, 1);
    noxWriteChunk(vm, &chunk, 0, 1);
    noxSetChunkLine(vm, &chunk, 2, 5);
    CHECK(chunk.code.count == 5 && chunk.lines.count == 4);
    CHECK(noxChunkLine(&chunk, 1) == 1 && noxChunkLine(&chunk, 2) == 5 && noxChunkLine(&chunk, 4) == 5);
    noxSetChunkLine(vm, &chunk, 2, 1);
    CHECK(chunk.lines.count == 2 && noxChunkLine(&chunk, 4) == 1);
    noxWriteChunk(vm, &chunk, 0, 9);
    CHECK(noxChunkLine(&chunk, 4) == 1 && noxChunkLine(&chunk, 5) == 9);

    // Many runs: found by halving.
    for (int i = 0; i < 1000; i++) {
        noxWriteChunk(vm, &chunk, 0, 10 + i);
        noxWriteChunk(vm, &chunk, 0, 10 + i);
    }
    bool found = true;
    for (int i = 0; i < 1000; i++) {
        found = found && noxChunkLine(&chunk, 6 + i * 2) == 10 + i && noxChunkLine(&chunk, 7 + i * 2) == 10 + i;
    }
    CHECK(found);

    noxFreeChunk(vm, &chunk);
    nox_free(vm);
}

static void testBytecode(void) {
    // Literals and expression statements.
    LISTING("1;",
            "0000 CONSTANT 0 '1'; "
            "0003 POP; "
            "0004 NIL; "
            "0005 RETURN");
    CODE("nil; true; false;",
            "NIL POP TRUE POP FALSE POP NIL RETURN");
    LISTING("var s = \"a\";",
            "0000 CONSTANT 0 'a'; "
            "0003 DEFINE_GLOBAL 0 's'; "
            "0006 NIL; "
            "0007 RETURN");

    // A number constant on the right of + - * and the comparisons becomes
    // the operand of the instruction; anything else does not.
    CODE("var a = 1; a + 2; a - 2; a * 2;",
            "CONSTANT DEFINE_GLOBAL GET_GLOBAL ADD_CONST POP GET_GLOBAL SUBTRACT_CONST POP GET_GLOBAL "
            "MULTIPLY_CONST POP NIL RETURN");
    CODE("var a = 1; a < 2; a <= 2; a > 2; a >= 2;",
            "CONSTANT DEFINE_GLOBAL GET_GLOBAL LESS_CONST POP GET_GLOBAL LESS_EQUAL_CONST POP GET_GLOBAL "
            "GREATER_CONST POP GET_GLOBAL GREATER_EQUAL_CONST POP NIL RETURN");
    CODE("var a = 1; a / 2; a == 2; a != 2;",
            "CONSTANT DEFINE_GLOBAL GET_GLOBAL CONSTANT DIVIDE POP GET_GLOBAL CONSTANT EQUAL POP "
            "GET_GLOBAL CONSTANT NOT_EQUAL POP NIL RETURN");
    CODE("var a = 1; 2 + a; a + \"s\"; a < \"s\"; a + a;",
            "CONSTANT DEFINE_GLOBAL CONSTANT GET_GLOBAL ADD POP GET_GLOBAL CONSTANT ADD POP GET_GLOBAL "
            "CONSTANT LESS POP GET_GLOBAL GET_GLOBAL ADD POP NIL RETURN");
    LISTING("var a = 1; a + 2;",
            "0000 CONSTANT 0 '1'; "
            "0003 DEFINE_GLOBAL 0 'a'; "
            "0006 GET_GLOBAL 0 'a'; "
            "0009 ADD_CONST 1 '2'; "
            "0012 POP; "
            "0013 NIL; "
            "0014 RETURN");
    CODE("var a = 1; a & 1; a | 1; a ^ 1; a << 1; a >> 1;",
            "CONSTANT DEFINE_GLOBAL GET_GLOBAL CONSTANT BIT_AND POP GET_GLOBAL CONSTANT BIT_OR POP "
            "GET_GLOBAL CONSTANT BIT_XOR POP GET_GLOBAL CONSTANT SHIFT_LEFT POP GET_GLOBAL CONSTANT "
            "SHIFT_RIGHT POP NIL RETURN");
    CODE("var a = 1; -a; !a; ~a; #a; a .. \"s\";",
            "CONSTANT DEFINE_GLOBAL GET_GLOBAL NEGATE POP GET_GLOBAL NOT POP GET_GLOBAL BIT_NOT POP "
            "GET_GLOBAL LENGTH POP GET_GLOBAL CONSTANT CONCAT POP NIL RETURN");

    // Arithmetic on number constants is done by the compiler, as long as
    // the result is a finite number.
    LISTING("1 + 2;",
            "0000 CONSTANT 0 '3'; "
            "0003 POP; "
            "0004 NIL; "
            "0005 RETURN");
    LISTING("var x = -1; var y = 1 - 2;",
            "0000 CONSTANT 0 '-1'; "
            "0003 DEFINE_GLOBAL 0 'x'; "
            "0006 CONSTANT 1 '-1'; "
            "0009 DEFINE_GLOBAL 1 'y'; "
            "0012 NIL; "
            "0013 RETURN");
    LISTING("var a = 1; a + 2 * 3; 2 * 3 + a; a + -1;",
            "0000 CONSTANT 0 '1'; "
            "0003 DEFINE_GLOBAL 0 'a'; "
            "0006 GET_GLOBAL 0 'a'; "
            "0009 ADD_CONST 1 '6'; "
            "0012 POP; "
            "0013 CONSTANT 2 '6'; "
            "0016 GET_GLOBAL 0 'a'; "
            "0019 ADD; "
            "0020 POP; "
            "0021 GET_GLOBAL 0 'a'; "
            "0024 ADD_CONST 3 '-1'; "
            "0027 POP; "
            "0028 NIL; "
            "0029 RETURN");
    LISTING("1 / 4; (1 + 2) * 3; - -1;",
            "0000 CONSTANT 0 '0.25'; "
            "0003 POP; "
            "0004 CONSTANT 1 '9'; "
            "0007 POP; "
            "0008 CONSTANT 2 '1'; "
            "0011 POP; "
            "0012 NIL; "
            "0013 RETURN");
    CODE("1 / 0; 0 / 0; 1e308 * 10;",
            "CONSTANT CONSTANT DIVIDE POP CONSTANT CONSTANT DIVIDE POP CONSTANT MULTIPLY_CONST POP NIL "
            "RETURN");
    CODE("1 + \"a\"; -\"a\"; 2 ** 3; 7 % 2; 1 < 2;",
            "CONSTANT CONSTANT ADD POP CONSTANT NEGATE POP CONSTANT CONSTANT POWER POP CONSTANT CONSTANT "
            "MODULO POP CONSTANT LESS_CONST POP NIL RETURN");
    CODE("var a = 1; a + 1 + 2; (a or 1) + 2; -(a or 1); (if a { 1 } else { 2 }) + 3;",
            "CONSTANT DEFINE_GLOBAL GET_GLOBAL ADD_CONST ADD_CONST POP GET_GLOBAL OR POP CONSTANT "
            "ADD_CONST POP GET_GLOBAL OR POP CONSTANT NEGATE POP GET_GLOBAL JUMP_IF_FALSE CONSTANT JUMP "
            "CONSTANT ADD_CONST POP NIL RETURN");

    // An assignment takes its value off the stack.
    CODE("var a = 1; a = 2;",
            "CONSTANT DEFINE_GLOBAL CONSTANT SET_GLOBAL NIL RETURN");
    LISTING("{ var a = 1; a = 2; }",
            "0000 CONSTANT 0 '1'; "
            "0003 CONSTANT 1 '2'; "
            "0006 SET_LOCAL 1 'a'; "
            "0008 POP; "
            "0009 NIL; "
            "0010 RETURN");
    CODE_IN("fun f() { var x = 1; fun g() { x = 2; } }", "g",
            "CONSTANT SET_UPVALUE NIL RETURN");
    CODE("var a = 1; a += 2;",
            "CONSTANT DEFINE_GLOBAL GET_GLOBAL ADD_CONST SET_GLOBAL NIL RETURN");
    LISTING("{ var i = 0; i = i + 1; i += 1; }",
            "0000 CONSTANT 0 '0'; "
            "0003 GET_LOCAL 1 'i'; "
            "0005 ADD_CONST 1 '1'; "
            "0008 SET_LOCAL 1 'i'; "
            "0010 GET_LOCAL 1 'i'; "
            "0012 ADD_CONST 2 '1'; "
            "0015 SET_LOCAL 1 'i'; "
            "0017 POP; "
            "0018 NIL; "
            "0019 RETURN");

    // Short circuits leave the deciding value and jump over the other side.
    LISTING("var a = 1; var b = a and 2; var c = a or 2;",
            "0000 CONSTANT 0 '1'; "
            "0003 DEFINE_GLOBAL 0 'a'; "
            "0006 GET_GLOBAL 0 'a'; "
            "0009 AND 9 -> 16; "
            "0012 POP; "
            "0013 CONSTANT 1 '2'; "
            "0016 DEFINE_GLOBAL 1 'b'; "
            "0019 GET_GLOBAL 0 'a'; "
            "0022 OR 22 -> 29; "
            "0025 POP; "
            "0026 CONSTANT 2 '2'; "
            "0029 DEFINE_GLOBAL 2 'c'; "
            "0032 NIL; "
            "0033 RETURN");

    // Conditions pop their value as they jump.
    LISTING("var a = 1; if a { a = 2; }",
            "0000 CONSTANT 0 '1'; "
            "0003 DEFINE_GLOBAL 0 'a'; "
            "0006 GET_GLOBAL 0 'a'; "
            "0009 JUMP_IF_FALSE 9 -> 18; "
            "0012 CONSTANT 1 '2'; "
            "0015 SET_GLOBAL 0 'a'; "
            "0018 NIL; "
            "0019 RETURN");
    LISTING("var a = 1; if a { a = 2; } else { a = 3; }",
            "0000 CONSTANT 0 '1'; "
            "0003 DEFINE_GLOBAL 0 'a'; "
            "0006 GET_GLOBAL 0 'a'; "
            "0009 JUMP_IF_FALSE 9 -> 21; "
            "0012 CONSTANT 1 '2'; "
            "0015 SET_GLOBAL 0 'a'; "
            "0018 JUMP 18 -> 27; "
            "0021 CONSTANT 2 '3'; "
            "0024 SET_GLOBAL 0 'a'; "
            "0027 NIL; "
            "0028 RETURN");
    LISTING("var a = 1; if a < 2 { a = 2; }",
            "0000 CONSTANT 0 '1'; "
            "0003 DEFINE_GLOBAL 0 'a'; "
            "0006 GET_GLOBAL 0 'a'; "
            "0009 LESS_CONST 1 '2'; "
            "0012 JUMP_IF_FALSE 12 -> 21; "
            "0015 CONSTANT 2 '2'; "
            "0018 SET_GLOBAL 0 'a'; "
            "0021 NIL; "
            "0022 RETURN");
    LISTING("var b = if true { 2 } else { 3 };",
            "0000 TRUE; "
            "0001 JUMP_IF_FALSE 1 -> 10; "
            "0004 CONSTANT 0 '2'; "
            "0007 JUMP 7 -> 13; "
            "0010 CONSTANT 1 '3'; "
            "0013 DEFINE_GLOBAL 0 'b'; "
            "0016 NIL; "
            "0017 RETURN");

    // Loops: the condition, the body, and a jump back to the condition.
    LISTING("var a = 0; for a < 3 { a = a + 1; }",
            "0000 CONSTANT 0 '0'; "
            "0003 DEFINE_GLOBAL 0 'a'; "
            "0006 GET_GLOBAL 0 'a'; "
            "0009 LESS_CONST 1 '3'; "
            "0012 JUMP_IF_FALSE 12 -> 27; "
            "0015 GET_GLOBAL 0 'a'; "
            "0018 ADD_CONST 2 '1'; "
            "0021 SET_GLOBAL 0 'a'; "
            "0024 LOOP 24 -> 6; "
            "0027 NIL; "
            "0028 RETURN");
    LISTING("for { break; }",
            "0000 TRUE; "
            "0001 JUMP_IF_FALSE 1 -> 10; "
            "0004 JUMP 4 -> 10; "
            "0007 LOOP 7 -> 0; "
            "0010 NIL; "
            "0011 RETURN");
    LISTING("var a = 0; for a { continue; }",
            "0000 CONSTANT 0 '0'; "
            "0003 DEFINE_GLOBAL 0 'a'; "
            "0006 GET_GLOBAL 0 'a'; "
            "0009 JUMP_IF_FALSE 9 -> 18; "
            "0012 JUMP 12 -> 15; "
            "0015 LOOP 15 -> 6; "
            "0018 NIL; "
            "0019 RETURN");
    LISTING("var a = 0; for a < 3 { } else { 1; }",
            "0000 CONSTANT 0 '0'; "
            "0003 DEFINE_GLOBAL 0 'a'; "
            "0006 GET_GLOBAL 0 'a'; "
            "0009 LESS_CONST 1 '3'; "
            "0012 JUMP_IF_FALSE 12 -> 30; "
            "0015 GET_GLOBAL 0 'a'; "
            "0018 LESS_CONST 1 '3'; "
            "0021 JUMP_IF_FALSE 21 -> 27; "
            "0024 LOOP 24 -> 15; "
            "0027 JUMP 27 -> 34; "
            "0030 CONSTANT 2 '1'; "
            "0033 POP; "
            "0034 NIL; "
            "0035 RETURN");
    LISTING("for x in [1, 2] { }",
            "0000 NEW_LIST; "
            "0001 CONSTANT 0 '1'; "
            "0004 LIST_APPEND; "
            "0005 CONSTANT 1 '2'; "
            "0008 LIST_APPEND; "
            "0009 CONSTANT 2 '0'; "
            "0012 FOR_ITER 1 1 -> 26; "
            "0017 POP; "
            "0018 FOR_ITER 1 1 -> 26; "
            "0023 LOOP 23 -> 17; "
            "0026 POP; "
            "0027 POP; "
            "0028 NIL; "
            "0029 RETURN");
    LISTING("var l = for x in [1] { x };",
            "0000 NEW_LIST; "
            "0001 NEW_LIST; "
            "0002 CONSTANT 0 '1'; "
            "0005 LIST_APPEND; "
            "0006 CONSTANT 1 '0'; "
            "0009 FOR_ITER 2 1 -> 29; "
            "0014 GET_LOCAL 1; "
            "0016 GET_LOCAL 4 'x'; "
            "0018 LIST_APPEND; "
            "0019 POP; "
            "0020 POP; "
            "0021 FOR_ITER 2 1 -> 29; "
            "0026 LOOP 26 -> 14; "
            "0029 POP; "
            "0030 POP; "
            "0031 DEFINE_GLOBAL 0 'l'; "
            "0034 NIL; "
            "0035 RETURN");

    // Blocks pop their variables; a captured one is closed instead. The end
    // of a function does neither: returning does it.
    CODE("{ var a = 1; { var b = 2; } }",
            "CONSTANT CONSTANT POP POP NIL RETURN");
    LISTING("{ var a = 1; var f = fun() { return a; }; }",
            "0000 CONSTANT 0 '1'; "
            "0003 CLOSURE 1 '<fun anonymous>'; "
            "0006 1 local; "
            "0008 POP; "
            "0009 CLOSE_UPVALUE; "
            "0010 NIL; "
            "0011 RETURN");
    LISTING("{ var a = 1; { var b = 2; var f = fun() { return b; }; } }",
            "0000 CONSTANT 0 '1'; "
            "0003 CONSTANT 1 '2'; "
            "0006 CLOSURE 2 '<fun anonymous>'; "
            "0009 2 local; "
            "0011 POP; "
            "0012 CLOSE_UPVALUE; "
            "0013 POP; "
            "0014 NIL; "
            "0015 RETURN");
    LISTING("for x in [1, 2] { fun g() { return x; } }",
            "0000 NEW_LIST; "
            "0001 CONSTANT 0 '1'; "
            "0004 LIST_APPEND; "
            "0005 CONSTANT 1 '2'; "
            "0008 LIST_APPEND; "
            "0009 CONSTANT 2 '0'; "
            "0012 FOR_ITER 1 1 -> 32; "
            "0017 CLOSURE 3 '<fun g>'; "
            "0020 3 local; "
            "0022 POP; "
            "0023 CLOSE_UPVALUE; "
            "0024 FOR_ITER 1 1 -> 32; "
            "0029 LOOP 29 -> 17; "
            "0032 POP; "
            "0033 POP; "
            "0034 NIL; "
            "0035 RETURN");

    // Functions and closures.
    LISTING("fun f() { }",
            "0000 CLOSURE 0 '<fun f>'; "
            "0003 DEFINE_GLOBAL 0 'f'; "
            "0006 NIL; "
            "0007 RETURN");
    LISTING_IN("fun f() { }", "f",
            "0000 NIL; "
            "0001 RETURN");
    LISTING_IN("fun f() { return; }", "f",
            "0000 NIL; "
            "0001 RETURN");
    LISTING_IN("fun f(a) { if a { return 1; } return 2; }", "f",
            "0000 GET_LOCAL 1 'a'; "
            "0002 JUMP_IF_FALSE 2 -> 9; "
            "0005 CONSTANT 0 '1'; "
            "0008 RETURN; "
            "0009 CONSTANT 1 '2'; "
            "0012 RETURN");
    LISTING_IN("fun f(a) { if a { return 1; } else { return 2; } }", "f",
            "0000 GET_LOCAL 1 'a'; "
            "0002 JUMP_IF_FALSE 2 -> 12; "
            "0005 CONSTANT 0 '1'; "
            "0008 RETURN; "
            "0009 JUMP 9 -> 16; "
            "0012 CONSTANT 1 '2'; "
            "0015 RETURN; "
            "0016 NIL; "
            "0017 RETURN");
    LISTING_IN("fun f(a) { var b = a; { var c = b; } }", "f",
            "0000 GET_LOCAL 1 'a'; "
            "0002 GET_LOCAL 2 'b'; "
            "0004 POP; "
            "0005 NIL; "
            "0006 RETURN");
    LISTING_IN("fun f(a, b) { return a + b; }", "f",
            "0000 GET_LOCAL 1 'a'; "
            "0002 GET_LOCAL 2 'b'; "
            "0004 ADD; "
            "0005 RETURN");
    LISTING("var f = fun(a) { return a; };",
            "0000 CLOSURE 0 '<fun anonymous>'; "
            "0003 DEFINE_GLOBAL 0 'f'; "
            "0006 NIL; "
            "0007 RETURN");
    LISTING_IN("fun f() { var x = 1; fun g() { return x; } return g; }", "f",
            "0000 CONSTANT 0 '1'; "
            "0003 CLOSURE 1 '<fun g>'; "
            "0006 1 local; "
            "0008 GET_LOCAL 2 'g'; "
            "0010 RETURN");
    LISTING_IN("fun f() { var x = 1; fun g() { return x; } return g; }", "g",
            "0000 GET_UPVALUE 0 'x'; "
            "0002 RETURN");
    LISTING_IN("fun f() { var x = 1; fun g() { fun h() { return x; } } }", "g",
            "0000 CLOSURE 0 '<fun h>'; "
            "0003 0 upvalue; "
            "0005 NIL; "
            "0006 RETURN");
    LISTING_IN("fun f() { var x = 1; fun g() { fun h() { return x; } } }", "h",
            "0000 GET_UPVALUE 0 'x'; "
            "0002 RETURN");
    CODE_IN("fun f() { yield 1; }", "f",
            "CONSTANT YIELD POP NIL RETURN");

    // Lists, maps, fields and calls.
    CODE("var l = [1, 2]; l[0]; l[0] = 3; l[0:1];",
            "NEW_LIST CONSTANT LIST_APPEND CONSTANT LIST_APPEND DEFINE_GLOBAL GET_GLOBAL CONSTANT "
            "GET_GUARDED POP GET_GLOBAL CONSTANT CONSTANT SET_GUARDED GET_GLOBAL CONSTANT CONSTANT "
            "SLICE POP NIL RETURN");
    CODE("var m = [\"a\" = 1]; m.a; m.a = 2; m[\"a\"];",
            "NEW_MAP CONSTANT CONSTANT MAP_INSERT DEFINE_GLOBAL GET_GLOBAL GET_FIELD POP GET_GLOBAL "
            "CONSTANT SET_FIELD GET_GLOBAL CONSTANT GET_GUARDED POP NIL RETURN");
    LISTING("var m = [=]; m.f(1); m->f(1);",
            "0000 NEW_MAP; "
            "0001 DEFINE_GLOBAL 0 'm'; "
            "0004 GET_GLOBAL 0 'm'; "
            "0007 GET_FIELD 0 'f'; "
            "0010 CONSTANT 3 '1'; "
            "0013 CALL 1; "
            "0015 POP; "
            "0016 GET_GLOBAL 0 'm'; "
            "0019 METHOD 4 'f'; "
            "0022 CONSTANT 7 '1'; "
            "0025 CALL 2; "
            "0027 POP; "
            "0028 NIL; "
            "0029 RETURN");
    // Which arguments to spread, the first by the lowest bit; the receiver
    // of an arrow is one of them.
    LISTING("var l = []; print(1, ..l); l->push(..l, 2);",
            "0000 NEW_LIST; "
            "0001 DEFINE_GLOBAL 0 'l'; "
            "0004 GET_GLOBAL 1 'print'; "
            "0007 CONSTANT 0 '1'; "
            "0010 GET_GLOBAL 0 'l'; "
            "0013 CALL_SPREAD 2 00000002; "
            "0019 POP; "
            "0020 GET_GLOBAL 0 'l'; "
            "0023 METHOD 1 'push'; "
            "0026 GET_GLOBAL 0 'l'; "
            "0029 CONSTANT 4 '2'; "
            "0032 CALL_SPREAD 3 00000002; "
            "0038 POP; "
            "0039 NIL; "
            "0040 RETURN");
    CODE("var l = [1]; l[0] += 1;",
            "NEW_LIST CONSTANT LIST_APPEND DEFINE_GLOBAL GET_GLOBAL CONSTANT DUP2 GET_GUARDED ADD_CONST "
            "SET_INDEX NIL RETURN");
    CODE("var m = [=]; m.a += 1;",
            "NEW_MAP DEFINE_GLOBAL GET_GLOBAL DUP GET_FIELD ADD_CONST SET_FIELD NIL RETURN");
    LISTING_IN("fun f([x, y], z) { return y; }", "f",
            "0000 GET_LOCAL 1; "
            "0002 UNPACK 2; "
            "0004 GET_LOCAL 4 'y'; "
            "0006 RETURN");
    LISTING("var [a, b] = [1, 2];",
            "0000 NEW_LIST; "
            "0001 CONSTANT 0 '1'; "
            "0004 LIST_APPEND; "
            "0005 CONSTANT 1 '2'; "
            "0008 LIST_APPEND; "
            "0009 UNPACK 2; "
            "0011 DEFINE_GLOBAL 1 'b'; "
            "0014 DEFINE_GLOBAL 0 'a'; "
            "0017 NIL; "
            "0018 RETURN");
    CODE("var a = 1; a is 2; a in [1];",
            "CONSTANT DEFINE_GLOBAL GET_GLOBAL CONSTANT IS POP GET_GLOBAL NEW_LIST CONSTANT LIST_APPEND "
            "IN POP NIL RETURN");

    // Strings with values in them.
    LISTING("var s = \"a %(1) b\";",
            "0000 CONSTANT 0 'a '; "
            "0003 CONSTANT 1 '1'; "
            "0006 STRINGIFY; "
            "0007 CONCAT; "
            "0008 CONSTANT 2 ' b'; "
            "0011 CONCAT; "
            "0012 DEFINE_GLOBAL 0 's'; "
            "0015 NIL; "
            "0016 RETURN");
    LISTING("var s = \"%(1:8.2)\";",
            "0000 CONSTANT 0 ''; "
            "0003 CONSTANT 1 '1'; "
            "0006 FORMAT 8.2; "
            "0010 CONCAT; "
            "0011 DEFINE_GLOBAL 0 's'; "
            "0014 NIL; "
            "0015 RETURN");

    // Chained comparisons keep the middle operand for the next one.
    CODE("var a = 1; var b = 1 < a < 3;",
            "CONSTANT DEFINE_GLOBAL CONSTANT GET_GLOBAL DUP2 LESS AND POP CONSTANT LESS SET_LOCAL JUMP "
            "SET_LOCAL POP DEFINE_GLOBAL NIL RETURN");

    // match is a chain of comparisons with the subject.
    LISTING("var a = 1; match a { 1 { 2; } 3, 4 { 5; } } else { 6; }",
            "0000 CONSTANT 0 '1'; "
            "0003 DEFINE_GLOBAL 0 'a'; "
            "0006 GET_GLOBAL 0 'a'; "
            "0009 GET_LOCAL 1; "
            "0011 CONSTANT 1 '1'; "
            "0014 EQUAL; "
            "0015 AND 15 -> 26; "
            "0018 POP; "
            "0019 CONSTANT 2 '2'; "
            "0022 POP; "
            "0023 JUMP 23 -> 59; "
            "0026 POP; "
            "0027 GET_LOCAL 1; "
            "0029 CONSTANT 3 '3'; "
            "0032 EQUAL; "
            "0033 OR 33 -> 46; "
            "0036 POP; "
            "0037 GET_LOCAL 1; "
            "0039 CONSTANT 4 '4'; "
            "0042 EQUAL; "
            "0043 AND 43 -> 54; "
            "0046 POP; "
            "0047 CONSTANT 5 '5'; "
            "0050 POP; "
            "0051 JUMP 51 -> 59; "
            "0054 POP; "
            "0055 CONSTANT 6 '6'; "
            "0058 POP; "
            "0059 POP; "
            "0060 NIL; "
            "0061 RETURN");
    LISTING("match { true { 1; } }",
            "0000 TRUE; "
            "0001 AND 1 -> 12; "
            "0004 POP; "
            "0005 CONSTANT 0 '1'; "
            "0008 POP; "
            "0009 JUMP 9 -> 13; "
            "0012 POP; "
            "0013 NIL; "
            "0014 RETURN");

    // try, import and classes.
    LISTING("try { 1; } else e { 2; }",
            "0000 TRY 0 -> 11; "
            "0003 CONSTANT 0 '1'; "
            "0006 POP; "
            "0007 END_TRY; "
            "0008 JUMP 8 -> 16; "
            "0011 CONSTANT 1 '2'; "
            "0014 POP; "
            "0015 POP; "
            "0016 NIL; "
            "0017 RETURN");
    // defer: the block is a closure in a hidden local, called at the end of
    // the enclosing block and by the handler that raises the error again.
    CODE("{ defer { 1; } 2; }",
            "CLOSURE TRY CONSTANT POP END_TRY GET_LOCAL CALL POP JUMP GET_LOCAL CALL POP RAISE POP NIL RETURN");
    // A return runs it with the value on the stack; the end of the function
    // is not reached, so only the handler is left there.
    CODE_IN("fun f() { defer { 1; } return 2; }", "f",
            "CLOSURE TRY CONSTANT END_TRY GET_LOCAL CALL POP RETURN GET_LOCAL CALL POP RAISE");
    // A return from a try block alone still leaves its handler to the VM.
    CODE_IN("fun f() { try { return 1; } else { } }", "f",
            "TRY CONSTANT RETURN END_TRY JUMP POP NIL RETURN");
    // break ends the handlers of the loop's body before its locals go.
    CODE_IN("fun f() { for true { defer { } break; } }", "f",
            "TRUE JUMP_IF_FALSE CLOSURE TRY END_TRY GET_LOCAL CALL POP POP JUMP END_TRY GET_LOCAL CALL POP JUMP GET_LOCAL CALL POP RAISE POP LOOP NIL RETURN");
    LISTING("import math;",
            "0000 IMPORT 0 'math'; "
            "0003 DEFINE_GLOBAL 0 'math'; "
            "0006 NIL; "
            "0007 RETURN");
    LISTING("class A { } class B is A { }",
            "0000 CLASS 0 'A'; "
            "0003 DEFINE_GLOBAL 0 'A'; "
            "0006 CLASS 1 'B'; "
            "0009 GET_GLOBAL 0 'A'; "
            "0012 INHERIT; "
            "0013 DEFINE_GLOBAL 1 'B'; "
            "0016 NIL; "
            "0017 RETURN");
    LISTING("class A { var x = 1; var _p; fun init(self) { self.x = 2; self._p = 3; } }",
            "0000 CLASS 0 'A'; "
            "0003 CONSTANT 1 '1'; "
            "0006 CLASS_FIELD 2 'x'; "
            "0009 CLASS_REQUIRED 3 '_p'; "
            "0012 CLOSURE 4 '<fun init>'; "
            "0015 CLASS_METHOD 5 'init'; "
            "0018 DEFINE_GLOBAL 0 'A'; "
            "0021 NIL; "
            "0022 RETURN");
    LISTING_IN("class A { var x = 1; var _p; fun init(self) { self.x = 2; self._p = 3; } }", "init",
            "0000 GET_LOCAL 1 'self'; "
            "0002 CONSTANT 3 '2'; "
            "0005 SET_FIELD 0 'x'; "
            "0008 GET_LOCAL 1 'self'; "
            "0010 CONSTANT 7 '3'; "
            "0013 SET_FIELD 4 '_p'; "
            "0016 GET_LOCAL 1 'self'; "
            "0018 RETURN");

    // A syntax error compiles to nothing.
    CODE("var;",
            "error");
    CODE("1 +;",
            "error");
}

/* The lexer: the tokens a piece of source is cut into. */

// In the order of TokenType.
static const char *const tokenNames[] = {
    "LEFT_PAREN", "RIGHT_PAREN", "LEFT_BRACE", "RIGHT_BRACE", "LEFT_BRACKET", "RIGHT_BRACKET",
    "COMMA", "DOT", "DOT_DOT", "HASHTAG", "MINUS", "PLUS", "SEMICOLON", "COLON", "ARROW", "TILDE",
    "SLASH", "STAR", "BANG", "NOT", "BANG_EQUAL", "EQUAL", "EQUAL_EQUAL", "GREATER",
    "GREATER_EQUAL", "LESS", "LESS_EQUAL", "AMP", "AMP_AMP", "PIPE", "PIPE_PIPE", "PERCENT",
    "STAR_STAR", "PLUS_EQUAL", "MINUS_EQUAL", "STAR_EQUAL", "SLASH_EQUAL", "PERCENT_EQUAL",
    "STAR_STAR_EQUAL", "DOT_DOT_EQUAL", "CARET", "LESS_LESS", "GREATER_GREATER", "AMP_EQUAL",
    "PIPE_EQUAL", "CARET_EQUAL", "LESS_LESS_EQUAL", "GREATER_GREATER_EQUAL", "BACKSLASH",
    "BACKSLASH_EQUAL", "IDENTIFIER", "STRING", "INTERPOLATION", "NUMBER", "AND", "ELSE", "FALSE",
    "FOR", "FUN", "IF", "NIL", "OR", "RETURN", "TRUE", "VAR", "DEF", "BREAK", "CONTINUE", "MATCH",
    "IN", "TRY", "DEFER", "IMPORT", "CLASS", "IS", "YIELD", "ERROR", "EOF",
};

static char lexed[4096];

// The tokens of [source] by name, up to and without the end of file. The
// tokens whose text matters (names, numbers, strings, errors) are followed
// by it in parentheses; with [lines] every token is followed by ":line".
static const char *lex(const char *source, bool lines) {
    Lexer lexer;
    size_t used = 0;
    noxInitLexer(&lexer, source);
    lexed[0] = '\0';

    for (int count = 0; count < 200; count++) {
        Token token = noxLexToken(&lexer);
        if (token.type == TOKEN_EOF) {
            break;
        }
        if (used > 0) {
            used += (size_t)snprintf(lexed + used, sizeof(lexed) - used, " ");
        }
        used += (size_t)snprintf(lexed + used, sizeof(lexed) - used, "%s", tokenNames[token.type]);
        if (token.type == TOKEN_IDENTIFIER || token.type == TOKEN_NUMBER || token.type == TOKEN_STRING ||
            token.type == TOKEN_INTERPOLATION || token.type == TOKEN_ERROR) {
            used += (size_t)snprintf(lexed + used, sizeof(lexed) - used, "(%.*s)", token.length, token.chars);
        }
        if (lines) {
            used += (size_t)snprintf(lexed + used, sizeof(lexed) - used, ":%d", token.line);
        }
        if (token.type == TOKEN_ERROR && strcmp(token.chars, "Unexpected character.") != 0) {
            // The other errors leave the lexer nowhere useful.
            break;
        }
        if (used >= sizeof(lexed) - 1) {
            break;
        }
    }
    return lexed;
}

static void checkTokens(const char *file, int line, const char *source, bool lines, const char *expected) {
    const char *actual = lex(source, lines);
    checks++;
    if (strcmp(actual, expected) != 0) {
        failures++;
        fprintf(stderr, "%s:%d: tokens of `%s` differ\n  expected: %s\n  actual:   %s\n", file, line, source, expected,
                actual);
    }
}

#define TOKENS(source, expected) checkTokens(__FILE__, __LINE__, source, false, expected)
// The same with the line of each token.
#define TOKEN_LINES(source, expected) checkTokens(__FILE__, __LINE__, source, true, expected)

static void testLexer(void) {
    CHECK(sizeof(tokenNames) / sizeof(tokenNames[0]) == TOKEN_EOF + 1);

// Punctuation: the longest operator wins.
    TOKENS("( ) { } [ ] , ; : ~ #",
            "LEFT_PAREN RIGHT_PAREN LEFT_BRACE RIGHT_BRACE LEFT_BRACKET RIGHT_BRACKET COMMA SEMICOLON COLON "
            "TILDE HASHTAG");
    TOKENS(". .. ..= ->", "DOT DOT_DOT DOT_DOT_EQUAL ARROW");
    TOKENS("+ += - -= * *= ** **= / /= % %= \\ \\=",
            "PLUS PLUS_EQUAL MINUS MINUS_EQUAL STAR STAR_EQUAL STAR_STAR STAR_STAR_EQUAL SLASH SLASH_EQUAL "
            "PERCENT PERCENT_EQUAL BACKSLASH BACKSLASH_EQUAL");
    TOKENS("! != = == < <= << <<= > >= >> >>=",
            "BANG BANG_EQUAL EQUAL EQUAL_EQUAL LESS LESS_EQUAL LESS_LESS LESS_LESS_EQUAL GREATER "
            "GREATER_EQUAL GREATER_GREATER GREATER_GREATER_EQUAL");
    TOKENS("& && &= | || |= ^ ^=", "AMP AMP_AMP AMP_EQUAL PIPE PIPE_PIPE PIPE_EQUAL CARET CARET_EQUAL");
    TOKENS("a+=-1", "IDENTIFIER(a) PLUS_EQUAL MINUS NUMBER(1)");
    TOKENS("a...b", "IDENTIFIER(a) DOT_DOT DOT IDENTIFIER(b)");
    TOKENS("a<<<b", "IDENTIFIER(a) LESS_LESS LESS IDENTIFIER(b)");
    TOKENS("a**=*b", "IDENTIFIER(a) STAR_STAR_EQUAL STAR IDENTIFIER(b)");
    TOKENS("[=] [:]", "LEFT_BRACKET EQUAL RIGHT_BRACKET LEFT_BRACKET COLON RIGHT_BRACKET");

    // Keywords, and names that only start like one.
    TOKENS("and or not is in", "AND OR NOT IS IN");
    TOKENS("if else for match break continue return yield", "IF ELSE FOR MATCH BREAK CONTINUE RETURN YIELD");
    TOKENS("var def fun class import try", "VAR DEF FUN CLASS IMPORT TRY");
    TOKENS("nil true false", "NIL TRUE FALSE");
    TOKENS("And nils iff fork _ _a a1 a_b classy format",
            "IDENTIFIER(And) IDENTIFIER(nils) IDENTIFIER(iff) IDENTIFIER(fork) IDENTIFIER(_) IDENTIFIER(_a) "
            "IDENTIFIER(a1) IDENTIFIER(a_b) IDENTIFIER(classy) IDENTIFIER(format)");
    TOKENS("self init error print", "IDENTIFIER(self) IDENTIFIER(init) IDENTIFIER(error) IDENTIFIER(print)");

    // Numbers.
    TOKENS("0 12 1.5 0.25 1_000 1_0.0_1",
            "NUMBER(0) NUMBER(12) NUMBER(1.5) NUMBER(0.25) NUMBER(1_000) NUMBER(1_0.0_1)");
    TOKENS("1e3 1E3 2.5e-4 1e+2", "NUMBER(1e3) NUMBER(1E3) NUMBER(2.5e-4) NUMBER(1e+2)");
    TOKENS("0xff 0XFF 0xdead_beef 0b1010 0B1 0b1_0",
            "NUMBER(0xff) NUMBER(0XFF) NUMBER(0xdead_beef) NUMBER(0b1010) NUMBER(0B1) NUMBER(0b1_0)");
    TOKENS("1. .5 1.e3", "NUMBER(1) DOT DOT NUMBER(5) NUMBER(1) DOT IDENTIFIER(e3)");
    TOKENS("1.x 1..2", "NUMBER(1) DOT IDENTIFIER(x) NUMBER(1) DOT_DOT NUMBER(2)");
    TOKENS("1e", "ERROR(Malformed number.)");
    TOKENS("1e+", "ERROR(Malformed number.)");
    TOKENS("1e+x", "ERROR(Malformed number.)");
    TOKENS("12abc", "ERROR(Malformed number.)");
    TOKENS("0b12", "ERROR(Malformed number.)");
    TOKENS("0xfg", "ERROR(Malformed number.)");
    TOKENS("0x", "ERROR(Malformed number.)");
    TOKENS("1__0", "ERROR(Malformed number.)");
    TOKENS("1_", "ERROR(Malformed number.)");
    TOKENS("1.5.2", "NUMBER(1.5) DOT NUMBER(2)");

    // Strings; an escaped quote or percent sign does not end or split one.
    TOKENS("\"\" \"a\" \"a b\"", "STRING(\"\") STRING(\"a\") STRING(\"a b\")");
    TOKENS("\"a\\\"b\" \"a\\\\\" \"\\%(x)\" \"100%\" \"%\"",
            "STRING(\"a\\\"b\") STRING(\"a\\\\\") STRING(\"\\%(x)\") STRING(\"100%\") STRING(\"%\")");
    TOKENS("\"a", "ERROR(Unterminated string.)");
    TOKENS("\"a\\\"", "ERROR(Unterminated string.)");
    TOKENS("\"\\", "ERROR(Unterminated string.)");

    // A string with values in it comes out in pieces around their tokens.
    TOKENS("\"a %(b) c\"", "INTERPOLATION(\"a %() IDENTIFIER(b) STRING() c\")");
    TOKENS("\"%(1)%(2)\"", "INTERPOLATION(\"%() NUMBER(1) INTERPOLATION()%() NUMBER(2) STRING()\")");
    TOKENS("\"a %(f(1, (2))) c\"",
            "INTERPOLATION(\"a %() IDENTIFIER(f) LEFT_PAREN NUMBER(1) COMMA LEFT_PAREN NUMBER(2) RIGHT_PAREN "
            "RIGHT_PAREN STRING() c\")");
    TOKENS("\"a %(\"b %(c) d\") e\"",
            "INTERPOLATION(\"a %() INTERPOLATION(\"b %() IDENTIFIER(c) STRING() d\") STRING() e\")");
    TOKENS("\"a %(b", "INTERPOLATION(\"a %() IDENTIFIER(b)");
    TOKENS("\"a %(b:8.2) c\"", "INTERPOLATION(\"a %() IDENTIFIER(b) COLON NUMBER(8.2) STRING() c\")");
    TOKENS("\"%({ x })\"", "INTERPOLATION(\"%() LEFT_BRACE IDENTIFIER(x) RIGHT_BRACE STRING()\")");
    TOKENS("\"%(\"%(\"%(\"%(\"%(\"%(\"%(\"%(\"%(1)\")\")\")\")\")\")\")\")\"",
            "INTERPOLATION(\"%() INTERPOLATION(\"%() INTERPOLATION(\"%() INTERPOLATION(\"%() INTERPOLATION(\"%() "
            "INTERPOLATION(\"%() INTERPOLATION(\"%() INTERPOLATION(\"%() ERROR(Too many nested string "
            "interpolations.)");
    TOKENS("\"%(\"%(\"%(\"%(\"%(\"%(\"%(\"%(1)\")\")\")\")\")\")\")\"",
            "INTERPOLATION(\"%() INTERPOLATION(\"%() INTERPOLATION(\"%() INTERPOLATION(\"%() INTERPOLATION(\"%() "
            "INTERPOLATION(\"%() INTERPOLATION(\"%() INTERPOLATION(\"%() NUMBER(1) STRING()\") STRING()\") "
            "STRING()\") STRING()\") STRING()\") STRING()\") STRING()\") STRING()\")");

    // Comments and blank space are skipped.
    TOKENS("a // b\nc", "IDENTIFIER(a) IDENTIFIER(c)");
    TOKENS("a /* b */ c", "IDENTIFIER(a) IDENTIFIER(c)");
    TOKENS("a /* b /* c */ d */ e", "IDENTIFIER(a) IDENTIFIER(e)");
    TOKENS("a /* b", "IDENTIFIER(a) ERROR(Unterminated block comment.)");
    TOKENS("a /* b /* c */", "IDENTIFIER(a) ERROR(Unterminated block comment.)");
    TOKENS("a / b", "IDENTIFIER(a) SLASH IDENTIFIER(b)");
    TOKENS("//", "");
    TOKENS("/**/", "");
    TOKENS(" \t\r\n", "");
    TOKENS("", "");

    // What no token starts with.
    TOKENS("@", "ERROR(Unexpected character.)");
    TOKENS("a $ b", "IDENTIFIER(a) ERROR(Unexpected character.) IDENTIFIER(b)");
    TOKENS("a ? b", "IDENTIFIER(a) ERROR(Unexpected character.) IDENTIFIER(b)");
    TOKENS("'a'", "ERROR(Unexpected character.) IDENTIFIER(a) ERROR(Unexpected character.)");
    TOKENS("`", "ERROR(Unexpected character.)");

    // Lines. A string that spans lines carries the line it ends on.
    TOKEN_LINES("a\nb\n\nc", "IDENTIFIER(a):1 IDENTIFIER(b):2 IDENTIFIER(c):4");
    TOKEN_LINES("a /* \n\n */ b", "IDENTIFIER(a):1 IDENTIFIER(b):3");
    TOKEN_LINES("\"a\nb\" c", "STRING(\"a\nb\"):2 IDENTIFIER(c):2");
    TOKEN_LINES("\"a %(\nb\n) c\" d", "INTERPOLATION(\"a %():1 IDENTIFIER(b):2 STRING() c\"):3 IDENTIFIER(d):3");
    TOKEN_LINES("a // x\n// y\nb", "IDENTIFIER(a):1 IDENTIFIER(b):3");
    TOKEN_LINES("\"a\\\nb\" c", "STRING(\"a\\\nb\"):2 IDENTIFIER(c):2");
}

/* Values, the string table and maps, used directly. */

// A VM that does not collect by itself: these tests hold objects in C
// variables, where the collector would not find them.
static NoxVM *openQuietVM(void) {
    NoxVM *vm = openVM();
    nox_gc_stop(vm);
    return vm;
}

static ObjString *str(NoxVM *vm, const char *chars) {
    return noxCopyString(vm, chars, (int)strlen(chars));
}

// The string "<prefix><number>".
static ObjString *numbered(NoxVM *vm, const char *prefix, int number) {
    char chars[64];
    snprintf(chars, sizeof(chars), "%s%d", prefix, number);
    return str(vm, chars);
}

static bool isPowerOfTwo(int number) {
    return number > 0 && (number & (number - 1)) == 0;
}

// Made from their bits: some compilers refuse a division by zero they can
// see.
static double fromBits(uint64_t bits) {
    double number;
    memcpy(&number, &bits, sizeof(number));
    return number;
}

static double notANumber(void) {
    return fromBits(0x7ff8000000000000ULL);
}

static double infinity(void) {
    return fromBits(0x7ff0000000000000ULL);
}

#define LONG_TEXT "a string of more than forty bytes, which is not interned"

static void testValues(void) {
    NoxVM *vm = openQuietVM();
    double nan = notANumber();

    // A value is of exactly one kind.
    Value samples[6];
    samples[0] = NIL_VAL;
    samples[1] = BOOL_VAL(true);
    samples[2] = BOOL_VAL(false);
    samples[3] = NUMBER_VAL(0);
    samples[4] = NUMBER_VAL(nan);
    samples[5] = OBJ_VAL(str(vm, "a"));
    for (int i = 0; i < 6; i++) {
        int kinds = (IS_NIL(samples[i]) ? 1 : 0) + (IS_BOOL(samples[i]) ? 1 : 0) + (IS_NUMBER(samples[i]) ? 1 : 0) +
                    (IS_OBJ(samples[i]) ? 1 : 0) + (IS_UNDEFINED(samples[i]) ? 1 : 0);
        CHECK(kinds == 1);
    }
    CHECK(IS_UNDEFINED(UNDEFINED_VAL) && !IS_NIL(UNDEFINED_VAL));

    // A pointer from the heap comes back exactly, with any bits the C
    // library keeps in its top byte (Android tags them). The VM above has
    // already made the heap fit NaN boxing if it had to.
    for (int i = 0; i < 64; i++) {
        size_t size = (size_t)16 << (i % 16);
        void *block = malloc(size);
        CHECK(block != NULL && (void *)AS_OBJ(OBJ_VAL((Obj *)block)) == block);
        free(block);
    }

    // Numbers come back as they went in, the odd ones too.
    double numbers[8];
    numbers[0] = 0.0;
    numbers[1] = -0.0;
    numbers[2] = 1.5;
    numbers[3] = -1e308;
    numbers[4] = 5e-324;
    numbers[5] = infinity();
    numbers[6] = -infinity();
    numbers[7] = 9007199254740993.0;
    for (int i = 0; i < 8; i++) {
        Value value = NUMBER_VAL(numbers[i]);
        CHECK(IS_NUMBER(value) && !IS_OBJ(value) && !IS_NIL(value) && !IS_BOOL(value));
        double back = AS_NUMBER(value);
        CHECK(memcmp(&numbers[i], &back, sizeof(double)) == 0);
    }
    CHECK(IS_NUMBER(NUMBER_VAL(nan)) && AS_NUMBER(NUMBER_VAL(nan)) != AS_NUMBER(NUMBER_VAL(nan)));
    CHECK(IS_NUMBER(NUMBER_VAL(-nan)));
    CHECK(AS_BOOL(BOOL_VAL(true)) && !AS_BOOL(BOOL_VAL(false)));

    // A NaN with any payload, pushed by the host, is a number and nothing else.
    uint64_t payloads[4];
    payloads[0] = 0xfffc000000001234ULL;
    payloads[1] = 0x7ffc000000000001ULL;
    payloads[2] = 0x7ffc000000000003ULL;
    payloads[3] = 0xffffffffffffffffULL;
    for (int i = 0; i < 4; i++) {
        double odd;
        memcpy(&odd, &payloads[i], sizeof(odd));
        nox_push_number(vm, odd);
        CHECK(nox_type(vm, -1) == NOX_TYPE_NUMBER);
        CHECK(IS_NUMBER(vm->exec.stackTop[-1]) && !IS_OBJ(vm->exec.stackTop[-1]) && !IS_NIL(vm->exec.stackTop[-1]));
        nox_pop(vm, 1);
    }

    // Equality.
    CHECK(noxValuesEqual(NUMBER_VAL(1), NUMBER_VAL(1.0)));
    CHECK(noxValuesEqual(NUMBER_VAL(0.0), NUMBER_VAL(-0.0)));
    CHECK(!noxValuesEqual(NUMBER_VAL(1), NUMBER_VAL(2)));
    CHECK(!noxValuesEqual(NUMBER_VAL(nan), NUMBER_VAL(nan)));
    CHECK(noxValuesEqual(NIL_VAL, NIL_VAL));
    CHECK(noxValuesEqual(BOOL_VAL(true), BOOL_VAL(true)));
    CHECK(!noxValuesEqual(BOOL_VAL(true), BOOL_VAL(false)));
    CHECK(!noxValuesEqual(BOOL_VAL(true), NUMBER_VAL(1)));
    CHECK(!noxValuesEqual(BOOL_VAL(false), NUMBER_VAL(0)));
    CHECK(!noxValuesEqual(NIL_VAL, BOOL_VAL(false)));
    CHECK(!noxValuesEqual(NIL_VAL, NUMBER_VAL(0)));
    CHECK(!noxValuesEqual(OBJ_VAL(str(vm, "1")), NUMBER_VAL(1)));
    CHECK(!noxValuesEqual(OBJ_VAL(str(vm, "")), NIL_VAL));
    CHECK(noxValuesEqual(OBJ_VAL(str(vm, "a")), OBJ_VAL(str(vm, "a"))));
    CHECK(!noxValuesEqual(OBJ_VAL(str(vm, "a")), OBJ_VAL(str(vm, "b"))));
    CHECK(!noxValuesEqual(OBJ_VAL(str(vm, "a")), OBJ_VAL(str(vm, "A"))));
    // Lists and maps are equal to themselves only.
    ObjList *list = noxNewList(vm);
    CHECK(noxValuesEqual(OBJ_VAL(list), OBJ_VAL(list)));
    CHECK(!noxValuesEqual(OBJ_VAL(list), OBJ_VAL(noxNewList(vm))));
    CHECK(!noxValuesEqual(OBJ_VAL(noxNewMap(vm)), OBJ_VAL(noxNewMap(vm))));

    // Only nil and false are false.
    CHECK(noxValueFalsey(NIL_VAL) && noxValueFalsey(BOOL_VAL(false)));
    CHECK(!noxValueFalsey(BOOL_VAL(true)) && !noxValueFalsey(NUMBER_VAL(0)) && !noxValueFalsey(NUMBER_VAL(nan)));
    CHECK(!noxValueFalsey(OBJ_VAL(str(vm, ""))) && !noxValueFalsey(OBJ_VAL(list)));

    // An array of values grows as it is written and gives its memory back.
    size_t before = vm->bytesAllocated;
    ValueArray array;
    noxInitValueArray(&array);
    CHECK(array.count == 0 && array.capacity == 0 && array.values == NULL);
    for (int i = 0; i < 1000; i++) {
        noxWriteValueArray(vm, &array, NUMBER_VAL(i));
    }
    CHECK(array.count == 1000 && array.capacity >= 1000);
    CHECK(AS_NUMBER(array.values[0]) == 0 && AS_NUMBER(array.values[999]) == 999);
    CHECK(vm->bytesAllocated >= before + 1000 * sizeof(Value));
    CHECK(noxValueArrayRoom(vm, &array, 1));
    noxFreeValueArray(vm, &array);
    CHECK(array.count == 0 && array.capacity == 0 && array.values == NULL);
    CHECK(vm->bytesAllocated == before);

    nox_free(vm);
}

static void testStrings(void) {
    NoxVM *vm = openQuietVM();

    // A short string is one object however many times it is made.
    ObjString *a = str(vm, "hello");
    CHECK(a->length == 5 && memcmp(a->chars, "hello", 6) == 0);
    CHECK(str(vm, "hello") == a);
    CHECK(noxCopyString(vm, "hello world", 5) == a);
    CHECK(str(vm, "hellO") != a);
    CHECK(str(vm, "") == str(vm, "") && str(vm, "")->length == 0);
    CHECK(noxStringSetFind(&vm->strings, "hello", 5, noxHashChars("hello", 5)) == a);
    CHECK(noxStringSetFind(&vm->strings, "hellp", 5, noxHashChars("hellp", 5)) == NULL);
    CHECK(noxStringHash(a) == noxHashChars("hello", 5));

    // What a program computes is not interned: another object each time,
    // equal by content, that leads to the interned one when asked.
    ObjString *made = noxNewString(vm, "hello", 5);
    *vm->exec.stackTop++ = OBJ_VAL(made);
    CHECK(made != a && !made->interned && a->interned);
    CHECK(noxStringsEqual(made, a) && noxStringsEqual(a, made) && noxValuesEqual(OBJ_VAL(made), OBJ_VAL(a)));
    CHECK(!noxStringsEqual(made, str(vm, "hellp")) && !noxStringsEqual(made, str(vm, "hell")));
    CHECK(noxStringHash(made) == noxStringHash(a));
    CHECK(noxInternString(vm, made) == a && !made->interned);
    ObjString *joined = noxConcatStrings(vm, str(vm, "hel"), str(vm, "lo"));
    CHECK(joined != a && noxStringsEqual(joined, a));
    vm->exec.stackTop--;
    // A short concatenation looks for the interned string first: the keys
    // a program builds over and over are not allocated each time.
    CHECK(noxConcatShort(vm, OBJ_VAL(str(vm, "hel")), OBJ_VAL(str(vm, "lo"))) == a);
    CHECK(noxConcatShort(vm, OBJ_VAL(str(vm, "k")), NUMBER_VAL(12)) != noxConcatShort(vm, OBJ_VAL(str(vm, "k")), NUMBER_VAL(12)));
    // With no interned equal, the string itself is interned, where it is.
    ObjString *fresh = noxNewString(vm, "not seen before", 15);
    *vm->exec.stackTop++ = OBJ_VAL(fresh);
    CHECK(noxStringSetFind(&vm->strings, "not seen before", 15, noxHashChars("not seen before", 15)) == NULL);
    CHECK(noxInternString(vm, fresh) == fresh && fresh->interned);
    CHECK(str(vm, "not seen before") == fresh);
    vm->exec.stackTop--;

    // The longest one that still is, and the shortest that is not.
    char text[NOX_SHORT_STRING + 2];
    memset(text, 'x', sizeof(text));
    CHECK(noxCopyString(vm, text, NOX_SHORT_STRING) == noxCopyString(vm, text, NOX_SHORT_STRING));
    CHECK(noxCopyString(vm, text, NOX_SHORT_STRING + 1) != noxCopyString(vm, text, NOX_SHORT_STRING + 1));

    // Long strings are objects of their own, equal by content.
    ObjString *long1 = str(vm, LONG_TEXT);
    ObjString *long2 = str(vm, LONG_TEXT);
    ObjString *long3 = str(vm, LONG_TEXT "!");
    CHECK(long1 != long2);
    CHECK(noxStringsEqual(long1, long2) && noxValuesEqual(OBJ_VAL(long1), OBJ_VAL(long2)));
    CHECK(!noxStringsEqual(long1, long3) && !noxValuesEqual(OBJ_VAL(long1), OBJ_VAL(long3)));
    CHECK(noxStringHash(long1) == noxStringHash(long2));
    CHECK(!noxStringsEqual(a, long1));

    // Strings with a zero byte in them.
    ObjString *zero1 = noxCopyString(vm, "a\0b", 3);
    ObjString *zero2 = noxCopyString(vm, "a\0c", 3);
    CHECK(zero1->length == 3 && zero1 != zero2 && zero1 != str(vm, "a"));
    CHECK(noxCopyString(vm, "a\0b", 3) == zero1);

    // Order: by bytes, a prefix first.
    CHECK(noxCompareStrings(str(vm, "a"), str(vm, "b")) < 0);
    CHECK(noxCompareStrings(str(vm, "b"), str(vm, "a")) > 0);
    CHECK(noxCompareStrings(str(vm, "a"), str(vm, "a")) == 0);
    CHECK(noxCompareStrings(str(vm, "a"), str(vm, "ab")) < 0);
    CHECK(noxCompareStrings(str(vm, ""), str(vm, "a")) < 0);
    CHECK(noxCompareStrings(str(vm, "Z"), str(vm, "a")) < 0);
    CHECK(noxCompareStrings(str(vm, "\xc3\xa9"), str(vm, "z")) > 0);
    CHECK(noxCompareStrings(long1, long2) == 0 && noxCompareStrings(long1, long3) < 0);

    // A name that starts with an underscore is private.
    CHECK(str(vm, "_a")->isPrivate && str(vm, "_")->isPrivate);
    CHECK(!str(vm, "a_")->isPrivate && !str(vm, "")->isPrivate);

    nox_free(vm);
}

// Whether [set] finds exactly [string] by its bytes.
static bool setHas(StringSet *set, ObjString *string) {
    return noxStringSetFind(set, string->chars, string->length, noxStringHash(string)) == string;
}

// The strings the set under test is filled from.
static ObjString *setKeys[1000];

// What must hold after any call: a power of two entries, at least one of
// them empty (a search ends there), and the counts true. An entry that is
// not one of the strings is the mark a removed string leaves.
static bool setSound(StringSet *set) {
    int live = 0;
    int tombstones = 0;
    int empty = 0;
    for (int i = 0; i < set->capacity; i++) {
        if (set->entries[i] == NULL) {
            empty++;
            continue;
        }
        bool isKey = false;
        for (int k = 0; k < 1000 && !isKey; k++) {
            isKey = set->entries[i] == setKeys[k];
        }
        if (isKey) {
            live++;
        } else {
            tombstones++;
        }
    }
    return (set->capacity == 0 || (isPowerOfTwo(set->capacity) && empty > 0)) && live == set->count &&
           tombstones == set->tombstones;
}

static void testStringSet(void) {
    NoxVM *vm = openQuietVM();
    ObjString **keys = setKeys;
    for (int i = 0; i < 1000; i++) {
        keys[i] = numbered(vm, "name", i);
    }
    ObjString *missing = str(vm, "name1000");
    size_t before = vm->bytesAllocated;
    StringSet set;
    noxInitStringSet(&set);

    // Empty.
    CHECK(set.count == 0 && set.capacity == 0 && setSound(&set));
    CHECK(!setHas(&set, keys[0]));
    noxStringSetRemove(&set, keys[0]);
    CHECK(set.count == 0 && set.tombstones == 0);

    // Many strings: each found by its bytes, through every growth.
    bool sound = true;
    for (int i = 0; i < 1000; i++) {
        noxStringSetAdd(vm, &set, keys[i]);
        sound = set.count == i + 1 && setHas(&set, keys[i / 2]) && set.count <= set.capacity * TABLE_MAX_LOAD && sound;
    }
    CHECK(sound);
    CHECK(set.tombstones == 0 && setSound(&set));
    sound = true;
    for (int i = 0; i < 1000; i++) {
        sound = setHas(&set, keys[i]) && sound;
    }
    CHECK(sound);
    CHECK(!setHas(&set, missing));
    // The bytes decide, not the object asked with, and not a part of them.
    CHECK(noxStringSetFind(&set, "name7", 5, noxHashChars("name7", 5)) == keys[7]);
    CHECK(noxStringSetFind(&set, "name77", 5, noxHashChars("name7", 5)) == keys[7]);
    CHECK(noxStringSetFind(&set, "name7", 4, noxHashChars("name", 4)) == NULL);
    CHECK(vm->bytesAllocated == before + (size_t)set.capacity * sizeof(ObjString *));

    // Removing leaves the others findable (the mark a removed string
    // leaves must not end a search), once: again, or a string that is not
    // there, changes nothing.
    int capacity = set.capacity;
    for (int i = 0; i < 1000; i += 2) {
        noxStringSetRemove(&set, keys[i]);
    }
    CHECK(set.count == 500 && set.tombstones == 500 && set.capacity == capacity && setSound(&set));
    noxStringSetRemove(&set, keys[0]);
    noxStringSetRemove(&set, missing);
    CHECK(set.count == 500 && set.tombstones == 500);
    sound = true;
    for (int i = 0; i < 1000; i++) {
        sound = setHas(&set, keys[i]) == (i % 2 == 1) && sound;
    }
    CHECK(sound);

    // A string that comes back is found again, and the set has not grown
    // for it.
    for (int i = 0; i < 1000; i += 2) {
        noxStringSetAdd(vm, &set, keys[i]);
    }
    CHECK(set.count == 1000 && set.capacity <= capacity && setSound(&set));
    sound = true;
    for (int i = 0; i < 1000; i++) {
        sound = setHas(&set, keys[i]) && sound;
    }
    CHECK(sound);

    // Nearly all of them gone. Strings that pass through after that, the
    // same few again and again, never fill the set up, so it would keep
    // its size for good; asked to, it becomes small, with the strings left
    // still in it.
    for (int i = 10; i < 1000; i++) {
        noxStringSetRemove(&set, keys[i]);
    }
    CHECK(set.count == 10 && set.capacity == capacity && setSound(&set));
    for (int i = 0; i < 100000; i++) {
        noxStringSetAdd(vm, &set, keys[500 + i % 500]);
        noxStringSetRemove(&set, keys[500 + i % 500]);
    }
    CHECK(set.capacity == capacity && set.count == 10 && setSound(&set));
    noxStringSetShrink(vm, &set);
    CHECK(set.capacity == 64 && set.tombstones == 0);
    // Not smaller than that, and a set that is not nearly empty is left
    // alone.
    noxStringSetShrink(vm, &set);
    CHECK(set.capacity == 64);
    CHECK(set.count == 10 && setSound(&set));
    sound = true;
    for (int i = 0; i < 1000; i++) {
        sound = setHas(&set, keys[i]) == (i < 10) && sound;
    }
    CHECK(sound);
    CHECK(vm->bytesAllocated == before + (size_t)set.capacity * sizeof(ObjString *));

    // Strings that come and go for a long time: the set stays small, sound
    // and right about which are in it.
    sound = true;
    int largest = 0;
    for (int i = 0; i < 100000; i++) {
        ObjString *key = keys[10 + i % 990];
        noxStringSetAdd(vm, &set, key);
        sound = setHas(&set, key) && sound;
        noxStringSetRemove(&set, key);
        sound = !setHas(&set, key) && set.count + set.tombstones < set.capacity && sound;
        if (set.capacity > largest) {
            largest = set.capacity;
        }
        if (i % 997 == 0) {
            sound = setSound(&set) && setHas(&set, keys[i % 10]) && sound;
        }
    }
    CHECK(sound);
    CHECK(largest <= 256 && set.count == 10);

    // Growing again after shrinking.
    for (int i = 10; i < 1000; i++) {
        noxStringSetAdd(vm, &set, keys[i]);
    }
    CHECK(set.count == 1000 && setSound(&set));
    sound = true;
    for (int i = 0; i < 1000; i++) {
        sound = setHas(&set, keys[i]) && sound;
    }
    CHECK(sound);

    // Emptied to the last string and filled again from nothing.
    for (int i = 0; i < 1000; i++) {
        noxStringSetRemove(&set, keys[i]);
    }
    CHECK(set.count == 0 && !setHas(&set, keys[0]) && setSound(&set));
    noxStringSetAdd(vm, &set, keys[0]);
    CHECK(set.count == 1 && setHas(&set, keys[0]) && !setHas(&set, keys[1]) && setSound(&set));

    noxFreeStringSet(vm, &set);
    CHECK(set.count == 0 && set.tombstones == 0 && set.capacity == 0 && set.entries == NULL);
    CHECK(vm->bytesAllocated == before);

    nox_free(vm);
}

static void testTable(void) {
    NoxVM *vm = openQuietVM();
    size_t before = vm->bytesAllocated;
    Table table;
    Value value = NIL_VAL;
    noxInitTable(&table);

    // Empty.
    ObjString *a = str(vm, "a");
    size_t strings = vm->bytesAllocated - before;
    CHECK(table.count == 0 && table.capacity == 0);
    CHECK(!noxTableGet(&table, a, &value));
    CHECK(!noxTableDel(&table, a));

    // Set says whether the key is new; setting again replaces the value.
    CHECK(noxTableSet(vm, &table, a, NUMBER_VAL(1)));
    CHECK(noxTableGet(&table, a, &value) && AS_NUMBER(value) == 1);
    CHECK(!noxTableSet(vm, &table, a, NUMBER_VAL(2)));
    CHECK(noxTableGet(&table, a, &value) && AS_NUMBER(value) == 2);
    CHECK(table.count == 1);
    // A nil value is a value: the key is there.
    CHECK(!noxTableSet(vm, &table, a, NIL_VAL));
    CHECK(noxTableGet(&table, a, &value) && IS_NIL(value));
    CHECK(noxTableDel(&table, a) && !noxTableDel(&table, a));
    CHECK(!noxTableGet(&table, a, &value));
    noxFreeTable(vm, &table);
    CHECK(vm->bytesAllocated == before + strings);

    // Many keys: all found, through every growth.
    ObjString *keys[1000];
    for (int i = 0; i < 1000; i++) {
        keys[i] = numbered(vm, "key", i);
    }
    ObjString *missing = str(vm, "key1000");
    strings = vm->bytesAllocated - before;
    bool sound = true;
    for (int i = 0; i < 1000; i++) {
        sound = noxTableSet(vm, &table, keys[i], NUMBER_VAL(i)) && sound;
        sound = isPowerOfTwo(table.capacity) && table.count <= table.capacity * TABLE_MAX_LOAD && sound;
        // What went in before is still there.
        sound = noxTableGet(&table, keys[i / 2], &value) && AS_NUMBER(value) == i / 2 && sound;
    }
    CHECK(sound);
    CHECK(table.count == 1000);
    sound = true;
    for (int i = 0; i < 1000; i++) {
        sound = noxTableGet(&table, keys[i], &value) && AS_NUMBER(value) == i && sound;
    }
    CHECK(sound);
    CHECK(!noxTableGet(&table, missing, &value));

    // Deleting leaves the others findable (a deleted slot must not end a
    // search), and its slot is used again.
    int capacity = table.capacity;
    sound = true;
    for (int i = 0; i < 1000; i += 2) {
        sound = noxTableDel(&table, keys[i]) && sound;
    }
    for (int i = 0; i < 1000; i++) {
        bool found = noxTableGet(&table, keys[i], &value);
        sound = found == (i % 2 == 1) && (!found || AS_NUMBER(value) == i) && sound;
    }
    CHECK(sound);
    int count = table.count;
    sound = true;
    for (int i = 0; i < 1000; i += 2) {
        sound = noxTableSet(vm, &table, keys[i], NUMBER_VAL(-i)) && sound;
    }
    CHECK(sound);
    CHECK(table.count == count && table.capacity == capacity);
    sound = true;
    for (int i = 0; i < 1000; i++) {
        sound = noxTableGet(&table, keys[i], &value) && AS_NUMBER(value) == (i % 2 == 1 ? i : -i) && sound;
    }
    CHECK(sound);
    noxFreeTable(vm, &table);
    CHECK(table.count == 0 && table.capacity == 0 && table.fields == NULL);
    CHECK(vm->bytesAllocated == before + strings);

    // A table whose keys come and go does not grow for the ones gone.
    for (int round = 0; round < 20; round++) {
        for (int i = 0; i < 1000; i++) {
            noxTableSet(vm, &table, keys[i], NUMBER_VAL(i));
            noxTableDel(&table, keys[i]);
        }
    }
    CHECK(table.capacity <= 16);
    CHECK(!noxTableGet(&table, keys[0], &value));
    noxFreeTable(vm, &table);

    nox_free(vm);
}

// The keys of [map] in order, as numbers, into [keys]; how many.
static int mapKeys(ObjMap *map, double *keys, int max) {
    int position = 0;
    int count = 0;
    Value key;
    Value value;
    while (count < max && noxMapNext(map, &position, &key, &value)) {
        keys[count++] = IS_NUMBER(key) ? AS_NUMBER(key) : -1;
    }
    return count;
}

static void testMap(void) {
    NoxVM *vm = openQuietVM();
    ObjMap *map = noxNewMap(vm);
    Value value = NIL_VAL;
    double keys[16];

    // Empty.
    CHECK(map->live == 0 && map->entryCount == 0 && map->parent == NULL);
    CHECK(!noxMapGet(map, NUMBER_VAL(1), &value));
    CHECK(!noxMapDelete(map, NUMBER_VAL(1)));
    CHECK(noxMapFindPosition(map, NUMBER_VAL(1)) == -1);
    CHECK(mapKeys(map, keys, 16) == 0);

    // What can be a key.
    CHECK(!noxIsValidMapKey(NIL_VAL) && !noxIsValidMapKey(NUMBER_VAL(notANumber())));
    CHECK(noxIsValidMapKey(NUMBER_VAL(0)) && noxIsValidMapKey(BOOL_VAL(false)) && noxIsValidMapKey(OBJ_VAL(map)));
    CHECK(noxIsValidMapKey(NUMBER_VAL(infinity())) && noxIsValidMapKey(OBJ_VAL(str(vm, ""))));

    // Keys of every kind, each its own; equal values are one key. Checked
    // on a small map (searched in order) and on one grown past that (an
    // index), which hash the keys.
    ObjList *list1 = noxNewList(vm);
    ObjList *list2 = noxNewList(vm);
    for (int pass = 0; pass < 2; pass++) {
        map = noxNewMap(vm);
        if (pass == 1) {
            for (int i = 100; i < 200; i++) {
                noxMapSet(vm, map, NUMBER_VAL(i), NUMBER_VAL(i));
            }
            CHECK(map->index != NULL);
        } else {
            CHECK(map->index == NULL && map->entries == map->inlineEntries);
        }
        int base = map->live;

        noxMapSet(vm, map, NUMBER_VAL(1), NUMBER_VAL(10));
        noxMapSet(vm, map, BOOL_VAL(true), NUMBER_VAL(20));
        noxMapSet(vm, map, OBJ_VAL(str(vm, "1")), NUMBER_VAL(30));
        noxMapSet(vm, map, BOOL_VAL(false), NUMBER_VAL(40));
        noxMapSet(vm, map, NUMBER_VAL(0), NUMBER_VAL(50));
        noxMapSet(vm, map, OBJ_VAL(list1), NUMBER_VAL(60));
        noxMapSet(vm, map, OBJ_VAL(list2), NUMBER_VAL(70));
        noxMapSet(vm, map, OBJ_VAL(str(vm, LONG_TEXT)), NUMBER_VAL(80));
        noxMapSet(vm, map, OBJ_VAL(str(vm, "")), NUMBER_VAL(90));
        CHECK(map->live == base + 9);
        CHECK(noxMapGet(map, NUMBER_VAL(1.0), &value) && AS_NUMBER(value) == 10);
        CHECK(noxMapGet(map, BOOL_VAL(true), &value) && AS_NUMBER(value) == 20);
        CHECK(noxMapGet(map, OBJ_VAL(str(vm, "1")), &value) && AS_NUMBER(value) == 30);
        CHECK(noxMapGet(map, BOOL_VAL(false), &value) && AS_NUMBER(value) == 40);
        CHECK(noxMapGet(map, NUMBER_VAL(-0.0), &value) && AS_NUMBER(value) == 50);
        CHECK(noxMapGet(map, OBJ_VAL(list1), &value) && AS_NUMBER(value) == 60);
        CHECK(noxMapGet(map, OBJ_VAL(list2), &value) && AS_NUMBER(value) == 70);
        // Another long string with the same content finds it.
        CHECK(noxMapGet(map, OBJ_VAL(str(vm, LONG_TEXT)), &value) && AS_NUMBER(value) == 80);
        CHECK(noxMapGet(map, OBJ_VAL(str(vm, "")), &value) && AS_NUMBER(value) == 90);
        CHECK(!noxMapGet(map, OBJ_VAL(noxNewList(vm)), &value));
        CHECK(!noxMapGet(map, OBJ_VAL(str(vm, LONG_TEXT "!")), &value));
        CHECK(!noxMapGet(map, NUMBER_VAL(2), &value));
        CHECK(!noxMapGet(map, NIL_VAL, &value));
        CHECK(!noxMapGet(map, NUMBER_VAL(notANumber()), &value));

        // Setting an equal key replaces; -0 lands on 0.
        noxMapSet(vm, map, NUMBER_VAL(-0.0), NUMBER_VAL(51));
        noxMapSet(vm, map, OBJ_VAL(str(vm, LONG_TEXT)), NUMBER_VAL(81));
        CHECK(map->live == base + 9);
        CHECK(noxMapGet(map, NUMBER_VAL(0), &value) && AS_NUMBER(value) == 51);
        CHECK(noxMapGet(map, OBJ_VAL(str(vm, LONG_TEXT)), &value) && AS_NUMBER(value) == 81);

        // Setting nil removes the key; so does delete, once.
        noxMapSet(vm, map, BOOL_VAL(true), NIL_VAL);
        CHECK(map->live == base + 8 && !noxMapGet(map, BOOL_VAL(true), &value));
        CHECK(noxMapDelete(map, OBJ_VAL(list1)) && !noxMapDelete(map, OBJ_VAL(list1)));
        CHECK(map->live == base + 7 && !noxMapGet(map, OBJ_VAL(list1), &value));
        CHECK(noxMapGet(map, OBJ_VAL(list2), &value) && AS_NUMBER(value) == 70);
        CHECK(!noxMapDelete(map, NIL_VAL));
    }

    // Order is the order of insertion. A replaced key stays where it is; a
    // removed one that comes back goes to the end.
    map = noxNewMap(vm);
    for (int i = 1; i <= 6; i++) {
        noxMapSet(vm, map, NUMBER_VAL(i), NUMBER_VAL(i));
    }
    noxMapSet(vm, map, NUMBER_VAL(2), NUMBER_VAL(22));
    noxMapDelete(map, NUMBER_VAL(4));
    noxMapSet(vm, map, NUMBER_VAL(1), NIL_VAL);
    noxMapSet(vm, map, NUMBER_VAL(4), NUMBER_VAL(44));
    CHECK(mapKeys(map, keys, 16) == 5);
    CHECK(keys[0] == 2 && keys[1] == 3 && keys[2] == 5 && keys[3] == 6 && keys[4] == 4);
    CHECK(map->live == 5);
    int position = noxMapFindPosition(map, NUMBER_VAL(3));
    CHECK(position >= 0 && AS_NUMBER(map->entries[position].value) == 3);
    CHECK(noxMapFindPosition(map, NUMBER_VAL(1)) == -1);

    // Replace is for keys the map has, and can store nil; add stores nil
    // under a new key. Both keep the key.
    CHECK(noxMapReplace(vm, map, NUMBER_VAL(3), NIL_VAL));
    CHECK(noxMapGet(map, NUMBER_VAL(3), &value) && IS_NIL(value) && map->live == 5);
    CHECK(!noxMapReplace(vm, map, NUMBER_VAL(9), NUMBER_VAL(9)) && map->live == 5);
    noxMapAdd(vm, map, NUMBER_VAL(9), NIL_VAL);
    CHECK(noxMapGet(map, NUMBER_VAL(9), &value) && IS_NIL(value) && map->live == 6);

    // Many keys: all found through every growth, in order, and after half
    // of them are deleted.
    map = noxNewMap(vm);
    bool sound = true;
    for (int i = 0; i < 2000; i++) {
        noxMapSet(vm, map, i % 2 == 0 ? NUMBER_VAL(i) : OBJ_VAL(numbered(vm, "key", i)), NUMBER_VAL(i));
        sound = map->live == i + 1 && (map->index == NULL || isPowerOfTwo(map->indexCapacity)) && sound;
        sound = noxMapGet(map, NUMBER_VAL(i / 4 * 2), &value) && AS_NUMBER(value) == i / 4 * 2 && sound;
    }
    CHECK(sound);
    sound = true;
    for (int i = 0; i < 2000; i++) {
        Value key = i % 2 == 0 ? NUMBER_VAL(i) : OBJ_VAL(numbered(vm, "key", i));
        sound = noxMapGet(map, key, &value) && AS_NUMBER(value) == i && sound;
        if (i % 3 == 0) {
            sound = noxMapDelete(map, key) && !noxMapGet(map, key, &value) && sound;
        }
    }
    CHECK(sound);
    sound = true;
    position = 0;
    int expected = 0;
    int seen = 0;
    Value key;
    while (noxMapNext(map, &position, &key, &value)) {
        while (expected % 3 == 0) {
            expected++;
        }
        sound = AS_NUMBER(value) == expected && (IS_NUMBER(key) || IS_STRING(key)) && sound;
        expected++;
        seen++;
    }
    CHECK(sound);
    CHECK(seen == map->live && seen == 2000 - 667);

    // Clear empties it and gives the memory back.
    size_t before = vm->bytesAllocated;
    noxMapClear(vm, map);
    CHECK(map->live == 0 && map->entryCount == 0 && map->index == NULL);
    CHECK(vm->bytesAllocated < before);
    CHECK(!noxMapGet(map, NUMBER_VAL(2), &value) && mapKeys(map, keys, 16) == 0);
    noxMapSet(vm, map, NUMBER_VAL(2), NUMBER_VAL(2));
    CHECK(noxMapGet(map, NUMBER_VAL(2), &value) && map->live == 1);

    // A map whose keys come and go does not grow for the ones gone.
    map = noxNewMap(vm);
    for (int i = 0; i < 20000; i++) {
        noxMapSet(vm, map, NUMBER_VAL(i), NUMBER_VAL(i));
        if (i >= 10) {
            noxMapDelete(map, NUMBER_VAL(i - 10));
        }
    }
    CHECK(map->live == 10);
    CHECK(map->entryCapacity <= 64 && map->indexCapacity <= 64);
    CHECK(mapKeys(map, keys, 16) == 10 && keys[0] == 19990 && keys[9] == 19999);

    // Copying the entries of a map keeps their order and their nil values.
    ObjMap *from = noxNewMap(vm);
    for (int i = 0; i < 20; i++) {
        noxMapAdd(vm, from, NUMBER_VAL(i), i % 2 == 0 ? NIL_VAL : NUMBER_VAL(i));
    }
    ObjMap *to = noxNewMap(vm);
    noxMapCopyEntries(vm, to, from);
    CHECK(to->live == 20 && mapKeys(to, keys, 16) == 16 && keys[0] == 0 && keys[15] == 15);
    CHECK(noxMapGet(to, NUMBER_VAL(4), &value) && IS_NIL(value));
    CHECK(noxMapGet(to, NUMBER_VAL(19), &value) && AS_NUMBER(value) == 19);
    noxMapSet(vm, to, NUMBER_VAL(19), NUMBER_VAL(0));
    CHECK(noxMapGet(from, NUMBER_VAL(19), &value) && AS_NUMBER(value) == 19);

    // Parents: a lookup goes on to them, a get does not; the nearest wins.
    ObjMap *child = noxNewMap(vm);
    ObjMap *parent = noxNewMap(vm);
    ObjMap *grandparent = noxNewMap(vm);
    noxMapSet(vm, grandparent, NUMBER_VAL(1), NUMBER_VAL(100));
    noxMapSet(vm, grandparent, NUMBER_VAL(2), NUMBER_VAL(200));
    noxMapSet(vm, parent, NUMBER_VAL(2), NUMBER_VAL(20));
    CHECK(noxMapSetParent(vm, child, parent) && noxMapSetParent(vm, parent, grandparent));
    CHECK(child->parent == parent && parent->parent == grandparent);
    CHECK(noxMapLookup(child, NUMBER_VAL(1), &value) && AS_NUMBER(value) == 100);
    CHECK(noxMapLookup(child, NUMBER_VAL(2), &value) && AS_NUMBER(value) == 20);
    CHECK(!noxMapLookup(child, NUMBER_VAL(3), &value));
    CHECK(!noxMapGet(child, NUMBER_VAL(1), &value));
    noxMapSet(vm, child, NUMBER_VAL(2), NUMBER_VAL(2));
    CHECK(noxMapLookup(child, NUMBER_VAL(2), &value) && AS_NUMBER(value) == 2);
    CHECK(noxMapGet(parent, NUMBER_VAL(2), &value) && AS_NUMBER(value) == 20);

    // No cycles, however long; a refused parent changes nothing.
    CHECK(!noxMapSetParent(vm, child, child) && child->parent == parent);
    CHECK(!noxMapSetParent(vm, parent, child) && parent->parent == grandparent);
    CHECK(!noxMapSetParent(vm, grandparent, child) && grandparent->parent == NULL);
    CHECK(noxMapSetParent(vm, child, NULL) && child->parent == NULL);
    CHECK(!noxMapLookup(child, NUMBER_VAL(1), &value));
    CHECK(noxMapSetParent(vm, grandparent, child));

    // A map can get a parent whose chain, with the map itself, is
    // NOX_MAX_PARENTS long and no longer.
    ObjMap *chain[NOX_MAX_PARENTS + 1];
    sound = true;
    for (int i = 0; i <= NOX_MAX_PARENTS; i++) {
        chain[i] = noxNewMap(vm);
    }
    noxMapSet(vm, chain[1], NUMBER_VAL(1), NUMBER_VAL(1));
    for (int i = 2; i <= NOX_MAX_PARENTS; i++) {
        sound = noxMapSetParent(vm, chain[i], chain[i - 1]) && sound;
    }
    CHECK(sound);
    CHECK(noxMapLookup(chain[NOX_MAX_PARENTS], NUMBER_VAL(1), &value) && AS_NUMBER(value) == 1);
    CHECK(!noxMapSetParent(vm, chain[0], chain[NOX_MAX_PARENTS]) && chain[0]->parent == NULL);
    CHECK(noxMapSetParent(vm, chain[0], chain[NOX_MAX_PARENTS - 1]));

    // The same built from the other end, a new map on top each time, and
    // from the middle: two chains that are each short enough do not join
    // into one that is too long.
    sound = true;
    for (int i = 0; i <= NOX_MAX_PARENTS; i++) {
        chain[i] = noxNewMap(vm);
    }
    for (int i = 1; i < NOX_MAX_PARENTS; i++) {
        sound = noxMapSetParent(vm, chain[i - 1], chain[i]) && sound;
    }
    CHECK(sound);
    CHECK(!noxMapSetParent(vm, chain[NOX_MAX_PARENTS - 1], chain[NOX_MAX_PARENTS]));
    CHECK(chain[NOX_MAX_PARENTS - 1]->parent == NULL);
    ObjMap *upper[40];
    ObjMap *lower[40];
    sound = true;
    for (int i = 0; i < 40; i++) {
        upper[i] = noxNewMap(vm);
        lower[i] = noxNewMap(vm);
        if (i > 0) {
            sound = noxMapSetParent(vm, upper[i - 1], upper[i]) && noxMapSetParent(vm, lower[i - 1], lower[i]) && sound;
        }
    }
    CHECK(sound);
    CHECK(!noxMapSetParent(vm, lower[39], upper[0]) && lower[39]->parent == NULL);
    CHECK(!noxMapSetParent(vm, lower[39], upper[15]) && lower[39]->parent == NULL);
    CHECK(noxMapSetParent(vm, lower[39], upper[16]) && lower[39]->parent == upper[16]);
    // A short chain goes under any map of a long one that it fits under.
    CHECK(noxMapSetParent(vm, noxNewMap(vm), upper[0]));

    nox_free(vm);
}

/* The collector: what it frees and what it must not. */

static int countObjects(NoxVM *vm) {
    int count = 0;
    for (Obj *object = vm->objects; object != NULL; object = object->next) {
        count++;
    }
    return count;
}

// Whether [object] is still one of the VM's: looked for by address, so it
// can be asked about an object that was freed.
static bool isAlive(NoxVM *vm, void *object) {
    for (Obj *each = vm->objects; each != NULL; each = each->next) {
        if ((void *)each == object) {
            return true;
        }
    }
    return false;
}

static void push(NoxVM *vm, Value value) {
    *vm->exec.stackTop++ = value;
}

static int finalized = 0;

static void countFinalizer(void *data) {
    finalized++;
}

// The bytes in use, without the set of interned strings: that one keeps
// the size it grew to until a later string makes it rehash.
static size_t heapBytes(NoxVM *vm) {
    return vm->bytesAllocated - (size_t)vm->strings.capacity * sizeof(ObjString *);
}

static void testCollector(void) {
    NoxVM *vm = openQuietVM();
    Value value = NIL_VAL;

    // A collection from rest ends at rest, and one right after it finds
    // nothing more to free.
    noxCollectGarbage(vm);
    CHECK(vm->gcState == GC_PAUSE && vm->grayCount == 0);
    int objects = countObjects(vm);
    size_t bytes = heapBytes(vm);
    noxCollectGarbage(vm);
    CHECK(countObjects(vm) == objects && heapBytes(vm) == bytes);

    // What nothing refers to is freed, and its memory given back: objects
    // of every kind, long strings, and maps that refer to each other.
    for (int i = 0; i < 100; i++) {
        ObjMap *a = noxNewMap(vm);
        ObjMap *b = noxNewMap(vm);
        ObjList *list = noxNewList(vm);
        for (int j = 0; j < 20; j++) {
            noxMapSet(vm, a, NUMBER_VAL(j), OBJ_VAL(b));
            noxMapSet(vm, b, OBJ_VAL(numbered(vm, "garbage", i * 100 + j)), OBJ_VAL(a));
            noxWriteValueArray(vm, &list->items, OBJ_VAL(str(vm, LONG_TEXT)));
        }
        noxNewRange(vm, 0, 1, 1);
        noxNewClosure(vm, noxNewFunction(vm, str(vm, "f")));
    }
    CHECK(countObjects(vm) > objects + 2000 && heapBytes(vm) > bytes);
    noxCollectGarbage(vm);
    CHECK(countObjects(vm) == objects);
    CHECK(heapBytes(vm) == bytes);

    // The table of interned strings does not keep a string alive, and does
    // not keep a freed one either.
    ObjString *gone = str(vm, "a string nothing uses");
    CHECK(noxStringSetFind(&vm->strings, gone->chars, gone->length, noxStringHash(gone)) == gone);
    noxCollectGarbage(vm);
    CHECK(!isAlive(vm, gone));
    CHECK(noxStringSetFind(&vm->strings, "a string nothing uses", 21, noxHashChars("a string nothing uses", 21)) == NULL);
    CHECK(countObjects(vm) == objects && heapBytes(vm) == bytes);

    // The set grows for a burst of strings, and is small again once they
    // are gone.
    int small = vm->strings.capacity;
    for (int i = 0; i < 20000; i++) {
        numbered(vm, "burst", i);
    }
    CHECK(vm->strings.capacity >= 20000);
    noxCollectGarbage(vm);
    // By the collection itself: no later string has to come for it.
    CHECK(vm->strings.capacity <= small && vm->strings.tombstones == 0);
    CHECK(noxStringSetFind(&vm->strings, "burst7", 6, noxHashChars("burst7", 6)) == NULL);
    CHECK(str(vm, "made after the set shrank") == str(vm, "made after the set shrank"));
    for (int round = 0; round < 40; round++) {
        for (int i = 0; i < 1000; i++) {
            numbered(vm, "later", round * 1000 + i);
        }
        noxCollectGarbage(vm);
    }
    CHECK(vm->strings.capacity <= 4096);
    CHECK(vm->strings.count + vm->strings.tombstones < vm->strings.capacity);
    CHECK(countObjects(vm) == objects && heapBytes(vm) == bytes);

    // What the stack refers to stays, with everything it refers to in
    // turn: through a list, a map (key and value), a parent, a closure.
    ObjList *list = noxNewList(vm);
    push(vm, OBJ_VAL(list));
    ObjMap *map = noxNewMap(vm);
    noxWriteValueArray(vm, &list->items, OBJ_VAL(map));
    ObjString *key = str(vm, "a key only the map has");
    ObjString *held = str(vm, LONG_TEXT " and held");
    noxMapSet(vm, map, OBJ_VAL(key), OBJ_VAL(held));
    ObjMap *parent = noxNewMap(vm);
    noxMapSetParent(vm, map, parent);
    ObjString *inherited = str(vm, "inherited");
    noxMapSet(vm, parent, NUMBER_VAL(1), OBJ_VAL(inherited));
    ObjFunction *function = noxNewFunction(vm, str(vm, "kept"));
    ObjClosure *closure = noxNewClosure(vm, function);
    noxWriteValueArray(vm, &list->items, OBJ_VAL(closure));
    noxAddConstant(vm, &function->chunk, OBJ_VAL(str(vm, "a constant of the function")));
    ObjString *loose = str(vm, "nothing refers to this one");

    noxCollectGarbage(vm);
    noxCollectGarbage(vm);
    CHECK(isAlive(vm, list) && isAlive(vm, map) && isAlive(vm, key) && isAlive(vm, held));
    CHECK(isAlive(vm, parent) && isAlive(vm, inherited) && isAlive(vm, closure) && isAlive(vm, function));
    CHECK(isAlive(vm, function->identifier) && isAlive(vm, AS_OBJ(function->chunk.constants.values[0])));
    CHECK(!isAlive(vm, loose));
    CHECK(list->items.count == 2 && AS_MAP(list->items.values[0]) == map);
    CHECK(noxMapGet(map, OBJ_VAL(str(vm, "a key only the map has")), &value) && AS_STRING(value) == held);
    CHECK(memcmp(held->chars, LONG_TEXT " and held", (size_t)held->length) == 0);
    CHECK(noxMapLookup(map, NUMBER_VAL(1), &value) && AS_STRING(value) == inherited);
    CHECK(str(vm, "inherited") == inherited);
    CHECK(strcmp(function->identifier->chars, "kept") == 0);

    // Once the stack lets go, all of it is freed.
    vm->exec.stackTop--;
    noxCollectGarbage(vm);
    CHECK(!isAlive(vm, list) && !isAlive(vm, map) && !isAlive(vm, held) && !isAlive(vm, closure));
    CHECK(countObjects(vm) == objects && heapBytes(vm) == bytes);

    // A global keeps its value until it gets another.
    nox_new_list(vm);
    void *global = AS_OBJ(vm->exec.stackTop[-1]);
    nox_set_global(vm, "kept");
    noxCollectGarbage(vm);
    CHECK(isAlive(vm, global));
    nox_push_nil(vm);
    nox_set_global(vm, "kept");
    noxCollectGarbage(vm);
    CHECK(!isAlive(vm, global));
    objects = countObjects(vm);  // The name of the global stays.
    bytes = heapBytes(vm);

    // A userdata's finalizer runs once, when it is freed.
    finalized = 0;
    nox_new_userdata(vm, 16, "unit", countFinalizer);
    noxCollectGarbage(vm);
    CHECK(finalized == 0);
    nox_pop(vm, 1);
    noxCollectGarbage(vm);
    CHECK(finalized == 1);
    noxCollectGarbage(vm);
    CHECK(finalized == 1);

    // Collecting a step at a time. The list is on the stack; once the
    // collector has been through it (it is black), a new object stored in
    // it with the write barrier must survive the cycle, and one made in the
    // middle of the cycle that nothing refers to must not survive the next.
    list = noxNewList(vm);
    push(vm, OBJ_VAL(list));
    ObjList *filler = noxNewList(vm);
    push(vm, OBJ_VAL(filler));
    for (int i = 0; i < 5000; i++) {
        noxWriteValueArray(vm, &filler->items, OBJ_VAL(noxNewMap(vm)));
    }
    int steps = 0;
    while (list->obj.mark != GC_BLACK && steps < 100000) {
        noxCollectStep(vm, 1);
        steps++;
    }
    CHECK(vm->gcState == GC_MARK && list->obj.mark == GC_BLACK);
    ObjMap *late = noxNewMap(vm);
    noxWriteValueArray(vm, &list->items, OBJ_VAL(late));
    noxBarrier(vm, OBJ_VAL(late));
    ObjString *lateKey = str(vm, "stored after the map was marked");
    noxMapSet(vm, late, OBJ_VAL(lateKey), NUMBER_VAL(1));
    ObjMap *lateLoose = noxNewMap(vm);
    // Finish this cycle in steps.
    steps = 0;
    while (!noxCollectStep(vm, 64) && steps < 1000000) {
        steps++;
    }
    CHECK(vm->gcState == GC_PAUSE);
    CHECK(isAlive(vm, late) && isAlive(vm, lateKey) && isAlive(vm, list) && isAlive(vm, filler));
    CHECK(isAlive(vm, AS_OBJ(filler->items.values[4999])));
    CHECK(noxMapGet(late, OBJ_VAL(lateKey), &value) && AS_NUMBER(value) == 1);
    noxCollectGarbage(vm);
    CHECK(isAlive(vm, late) && isAlive(vm, lateKey) && !isAlive(vm, lateLoose));
    // Every object that is left has the colour new objects get.
    bool sound = true;
    for (Obj *object = vm->objects; object != NULL; object = object->next) {
        sound = object->mark == vm->gcWhite && sound;
    }
    CHECK(sound);
    vm->exec.stackTop -= 2;
    noxCollectGarbage(vm);
    CHECK(countObjects(vm) == objects && heapBytes(vm) == bytes);

    // A cycle that the program outruns still ends: objects made faster
    // than a step frees them.
    list = noxNewList(vm);
    push(vm, OBJ_VAL(list));
    for (int i = 0; i < 20000; i++) {
        noxNewMap(vm);
        noxCollectStep(vm, 16);
    }
    noxCollectGarbage(vm);
    CHECK(isAlive(vm, list));
    vm->exec.stackTop--;
    noxCollectGarbage(vm);
    CHECK(countObjects(vm) == objects && heapBytes(vm) == bytes);

    // The finalizers of what is left run when the VM is freed.
    finalized = 0;
    nox_new_userdata(vm, 16, "unit", countFinalizer);
    nox_new_userdata(vm, 16, "unit", countFinalizer);
    nox_free(vm);
    CHECK(finalized == 2);
}

/* The VM: the state a run leaves behind. */

// An allocator that counts what is out.
static long blocksOut = 0;

static void *countingReallocate(void *memory, size_t newSize, void *userData) {
    if (memory == NULL && newSize > 0) {
        blocksOut++;
    } else if (memory != NULL && newSize == 0) {
        blocksOut--;
    }
    if (newSize == 0) {
        free(memory);
        return NULL;
    }
    return realloc(memory, newSize);
}

static char written[1024];

static void captureWrite(NoxVM *vm, const char *text) {
    size_t used = strlen(written);
    snprintf(written + used, sizeof(written) - used, "%s", text);
}

// Whether the VM is as a finished run must leave it.
static bool atRest(NoxVM *vm) {
    return vm->exec.stackTop == vm->exec.stack + vm->exec.apiStart && vm->exec.frameCount == 0 && vm->exec.handlerCount == 0 &&
           vm->exec.upvalues == NULL && vm->fiber == NULL && vm->nativeDepth == 0 && vm->nativeCallCount == 0 &&
           vm->compiler == NULL;
}

/* The stack check of the compiled code (noxVerifyStack). */

// The offset of the [nth] instruction [op] in [function] (from 0), or -1.
static int findOp(ObjFunction *function, uint8_t op, int nth) {
    Chunk *chunk = &function->chunk;
    for (int offset = 0; offset < chunk->code.count; offset = noxNextInstruction(chunk, offset)) {
        if (chunk->code.values[offset] == op && nth-- == 0) {
            return offset;
        }
    }
    return -1;
}

static void testStackCheck(void) {
    static const char *source = "var a = 1; if a { a; } a(a, a);";
    char why[160];
    NoxVM *vm = openVM();
    CHECK(nox_load(vm, "check", source) == NOX_OK);
    ObjFunction *function = AS_CLOSURE(vm->exec.stackTop[-1])->function;
    Chunk *chunk = &function->chunk;
    CHECK(noxVerifyStack(function, why, sizeof(why)));

    // Too little room for what the code pushes.
    int maxSlots = function->maxSlots;
    function->maxSlots = 2;
    CHECK(!noxVerifyStack(function, why, sizeof(why)) && strstr(why, "room for 2") != NULL);
    function->maxSlots = maxSlots;

    // The branch leaves a value behind: the two paths meet with different
    // numbers of values.
    int pop = findOp(function, OP_POP, 0);
    CHECK(pop >= 0);
    chunk->code.values[pop] = OP_NIL;
    CHECK(!noxVerifyStack(function, why, sizeof(why)) && strstr(why, "reached with") != NULL);
    chunk->code.values[pop] = OP_POP;

    // A jump out of the code.
    int jump = findOp(function, OP_JUMP_IF_FALSE, 0);
    CHECK(jump >= 0);
    uint8_t high = chunk->code.values[jump + 1];
    chunk->code.values[jump + 1] = 0x7f;
    CHECK(!noxVerifyStack(function, why, sizeof(why)) && strstr(why, "outside the code") != NULL);
    chunk->code.values[jump + 1] = high;

    // A call of more arguments than there are values.
    int call = findOp(function, OP_CALL, 0);
    CHECK(call >= 0);
    chunk->code.values[call + 1] = 9;
    CHECK(!noxVerifyStack(function, why, sizeof(why)) && strstr(why, "too few") != NULL);
    chunk->code.values[call + 1] = 2;

    CHECK(noxVerifyStack(function, why, sizeof(why)));
    nox_free(vm);
}

static void testRuns(void) {
    // Scripts that end well, with an error of their own, with an error
    // nothing catches, and with a syntax error: what each leaves behind.
    static const struct {
        const char *source;
        NoxResult result;
        const char *output;
    } runs[] = {
        {"print(1 + 2);", NOX_OK, "3\n"},
        {"var a = [1, 2, 3]; var t = 0; for x in a { t += x; } print(t);", NOX_OK, "6\n"},
        {"fun f(n) { if n < 2 { return n; } return f(n - 1) + f(n - 2); } print(f(15));", NOX_OK, "610\n"},
        {"fun counter() { var c = 0; return fun() { c += 1; return c; }; } var n = counter(); n(); print(n());", NOX_OK,
         "2\n"},
        {"{ var a = 1; { var b = 2; var f = fun() { return a + b; }; print(f()); } }", NOX_OK, "3\n"},
        {"try { error(\"x\"); } else e { print(e.message); }", NOX_OK, "x\n"},
        {"try { try { nil(); } else e { error(e); } } else e { print(e.kind); }", NOX_OK, "type\n"},
        {"for i in range(3) { try { if i == 1 { continue; } if i == 2 { break; } } else e { } } print(\"done\");", NOX_OK,
         "done\n"},
        {"fun f() { try { return 1; } else e { } } f(); f(); print(f());", NOX_OK, "1\n"},
        {"fun g() { yield 1; yield 2; } var f = fiber(g); print(f(), f());", NOX_OK, "1 2\n"},
        {"fun g() { yield 1; } var f = fiber(g); f(); print(\"left waiting\");", NOX_OK, "left waiting\n"},
        {"class A { var x = 1; fun get(self) { return self.x; } } print(A()->get());", NOX_OK, "1\n"},
        {"var a = 1; var b = a + nil;", NOX_RUNTIME_ERROR, ""},
        {"fun f() { var x = [1]; fun g() { return x[5]; } return g(); } f();", NOX_RUNTIME_ERROR, ""},
        {"fun f() { return f(); } f();", NOX_RUNTIME_ERROR, ""},
        {"try { var c = fun() { nil(); }; { var held = 1; var k = fun() { return held; }; c(); } } else e { error(e); }",
         NOX_RUNTIME_ERROR, ""},
        {"fun g() { var a = 1; var k = fun() { return a; }; yield k; nil(); } var f = fiber(g); f(); f();",
         NOX_RUNTIME_ERROR, ""},
        {"[1, 2]->map(fun(x) { return x + nil; });", NOX_RUNTIME_ERROR, ""},
        {"var a = ;", NOX_SYNTAX_ERROR, ""},
        {"fun f() { fun g() { var; } }", NOX_SYNTAX_ERROR, ""},
        {"print(\"still running\");", NOX_OK, "still running\n"},
    };
    int count = (int)(sizeof(runs) / sizeof(runs[0]));

    blocksOut = 0;
    NoxConfig config;
    nox_init_config(&config);
    config.write = captureWrite;
    config.error = captureError;
    config.reallocate = countingReallocate;
    NoxVM *vm = nox_new(&config);
    nox_open_libs(vm);
    CHECK(atRest(vm) && blocksOut > 0);

    // One VM for all of them: a run must not spoil the next.
    for (int i = 0; i < count; i++) {
        written[0] = '\0';
        errors[0] = '\0';
        NoxResult result = nox_eval(vm, "unit", runs[i].source);
        checks++;
        if (result != runs[i].result || strcmp(written, runs[i].output) != 0 || !atRest(vm) ||
            (result == NOX_OK) != (errors[0] == '\0')) {
            failures++;
            fprintf(stderr, "%s:%d: run of `%s`: result %d, output \"%s\", errors \"%s\", %s\n", __FILE__, __LINE__,
                    runs[i].source, (int)result, written, errors, atRest(vm) ? "at rest" : "NOT at rest");
        }
    }

    // What the runs left can all be collected: twice the same heap.
    noxCollectGarbage(vm);
    int objects = countObjects(vm);
    size_t bytes = heapBytes(vm);
    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < count; i++) {
            // The declarations are new each time around.
            if (strstr(runs[i].source, "class A") == NULL) {
                nox_eval(vm, "unit", runs[i].source);
            }
        }
    }
    noxCollectGarbage(vm);
    CHECK(countObjects(vm) == objects);
    CHECK(heapBytes(vm) == bytes);

    // The same name is the same global, and its value is where the
    // compiler said.
    int slot = noxGlobalSlot(vm, str(vm, "counter"));
    CHECK(noxGlobalSlot(vm, str(vm, "counter")) == slot);
    CHECK(slot >= 0 && slot < vm->globalValues.count && IS_CLOSURE(vm->globalValues.values[slot]));
    CHECK(vm->globalInfo[slot].name == str(vm, "counter"));
    CHECK(noxGlobalSlot(vm, str(vm, "not declared yet")) != slot);
    CHECK(atRest(vm));

    // Every block the VM asked for it gives back.
    nox_free(vm);
    CHECK(blocksOut == 0);
}

/* What must hold for any bytecode, checked on every script given. */

static char *readFile(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    rewind(file);
    char *text = (char *)malloc((size_t)size + 1);
    size_t read = fread(text, 1, (size_t)size, file);
    text[read] = '\0';
    fclose(file);
    return text;
}

static int functionsChecked = 0;

// Fails the test of [path] once, saying what is wrong with [function].
#define SOUND(condition)                                                                            \
    do {                                                                                            \
        if (sound && !(condition)) {                                                                \
            sound = false;                                                                          \
            fprintf(stderr, "%s: function '%s': not true: %s\n", path,                              \
                    function->identifier != NULL ? function->identifier->chars : "", #condition);   \
        }                                                                                           \
    } while (0)

static bool checkFunction(NoxVM *vm, const char *path, ObjFunction *function) {
    Chunk *chunk = &function->chunk;
    int count = chunk->code.count;
    bool sound = true;
    functionsChecked++;

    // The listing takes some 60 characters an instruction at most.
    size_t size = (size_t)count * 96 + 256;
    char *listing = (char *)malloc(size);
    bool *starts = (bool *)calloc((size_t)count + 1, sizeof(bool));
    noxListChunk(vm, chunk, listing, size);

    SOUND(count > 0);
    // The runs of lines: pairs, in order, the first at the start of the code
    // and no two neighbours on the same line.
    SOUND(chunk->lines.count >= 2 && chunk->lines.count % 2 == 0 && chunk->lines.values[0] == 0);
    for (int i = 2; sound && i < chunk->lines.count; i += 2) {
        SOUND(chunk->lines.values[i] > chunk->lines.values[i - 2] && chunk->lines.values[i] < count);
        SOUND(chunk->lines.values[i + 1] != chunk->lines.values[i - 1]);
    }
    SOUND(strlen(listing) < size - 1);
    SOUND(strstr(listing, "Unknown opcode") == NULL);
    SOUND(function->arity >= 0 && function->maxSlots > function->arity);

    // First where the instructions start, and how the last one ends.
    const char *last = NULL;
    for (const char *line = listing; sound && *line != '\0'; line = strchr(line, '\n') + 1) {
        const char *end = strchr(line, '\n');
        const char *name = strstr(line, "OP_");
        if (name == NULL || name > end) {
            continue;
        }
        long offset = strtol(line, NULL, 10);
        SOUND(offset >= 0 && offset < count);
        if (sound) {
            starts[offset] = true;
            last = name;
        }
    }
    // The last one returns, or raises again the error a defer caught.
    SOUND(last != NULL && (strncmp(last, "OP_RETURN ", 10) == 0 || strncmp(last, "OP_RAISE ", 9) == 0));

    // Then that every jump lands on one of them, and every line number is
    // one of the source.
    for (const char *line = listing; sound && *line != '\0'; line = strchr(line, '\n') + 1) {
        const char *end = strchr(line, '\n');
        const char *arrow = strstr(line, "-> ");
        if (arrow != NULL && arrow < end) {
            long target = strtol(arrow + 3, NULL, 10);
            SOUND(target >= 0 && target < count && starts[target]);
        }
    }
    for (int i = 0; sound && i < count; i++) {
        SOUND(noxChunkLine(chunk, i) >= 1);
    }

    free(starts);
    free(listing);

    // Every path through the code finds its values on the stack and stays
    // within maxSlots.
    char why[160];
    if (sound && !noxVerifyStack(function, why, sizeof(why))) {
        fprintf(stderr, "%s: %s: %s\n", path, function->identifier != NULL ? function->identifier->chars : "?", why);
        sound = false;
    }

    for (int i = 0; i < chunk->constants.count; i++) {
        if (IS_FUNCTION(chunk->constants.values[i])) {
            sound = checkFunction(vm, path, AS_FUNCTION(chunk->constants.values[i])) && sound;
        }
    }
    return sound;
}

// Compile each script and check its functions. Scripts with a syntax error
// in them (there are tests for those) compile to nothing and are skipped.
// The profiler looks at the stack while its table of sites grows. A
// script whose first line does not run (a comment) gives the table two
// new sites when it starts, its top level and that line, the second as
// the last thing before the look; with a look at every mark and scripts
// of one, two and three lines in turn, the table is full at just that
// moment a few times over. (A look kept the place of the old table across
// the growth and wrote into freed memory: the sanitizers see that.)
static void testProfileGrows(void) {
    enum { SCRIPTS = 48 };
    NoxVM *vm = openVM();
    CHECK(nox_profile_start(vm));
    noxProfileSampleEvery(vm, 0);
    for (int i = 0; i < SCRIPTS; i++) {
        char name[16];
        char source[128] = "// A script.\n";
        snprintf(name, sizeof(name), "grows%d", i);
        for (int line = 0; line <= i % 3; line++) {
            snprintf(source + strlen(source), sizeof(source) - strlen(source), "var a%d = 1;\n", line);
        }
        CHECK(nox_eval(vm, name, source) == NOX_OK);
    }
    // The coverage names every script, whatever the times were.
    CHECK(nox_profile_coverage(vm, NULL, NULL));
    const char *coverage = nox_to_string(vm, -1, NULL);
    CHECK(coverage != NULL && strstr(coverage, "grows47") != NULL);
    nox_pop(vm, 1);
    CHECK(nox_profile_stop(vm, 0));
    nox_pop(vm, 1);
    nox_free(vm);
}

static void testScripts(int count, char **paths) {
    for (int i = 0; i < count; i++) {
        char *source = readFile(paths[i]);
        if (source == NULL) {
            fprintf(stderr, "%s: cannot read\n", paths[i]);
            failures++;
            continue;
        }

        NoxVM *vm = openVM();
        if (nox_load(vm, paths[i], source) == NOX_OK) {
            checks++;
            if (!checkFunction(vm, paths[i], AS_CLOSURE(vm->exec.stackTop[-1])->function)) {
                failures++;
            }
        }
        nox_free(vm);
        free(source);
    }

    if (count > 0) {
        // Not much of a test if nearly nothing compiled.
        CHECK(functionsChecked > count);
    }
}

// unit_test [script...]
// The functions of src/fmath.c give the very same bits on every system:
// each over many arguments, the bits of the results folded into one
// number that was worked out once (on Linux, x86-64) and must come out
// the same wherever the tests run.
#define FMATH_SUM 0x7d8b4f9ae92a2abfu

static uint64_t fmathInput = 88172645463325252u;

static double fmathArgument(double scale) {
    fmathInput ^= fmathInput << 13;
    fmathInput ^= fmathInput >> 7;
    fmathInput ^= fmathInput << 17;
    return ((double)(fmathInput >> 11) / 9007199254740992.0 - 0.5) * scale;
}

static uint64_t fmathFold(uint64_t sum, double result) {
    uint64_t bits;
    memcpy(&bits, &result, sizeof bits);
    for (int i = 0; i < 8; i++) {
        sum ^= (bits >> (8 * i)) & 0xff;
        sum *= 1099511628211u;  // FNV-1a
    }
    return sum;
}

static uint64_t fmathSum(void) {
    uint64_t sum = 14695981039346656037u;
    fmathInput = 88172645463325252u;
    for (int i = 0; i < 20000; i++) {
        double small = fmathArgument(20.0), large = fmathArgument(1e12), unit = fmathArgument(2.0);
        sum = fmathFold(sum, noxSin(small));
        sum = fmathFold(sum, noxCos(small));
        sum = fmathFold(sum, noxTan(small));
        sum = fmathFold(sum, noxSin(large));
        sum = fmathFold(sum, noxCos(large * 1e290));
        sum = fmathFold(sum, noxAsin(unit));
        sum = fmathFold(sum, noxAcos(unit));
        sum = fmathFold(sum, noxAtan(small * 10));
        sum = fmathFold(sum, noxAtan2(small, unit));
        sum = fmathFold(sum, noxExp(small * 70));
        sum = fmathFold(sum, noxLog(fabs(large)));
        sum = fmathFold(sum, noxPow(fabs(small), unit * 30));
        sum = fmathFold(sum, noxPow(small, (double)(int)(small * 3)));
    }
    return sum;
}

static void testPortableMath(void) {
    CHECK(noxPow(2, 10) == 1024);
    CHECK(noxPow(10, -2) == 0.01);
    CHECK(noxPow(-8, 1.0 / 3) != noxPow(-8, 1.0 / 3));  // NaN
    CHECK(noxSin(0) == 0 && noxCos(0) == 1 && noxExp(0) == 1 && noxLog(1) == 0);
    CHECK(noxAtan2(0, -1) == 3.1415926535897931);
    uint64_t sum = fmathSum();
    if (sum != FMATH_SUM) fprintf(stderr, "fmath: the results fold into 0x%016llx\n", (unsigned long long)sum);
    CHECK(sum == FMATH_SUM);
}

int main(int argc, char **argv) {
    testValues();
    testStrings();
    testStringSet();
    testTable();
    testMap();
    testCollector();
    testRuns();
    testProfileGrows();
    testStackCheck();
    testLexer();
    testLines();
    testPortableMath();
    // What the compiler emits is pinned down for the optimizing compiler.
    if (!NOX_NO_OPTIMIZE) {
        testBytecode();
    }
    testScripts(argc - 1, argv + 1);

    if (failures > 0) {
        fprintf(stderr, "Unit tests: %d of %d checks failed\n", failures, checks);
        return 1;
    }

    printf("Unit tests: %d checks passed\n", checks);
    return 0;
}
