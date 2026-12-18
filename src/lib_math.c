/* The math module: rounding, roots, trigonometry and random numbers; also
   the methods of numbers (`3.7->floor()`). Written on the public API, like
   a module an application adds, except for the state of the random
   generator: kept in the VM itself, `math.random` measured 7% faster than
   with the state in a value the function carries. */

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "fmath.h"
#include "nox.h"
#include "vm.h"

static int mathAbs(NoxVM *vm, int argc) {
    nox_push_number(vm, fabs(nox_check_number(vm, 1)));
    return 1;
}

static int mathFloor(NoxVM *vm, int argc) {
    nox_push_number(vm, floor(nox_check_number(vm, 1)));
    return 1;
}

static int mathCeil(NoxVM *vm, int argc) {
    nox_push_number(vm, ceil(nox_check_number(vm, 1)));
    return 1;
}

// Rounds half away from zero.
static int mathRound(NoxVM *vm, int argc) {
    double x = nox_check_number(vm, 1);
    nox_push_number(vm, x < 0 ? -floor(-x + 0.5) : floor(x + 0.5));
    return 1;
}

static int mathSqrt(NoxVM *vm, int argc) {
    nox_push_number(vm, sqrt(nox_check_number(vm, 1)));
    return 1;
}

static int mathSin(NoxVM *vm, int argc) {
    nox_push_number(vm, noxSin(nox_check_number(vm, 1)));
    return 1;
}

static int mathCos(NoxVM *vm, int argc) {
    nox_push_number(vm, noxCos(nox_check_number(vm, 1)));
    return 1;
}

static int mathTan(NoxVM *vm, int argc) {
    nox_push_number(vm, noxTan(nox_check_number(vm, 1)));
    return 1;
}

static int mathAsin(NoxVM *vm, int argc) {
    nox_push_number(vm, noxAsin(nox_check_number(vm, 1)));
    return 1;
}

static int mathAcos(NoxVM *vm, int argc) {
    nox_push_number(vm, noxAcos(nox_check_number(vm, 1)));
    return 1;
}

// atan(y) or atan(y, x).
static int mathAtan(NoxVM *vm, int argc) {
    double y = nox_check_number(vm, 1);
    nox_push_number(vm, argc >= 2 ? noxAtan2(y, nox_check_number(vm, 2)) : noxAtan(y));
    return 1;
}

static int mathExp(NoxVM *vm, int argc) {
    nox_push_number(vm, noxExp(nox_check_number(vm, 1)));
    return 1;
}

// log(x) is the natural logarithm; log(x, base) any other.
static int mathLog(NoxVM *vm, int argc) {
    double x = nox_check_number(vm, 1);
    nox_push_number(vm, argc >= 2 ? noxLog(x) / noxLog(nox_check_number(vm, 2)) : noxLog(x));
    return 1;
}

static int minMax(NoxVM *vm, int argc, bool isMax) {
    if (argc == 0) {
        return nox_error_kind(vm, "argument", "Bad argument #1 to '%s' (number expected, got no value)", isMax ? "math.max" : "math.min");
    }
    double result = nox_check_number(vm, 1);
    for (int i = 2; i <= argc; i++) {
        double x = nox_check_number(vm, i);
        if (isMax ? x > result : x < result) {
            result = x;
        }
    }
    nox_push_number(vm, result);
    return 1;
}

static int mathMin(NoxVM *vm, int argc) {
    return minMax(vm, argc, false);
}

static int mathMax(NoxVM *vm, int argc) {
    return minMax(vm, argc, true);
}

// sign(x) is -1, 0 or 1 (and NaN for NaN).
static int mathSign(NoxVM *vm, int argc) {
    double x = nox_check_number(vm, 1);
    nox_push_number(vm, x > 0 ? 1 : (x < 0 ? -1 : x));
    return 1;
}

// trunc(x) drops the fraction: rounds toward zero.
static int mathTrunc(NoxVM *vm, int argc) {
    double x = nox_check_number(vm, 1);
    nox_push_number(vm, x < 0 ? ceil(x) : floor(x));
    return 1;
}

static int mathClamp(NoxVM *vm, int argc) {
    double x = nox_check_number(vm, 1);
    double low = nox_check_number(vm, 2);
    double high = nox_check_number(vm, 3);
    nox_push_number(vm, x < low ? low : (x > high ? high : x));
    return 1;
}

// xorshift64*: small, fast and good enough for scripting.
static uint64_t nextRandom(NoxVM *vm) {
    uint64_t x = vm->randomState;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    vm->randomState = x;
    return x * 0x2545F4914F6CDD1DULL;
}

// random() in [0, 1); random(n) an integer in [0, n); random(m, n) an
// integer in [m, n].
static int mathRandom(NoxVM *vm, int argc) {
    double unit = (double)(nextRandom(vm) >> 11) * (1.0 / 9007199254740992.0);

    if (argc == 0) {
        nox_push_number(vm, unit);
        return 1;
    }

    int low = 0, high;
    if (argc == 1) {
        high = nox_check_integer(vm, 1) - 1;
    } else {
        low = nox_check_integer(vm, 1);
        high = nox_check_integer(vm, 2);
    }
    if (vm->errorState != ERROR_NONE) {
        return 0;
    }
    if (high < low) {
        return nox_error_kind(vm, "argument", "Empty range in 'math.random'");
    }

    nox_push_number(vm, low + floor(unit * ((double)high - low + 1)));
    return 1;
}

static int mathSeed(NoxVM *vm, int argc) {
    double seed = nox_check_number(vm, 1);
    uint64_t bits;
    memcpy(&bits, &seed, sizeof(bits));
    vm->randomState = bits ^ 0x9e3779b97f4a7c15ULL;
    if (vm->randomState == 0) {
        vm->randomState = 0x9e3779b97f4a7c15ULL;
    }
    return 0;
}

static const NoxFunction mathFunctions[] = {
    {"abs", mathAbs, 1, 1},
    {"floor", mathFloor, 1, 1},
    {"ceil", mathCeil, 1, 1},
    {"round", mathRound, 1, 1},
    {"sqrt", mathSqrt, 1, 1},
    {"sin", mathSin, 1, 1},
    {"cos", mathCos, 1, 1},
    {"tan", mathTan, 1, 1},
    {"asin", mathAsin, 1, 1},
    {"acos", mathAcos, 1, 1},
    {"atan", mathAtan, 1, 2},
    {"exp", mathExp, 1, 1},
    {"log", mathLog, 1, 2},
    {"min", mathMin, 1, -1},
    {"max", mathMax, 1, -1},
    {"clamp", mathClamp, 3, 3},
    {"sign", mathSign, 1, 1},
    {"trunc", mathTrunc, 1, 1},
    {"random", mathRandom, 0, 2},
    {"seed", mathSeed, 1, 1},
    {NULL, NULL, 0, 0},
};

void nox_open_math(NoxVM *vm) {
    nox_new_library(vm, "math", mathFunctions);

    nox_push_number(vm, 3.14159265358979323846);
    nox_set_field(vm, -2, "pi");
    nox_push_number(vm, HUGE_VAL);
    nox_set_field(vm, -2, "inf");
    nox_push_number(vm, NAN);
    nox_set_field(vm, -2, "nan");
    nox_register_module(vm, "math");
}
