/*
 * Runs a script again and again while the allocator fails at every point in
 * turn, and checks that the VM never crashes, never leaks and stays usable.
 * Built and run by `make test`.
 *
 * Two kinds of failure: an allocator that starts returning NULL at some
 * allocation and goes on until a large block is given back to it, which is
 * what the VM's reserve is for (every allocation of the run is tried as the
 * start), and an allocator with a fixed amount of memory to give (every
 * amount up to what the script needs is tried, in steps).
 */

#include <setjmp.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nox.h"

static const char *script =
    "import string;\n"
    "import list;\n"
    "import map;\n"
    "import math;\n"
    "import helper;\n"
    "\n"
    "fun fib(n) {\n"
    "    if n < 2 { return n; }\n"
    "    return fib(n - 1) + fib(n - 2);\n"
    "}\n"
    "\n"
    "fun counter() {\n"
    "    var count = 0;\n"
    "    return fun() { count += 1; return count; };\n"
    "}\n"
    "\n"
    "var items = [];\n"
    "for i in range(0, 200) {\n"
    "    list.push(items, \"item \" .. i);\n"
    "}\n"
    "var squares = for i in range(0, 50) { i * i };\n"
    "var table = [=];\n"
    "for i in range(0, 100) {\n"
    "    table[\"key\" .. i] = [name = \"n\" .. i, value = i, list = [i, i + 1]];\n"
    "}\n"
    "var text = \"\";\n"
    "for i in range(0, 300) {\n"
    "    text ..= \"chunk %(i) \";\n"
    "}\n"
    "var parts = string.split(text, \" \");\n"
    "var joined = string.join(parts, \",\");\n"
    "var next = counter();\n"
    "next(); next();\n"
    "var object = [value = [1], get = fun(self) { return self.value; }];\n"
    "items[0] = \"item \" .. (#object->get() - 1);\n"
    "var gen = fiber(fun() {\n"
    "    for i in range(0, 20) { yield [i, str(i)]; }\n"
    "});\n"
    "class Shape {\n"
    "    var sides = 4;\n"
    "    var points = [];\n"
    "    fun init(self, sides) { self.sides = sides; list.push(self.points, sides); }\n"
    "    fun area(self) { return self.sides * #self.points; }\n"
    "    fun +(self, other) { return Shape(self.sides + other.sides); }\n"
    "    fun ==(self, other) { return self.sides == other.sides; }\n"
    "    fun str(self) { return \"shape \" .. self.sides; }\n"
    "}\n"
    "class Square is Shape {\n"
    "    var size = [1, 2];\n"
    "    fun init(self) { Shape.init(self, 4); }\n"
    "}\n"
    "var shapes = for i in range(0, 40) { Square() };\n"
    "if shapes[0] is Shape { items[1] = \"item \" .. shapes[3]->area(); }\n"
    "var sum = shapes[0] + shapes[1] + shapes[2];\n"
    "if sum != shapes[0] and shapes[0] == shapes[1] { items[2] = \"%(sum) \" .. str(sum); }\n"
    "var total = 0;\n"
    "for pair in gen { total += pair[0]; }\n"
    "try {\n"
    "    error(\"boom\", \"custom\");\n"
    "} else e {\n"
    "    total += #e.trace;\n"
    "}\n"
    "try {\n"
    "    var x = nil + 1;\n"
    "} else e {\n"
    "    text = e.message .. e.kind;\n"
    "}\n"
    "match total {\n"
    "    0 { total = 1; }\n"
    "} else {\n"
    "    total += fib(12);\n"
    "}\n"
    "var big = [];\n"
    "for i in range(0, 30000) { list.push(big, i); }\n"
    "var wide = for i in range(0, 30000) { i * 2 };\n"
    "big[#big] = 1;\n"
    "var copy = list.concat(list.copy(big), big[100:20000]);\n"
    "list.sort(copy);\n"
    "var long = string.rep(\"abcdefgh\", 20000);\n"
    "long ..= long;\n"
    "long = string.upper(long) .. string.replace(long[0:50000], \"a\", \"xyz\");\n"
    "var bigmap = [=];\n"
    "for i in range(0, 6000) { bigmap[i] = i; }\n"
    "var keys = map.keys(map.copy(bigmap));\n"
    "var shown = str(wide);\n"
    "fun deep(n) { if n == 0 { return 0; } return 1 + deep(n - 1); }\n"
    "total += deep(3000) + #shown + #keys + #long + #copy;\n"
    "print(helper.twice(total), #joined, #map.keys(table), squares[-1], str(items[0:3]));\n";

