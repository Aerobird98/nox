#ifndef nox_fmath_h
#define nox_fmath_h

#include <math.h>

// The functions of numbers that C's library works out its own way: the
// same number on every system (Linux, Windows, macOS, Android), so a
// script plays the same everywhere. Ports of musl's (FreeBSD's msun, from
// Sun's fdlibm), by way of Rust's libm; within an ulp of the true value.
// Only + - * / and sqrt, which IEEE 754 rounds the same everywhere, built
// with no fused multiply-add (-ffp-contract=off).

double noxSin(double x);
double noxCos(double x);
double noxTan(double x);
double noxAsin(double x);
double noxAcos(double x);
double noxAtan(double x);
double noxAtan2(double y, double x);
double noxExp(double x);
double noxLog(double x);
double noxPow(double x, double y);

// Floored modulo: the result takes the sign of the divisor, and is never
// -0, so that `-6 % 3` prints 0. (fmod is exact, so the same everywhere.)
static inline double noxModulo(double a, double b) {
    double rest = fmod(a, b);
    if (rest != 0 && (rest < 0) != (b < 0)) {
        return rest + b;
    }
    return rest == 0 ? 0.0 : rest;
}

#endif