static const char *helper = "fun twice(x) { return x * 2; } return [twice = twice];";

/* An allocator that tracks every block and fails on demand. */

typedef union Block {
    struct {
        union Block *previous;
        union Block *next;
        size_t size;
    } link;
    long double align;  /* Keeps what follows the header aligned for anything. */
} Block;

static Block *blocks = NULL;
static size_t liveBytes = 0;
static size_t peakBytes = 0;
static long requests = 0;    /* Allocations and growths asked for so far. */
static long failAt = 0;      /* The request from which they fail; 0: none. */
static bool failing = false; /* Until a block this large is freed: */
#define RELIEF (64 * 1024)
static size_t budget = 0;    /* Most bytes handed out at once; 0: no limit. */
static long refused = 0;

static void unlinkBlock(Block *block) {
    if (block->link.previous != NULL) {
        block->link.previous->link.next = block->link.next;
    } else {
        blocks = block->link.next;
    }
    if (block->link.next != NULL) {
        block->link.next->link.previous = block->link.previous;
    }
    liveBytes -= block->link.size;
}

static void linkBlock(Block *block, size_t size) {
    block->link.size = size;
    block->link.previous = NULL;
    block->link.next = blocks;
    if (blocks != NULL) {
        blocks->link.previous = block;
    }
    blocks = block;
    liveBytes += size;
    if (liveBytes > peakBytes) {
        peakBytes = liveBytes;
    }
}

static void *failingReallocate(void *memory, size_t newSize, void *userData) {
    Block *block = memory != NULL ? (Block *)memory - 1 : NULL;
    size_t oldSize = block != NULL ? block->link.size : 0;

    if (newSize == 0) {
        if (block != NULL) {
            if (block->link.size >= RELIEF) {
                failing = false;
            }
            unlinkBlock(block);
            free(block);
        }
        return NULL;
    }

    if (newSize > oldSize) {
        requests++;
        if (requests == failAt) {
            failing = true;
        }
        if (failing || (budget != 0 && liveBytes - oldSize + newSize > budget)) {
            refused++;
            return NULL;
        }
    }

    if (block != NULL) {
        unlinkBlock(block);
    }
    Block *result = (Block *)realloc(block, sizeof(Block) + newSize);
    if (result == NULL) {
        fprintf(stderr, "oom_test: the real allocator failed\n");
        exit(1);
    }
    linkBlock(result, newSize);
    return result + 1;
}

static void freeEverything(void) {
    while (blocks != NULL) {
        Block *block = blocks;
        unlinkBlock(block);
        free(block);
    }
}

/* The host's side. */

static jmp_buf fatalJump;

static void onFatal(NoxVM *vm, const char *message) {
    longjmp(fatalJump, 1);
}

static void ignoreWrite(NoxVM *vm, const char *text) {
}

static void ignoreError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
}

static bool loadModule(NoxVM *vm, const char *name) {
    if (strcmp(name, "helper") != 0) {
        return false;
    }
    nox_push_string(vm, helper);
    return true;
}

typedef enum { RAN, FAILED, NO_VM, FATAL } Outcome;

static int failures = 0;
static int fatalCalls = 0;
static long counts[4];

static void fail(const char *what, long at) {
    failures++;
    if (failures <= 20) {
        fprintf(stderr, "oom_test: %s (at %ld)\n", what, at);
    }
}

/* One run under the failure that is set up. [at] names it in messages. */
static Outcome runOnce(long at) {
    requests = 0;
    refused = 0;
    failing = false;

    if (setjmp(fatalJump) != 0) {
        // The VM is lost; its memory is ours to take back.
        freeEverything();
        return FATAL;
    }

    NoxConfig config;
    nox_init_config(&config);
    config.reallocate = failingReallocate;
    config.write = ignoreWrite;
    config.error = ignoreError;
    config.load = loadModule;
    config.fatal = onFatal;

    NoxVM *vm = nox_new(&config);
    if (vm == NULL) {
        if (liveBytes != 0) {
            fail("nox_new failed and leaked", at);
            freeEverything();
        }
        return NO_VM;
    }

    nox_open_libs(vm);
    NoxResult result = nox_eval(vm, "oom", script);
    if (result != NOX_OK && refused == 0) {
        fail("the script failed without a failed allocation", at);
    }
    if (result == NOX_RUNTIME_ERROR) {
        // Out of memory, or an error it led to: there is always an error
        // value to look at.
        if (nox_get_error(vm) != NOX_TYPE_ERROR) {
            fail("no error value after a failed run", at);
        }
        nox_pop(vm, 1);
    }

    // Whatever happened, the VM works once memory is back.
    failing = false;
    long savedFailAt = failAt;
    failAt = 0;
    size_t savedBudget = budget;
    budget = 0;
    if (nox_eval(vm, "after", "var list = [1, 2, 3]; var text = \"a\" .. #list;") != NOX_OK) {
        fail("the VM is unusable after running out of memory", at);
    }
    budget = savedBudget;
    failAt = savedFailAt;

    nox_free(vm);
    if (liveBytes != 0) {
        fail("memory leaked", at);
        freeEverything();
    }
    return result == NOX_OK ? RAN : FAILED;
}

static void check(bool condition, const char *what) {
    if (!condition) {
        fail(what, 0);
    }
}

static NoxVM *newVM(void) {
    NoxConfig config;
    nox_init_config(&config);
    config.reallocate = failingReallocate;
    config.write = ignoreWrite;
    config.error = ignoreError;
    config.fatal = onFatal;
    NoxVM *vm = nox_new(&config);
    if (vm != NULL) {
        nox_open_libs(vm);
    }
    return vm;
}

static bool lastErrorIs(NoxVM *vm, const char *kind, const char *message) {
    bool same = nox_get_error(vm) == NOX_TYPE_ERROR;
    if (same) {
        nox_get_field(vm, -1, "kind");
        nox_get_field(vm, -2, "message");
        const char *gotKind = nox_to_string(vm, -2, NULL);
        const char *gotMessage = nox_to_string(vm, -1, NULL);
        same = gotKind != NULL && strcmp(gotKind, kind) == 0 && gotMessage != NULL && strcmp(gotMessage, message) == 0;
        nox_pop(vm, 2);
    }
    nox_pop(vm, 1);
    return same;
}

/* What a script and a host see of it. */
static void testBehaviour(void) {
    requests = 0;
    failAt = 0;
    failing = false;
    budget = 0;
    if (setjmp(fatalJump) != 0) {
        fail("fatal error in the behaviour tests", 0);
        freeEverything();
        return;
    }

    NoxVM *vm = newVM();
    check(vm != NULL, "no VM");
    budget = liveBytes + 1024 * 1024;

    // One large allocation that does not fit is an ordinary error.
    check(nox_eval(vm, "large",
                   "import string; import list;"
                   "var kinds = [];"
                   "try { var s = string.rep(\"x\", 50000000); } else e { list.push(kinds, e.kind); }"
                   "try { var s = string.rep(\"x\", 600000); s = s .. s; } else e { list.push(kinds, e.kind); }"
                   "try { var l = []; for { list.push(l, 1); } } else e { list.push(kinds, e.kind); }"
                   "try { var l = []; for { l[#l] = 1; } } else e { list.push(kinds, e.kind); }"
                   "try { var l = for i in range(0, 10000000) { i }; } else e { list.push(kinds, e.kind); }"
                   "try { var m = [=]; var i = 0; for { m[i] = i; i += 1; } } else e { list.push(kinds, e.kind); }"
                   "try { fun deep(n) { return 1 + deep(n + 1); } deep(0); } else e { list.push(kinds, e.kind); }"
                   "assert(str(kinds) == str([\"memory\", \"memory\", \"memory\", \"memory\", \"memory\", \"memory\", \"memory\"]), str(kinds));") == NOX_OK,
          "large allocations do not fail with a memory error");

    // Many small ones stop the script, whatever it tries to catch.
    for (int i = 0; i < 3; i++) {
        check(nox_eval(vm, "small",
                       "var all = [=]; var n = 0;"
                       "for { try { all[n] = [n]; n += 1; } else e { } }") == NOX_RUNTIME_ERROR,
              "a script that fills the heap is not stopped");
        check(lastErrorIs(vm, "memory", "Out of memory"), "not stopped with a memory error");
        // What the script left in its globals may still fill the heap, and
        // then nothing runs. The host lets go of it, and the VM works again.
        nox_push_nil(vm);
        nox_set_global(vm, "all");
        check(nox_eval(vm, "next", "var fine = [1, 2, 3];") == NOX_OK, "the VM is unusable after a stop");
    }

    // Source too large to compile is a syntax error.
    static char source[400000];
    size_t length = 0;
    while (length + 40 < sizeof(source)) {
        length += (size_t)snprintf(source + length, sizeof(source) - length, "var v%d = \"%d\" .. 1;\n", (int)length, (int)length);
    }
    budget = liveBytes + 100 * 1024;
    check(nox_eval(vm, "source", source) == NOX_SYNTAX_ERROR, "compiling without memory is not a syntax error");
    budget = 0;
    check(nox_eval(vm, "next", "var again = [1, 2, 3];") == NOX_OK, "the VM is unusable after a failed compile");

    nox_free(vm);
    check(liveBytes == 0, "memory leaked in the behaviour tests");

    // With the reserve gone as well, the host's fatal callback is all there is.
    if (setjmp(fatalJump) != 0) {
        freeEverything();
        fatalCalls++;
    } else {
        vm = newVM();
        check(vm != NULL, "no VM");
        // Straight-line code never reaches a point where the script can be
        // stopped, and outruns the reserve.
        static char greedy[200000];
        length = (size_t)snprintf(greedy, sizeof(greedy), "var a = [1, 2, 3];\n");
        while (length + 40 < sizeof(greedy)) {
            length += (size_t)snprintf(greedy + length, sizeof(greedy) - length, "a = [a, a, a, a, a, a, a, a];\n");
        }
        check(nox_load(vm, "greedy", greedy) == NOX_OK, "the greedy script does not compile");
        budget = liveBytes + 16 * 1024;
        nox_call(vm, 0);
        fail("a script ran past the end of memory", 0);
        budget = 0;
        nox_free(vm);
    }
    budget = 0;
}

int main(int argc, char **argv) {
    // Every `step`th point of failure is tried; 1 tries them all.
    long step = argc > 1 ? atol(argv[1]) : 1;
    if (step < 1) {
        step = 1;
    }

    // An undisturbed run: how many requests there are to fail, and how much
    // memory the script needs.
    if (runOnce(0) != RAN) {
        fprintf(stderr, "oom_test: the script does not run\n");
        return 1;
    }
    long total = requests;
    size_t peak = peakBytes;

    // The allocator fails from one point on. The reserve always covers
    // that, so the host is never left with a fatal error.
    for (long at = 1; at <= total; at += step) {
        failAt = at;
        Outcome outcome = runOnce(at);
        counts[outcome]++;
        if (outcome == FATAL) {
            fail("a failing allocator was fatal", at);
        }
    }
    failAt = 0;
    printf("OOM tests: %ld points of failure: %ld ran, %ld stopped, %ld without a VM\n",
           counts[RAN] + counts[FAILED] + counts[NO_VM] + counts[FATAL], counts[RAN], counts[FAILED], counts[NO_VM]);

    // The allocator has only so much to give.
    memset(counts, 0, sizeof(counts));
    size_t stride = (size_t)(4099 * step);
    for (budget = 1024; budget < peak + stride; budget += stride) {
        Outcome outcome = runOnce((long)budget);
        counts[outcome]++;
        if (outcome == FATAL) {
            fail("a small heap was fatal", (long)budget);
        }
    }
    budget = 0;
    printf("OOM tests: %ld heap sizes: %ld ran, %ld stopped, %ld without a VM\n",
           counts[RAN] + counts[FAILED] + counts[NO_VM] + counts[FATAL], counts[RAN], counts[FAILED], counts[NO_VM]);

    testBehaviour();
    if (fatalCalls != 1) {
        fail("the fatal callback was not called", fatalCalls);
    }
    printf("OOM tests: behaviour checked\n");

    if (failures > 0) {
        fprintf(stderr, "OOM tests: %d FAILED\n", failures);
        return 1;
    }
    return 0;
}
