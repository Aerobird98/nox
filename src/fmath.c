/* The functions of numbers whose results C's library leaves to each
   system, worked out here the same on all (see fmath.h). Ported from
   Rust's libm 0.2.11 (MIT), itself a port of musl (MIT), whose functions
   come from FreeBSD's msun and Sun's fdlibm:

   ====================================================
   Copyright (C) 1993 by Sun Microsystems, Inc. All rights reserved.

   Developed at SunPro, a Sun Microsystems, Inc. business.
   Permission to use, copy, modify, and distribute this
   software is freely granted, provided that this notice
   is preserved.
   ====================================================

   Copyright (c) 2018 Jorge Aparicio and the libm contributors; Copyright
   (c) 2005-2020 Rich Felker et al. (musl). Permission is hereby granted,
   free of charge, to any person obtaining a copy of this software and
   associated documentation files, to deal in the Software without
   restriction (the MIT License).

   The floating-point status flags (inexact, underflow) are not raised on
   purpose: no script can see them. */

#include "fmath.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

// These functions give the same bits everywhere only if every multiply and
// add rounds on its own: a compiler that fuses them (FMA, on by default in
// GCC's C++ and GNU modes on such machines) changes the last bits. The file
// says so itself, as an application may build it with its own flags.
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#endif

// The bits of a double, and back.
static uint64_t bitsOf(double x) {
    uint64_t bits;
    memcpy(&bits, &x, sizeof bits);
    return bits;
}

static double fromBits(uint64_t bits) {
    double x;
    memcpy(&x, &bits, sizeof x);
    return x;
}

static uint32_t highWord(double x) { return (uint32_t)(bitsOf(x) >> 32); }
static uint32_t lowWord(double x) { return (uint32_t)bitsOf(x); }

static double withHighWord(double x, uint32_t high) {
    return fromBits((bitsOf(x) & 0xffffffffu) | ((uint64_t)high << 32));
}

static double withLowWord(double x, uint32_t low) {
    return fromBits((bitsOf(x) & 0xffffffff00000000u) | low);
}

// Powers of two, written in decimal: C++98 (which must compile this file
// too) has no hexadecimal floating literals. Each is exact.
#define TWO_1023 8.98846567431158e+307
#define TWO_M969 2.004168360008973e-292
#define TWO_24 16777216.0
#define TWO_M24 5.960464477539063e-08
#define TWO_M120 7.52316384526264e-37
#define TWO_54 1.8014398509481984e+16

// The quiet NaN that an invalid operation gives, the same on every system
// (dividing zero by zero gives one of another sign on x86 than on ARM).
static double notANumber(void) {
    return fromBits(0x7ff8000000000000u);
}

// x * 2^n.
static double scalbnOf(double x, int n) {
    double y = x;
    if (n > 1023) {
        y *= TWO_1023;
        n -= 1023;
        if (n > 1023) {
            y *= TWO_1023;
            n -= 1023;
            if (n > 1023) n = 1023;
        }
    } else if (n < -1022) {
        // The final n below -53 keeps the subnormal range from rounding
        // twice.
        y *= TWO_M969;
        n += 1022 - 53;
        if (n < -1022) {
            y *= TWO_M969;
            n += 1022 - 53;
            if (n < -1022) n = -1022;
        }
    }
    return y * fromBits((uint64_t)(0x3ff + n) << 52);
}

// ---------------------------------------------------------------------
// Sine, cosine and tangent on [-pi/4, pi/4], x + y the argument.

static double kernelSin(double x, double y, int iy) {
    static const double S1 = -1.66666666666666324348e-01, S2 = 8.33333333332248946124e-03,
                        S3 = -1.98412698298579493134e-04, S4 = 2.75573137070700676789e-06,
                        S5 = -2.50507602534068634195e-08, S6 = 1.58969099521155010221e-10;
    double z = x * x;
    double w = z * z;
    double r = S2 + z * (S3 + z * S4) + z * w * (S5 + z * S6);
    double v = z * x;
    if (iy == 0) return x + v * (S1 + z * r);
    return x - ((z * (0.5 * y - v * r) - y) - v * S1);
}

static double kernelCos(double x, double y) {
    static const double C1 = 4.16666666666666019037e-02, C2 = -1.38888888888741095749e-03,
                        C3 = 2.48015872894767294178e-05, C4 = -2.75573143513906633035e-07,
                        C5 = 2.08757232129817482790e-09, C6 = -1.13596475577881948265e-11;
    double z = x * x;
    double w = z * z;
    double r = z * (C1 + z * (C2 + z * C3)) + w * w * (C4 + z * (C5 + z * C6));
    double hz = 0.5 * z;
    w = 1.0 - hz;
    return w + (((1.0 - w) - hz) + (z * r - x * y));
}

static double kernelTan(double x, double y, int odd) {
    static const double T[] = {
        3.33333333333334091986e-01, 1.33333333333201242699e-01, 5.39682539762260521377e-02,
        2.18694882948595424599e-02, 8.86323982359930005737e-03, 3.59207910759131235356e-03,
        1.45620945432529025516e-03, 5.88041240820264096874e-04, 2.46463134818469906812e-04,
        7.81794442939557092300e-05, 7.14072491382608190305e-05, -1.85586374855275456654e-05,
        2.59073051863633712884e-05,
    };
    static const double PIO4 = 7.85398163397448278999e-01, PIO4_LO = 3.06161699786838301793e-17;
    uint32_t hx = highWord(x);
    int big = (hx & 0x7fffffff) >= 0x3FE59428;  // |x| >= 0.6744
    int sign = (int)(hx >> 31);
    if (big) {
        if (sign) {
            x = -x;
            y = -y;
        }
        x = (PIO4 - x) + (PIO4_LO - y);
        y = 0.0;
    }
    double z = x * x;
    double w = z * z;
    double r = T[1] + w * (T[3] + w * (T[5] + w * (T[7] + w * (T[9] + w * T[11]))));
    double v = z * (T[2] + w * (T[4] + w * (T[6] + w * (T[8] + w * (T[10] + w * T[12])))));
    double s = z * x;
    r = y + z * (s * (r + v) + y) + s * T[0];
    w = x + r;
    if (big) {
        s = 1.0 - 2.0 * odd;
        v = s - 2.0 * (x + (r - w * w / (w + s)));
        return sign ? -v : v;
    }
    if (!odd) return w;
    // -1/(x + r) has up to 2 ulp of error: worked out with care.
    double w0 = withLowWord(w, 0);
    v = r - (w0 - x);  // w0 + v = r + x
    double a = -1.0 / w;
    double a0 = withLowWord(a, 0);
    return a0 + a * (1.0 + a0 * w0 + a0 * v);
}

// ---------------------------------------------------------------------
// x - n pi/2 as y[0] + y[1], for a large x: the bits of 2/pi it needs.

static const int32_t IPIO2[] = {
    0xA2F983, 0x6E4E44, 0x1529FC, 0x2757D1, 0xF534DD, 0xC0DB62, 0x95993C, 0x439041, 0xFE5163, 0xABDEBB, 0xC561B7,
    0x246E3A, 0x424DD2, 0xE00649, 0x2EEA09, 0xD1921C, 0xFE1DEB, 0x1CB129, 0xA73EE8, 0x8235F5, 0x2EBB44, 0x84E99C,
    0x7026B4, 0x5F7E41, 0x3991D6, 0x398353, 0x39F49C, 0x845F8B, 0xBDF928, 0x3B1FF8, 0x97FFDE, 0x05980F, 0xEF2F11,
    0x8B5A0A, 0x6D1F6D, 0x367ECF, 0x27CB09, 0xB74F46, 0x3F669E, 0x5FEA2D, 0x7527BA, 0xC7EBE5, 0xF17B3D, 0x0739F7,
    0x8A5292, 0xEA6BFB, 0x5FB11F, 0x8D5D08, 0x560330, 0x46FC7B, 0x6BABF0, 0xCFBC20, 0x9AF436, 0x1DA9E3, 0x91615E,
    0xE61B08, 0x659985, 0x5F14A0, 0x68408D, 0xFFD880, 0x4D7327, 0x310606, 0x1556CA, 0x73A8C9, 0x60E27B, 0xC08C6B,
};

static const double PIO2[] = {
    1.57079625129699707031e+00, 7.54978941586159635335e-08, 5.39030252995776476554e-15, 3.28200341580791294123e-22,
    1.27065575308067607349e-29, 1.22933308981111328932e-36, 2.73370053816464559624e-44, 2.16741683877804819444e-51,
};

// fdlibm's __kernel_rem_pio2 for double precision (prec 1, jk 4): x[0..nx)
// are 24-bit pieces of the argument, e0 the exponent of x[0].
static int remPio2Large(const double *x, double *y, int e0, int nx) {
    const int jk = 4;
    const int jp = jk;
    double f[20] = {0}, fq[20] = {0}, q[20] = {0}, fw, z;
    int32_t iq[20] = {0};
    int jx = nx - 1;
    int jv = (e0 - 3) / 24;
    if (jv < 0) jv = 0;
    int q0 = e0 - 24 * (jv + 1);

    // f[0] to f[jx + jk], where f[jx + jk] = ipio2[jv + jk].
    int j = jv - jx;
    int m = jx + jk;
    for (int i = 0; i <= m; i++, j++) f[i] = j < 0 ? 0.0 : (double)IPIO2[j];

    // q[0] to q[jk].
    for (int i = 0; i <= jk; i++) {
        fw = 0.0;
        for (j = 0; j <= jx; j++) fw += x[j] * f[jx + i - j];
        q[i] = fw;
    }

    int jz = jk;
    int n, ih;
    for (;;) {
        // Distill q[] into iq[], reversed.
        int i = 0;
        z = q[jz];
        for (j = jz; j > 0; j--, i++) {
            fw = (double)(int32_t)(TWO_M24 * z);
            iq[i] = (int32_t)(z - TWO_24 * fw);
            z = q[j - 1] + fw;
        }

        // n.
        z = scalbnOf(z, q0);
        z -= 8.0 * floor(z * 0.125);  // No integer part of 8 or more.
        n = (int32_t)z;
        z -= (double)n;
        ih = 0;
        if (q0 > 0) {  // iq[jz - 1] is needed for n.
            i = iq[jz - 1] >> (24 - q0);
            n += i;
            iq[jz - 1] -= (int32_t)((uint32_t)i << (24 - q0));
            ih = iq[jz - 1] >> (23 - q0);
        } else if (q0 == 0) {
            ih = iq[jz - 1] >> 23;
        } else if (z >= 0.5) {
            ih = 2;
        }

        if (ih > 0) {  // q > 0.5
            n += 1;
            int carry = 0;
            for (i = 0; i < jz; i++) {  // 1 - q
                j = iq[i];
                if (carry == 0) {
                    if (j != 0) {
                        carry = 1;
                        iq[i] = 0x1000000 - j;
                    }
                } else {
                    iq[i] = 0xffffff - j;
                }
            }
            if (q0 > 0) {  // Rare: a chance of 1 in 12.
                if (q0 == 1) iq[jz - 1] &= 0x7fffff;
                if (q0 == 2) iq[jz - 1] &= 0x3fffff;
            }
            if (ih == 2) {
                z = 1.0 - z;
                if (carry != 0) z -= scalbnOf(1.0, q0);
            }
        }

        // Whether it must be worked out again with more terms.
        if (z == 0.0) {
            j = 0;
            for (i = jz - 1; i >= jk; i--) j |= iq[i];
            if (j == 0) {
                int k = 1;
                while (iq[jk - k] == 0) k++;  // The terms needed.
                for (i = jz + 1; i <= jz + k; i++) {  // q[jz + 1] to q[jz + k].
                    f[jx + i] = (double)IPIO2[jv + i];
                    fw = 0.0;
                    for (j = 0; j <= jx; j++) fw += x[j] * f[jx + i - j];
                    q[i] = fw;
                }
                jz += k;
                continue;
            }
        }
        break;
    }

    // Chop off the terms that are zero.
    if (z == 0.0) {
        jz -= 1;
        q0 -= 24;
        while (iq[jz] == 0) {
            jz--;
            q0 -= 24;
        }
    } else {  // z in 24-bit pieces, if it must be.
        z = scalbnOf(z, -q0);
        if (z >= TWO_24) {
            fw = (double)(int32_t)(TWO_M24 * z);
            iq[jz] = (int32_t)(z - TWO_24 * fw);
            jz += 1;
            q0 += 24;
            iq[jz] = (int32_t)fw;
        } else {
            iq[jz] = (int32_t)z;
        }
    }

    // The pieces back to floating point.
    fw = scalbnOf(1.0, q0);
    for (int i = jz; i >= 0; i--) {
        q[i] = fw * (double)iq[i];
        fw *= TWO_M24;
    }

    // PIo2[0..jp] * q[jz..0].
    for (int i = jz; i >= 0; i--) {
        fw = 0.0;
        for (int k = 0; k <= jp && k <= jz - i; k++) fw += PIO2[k] * q[i + k];
        fq[jz - i] = fw;
    }

    // fq[] into y[].
    fw = 0.0;
    for (int i = jz; i >= 0; i--) fw += fq[i];
    y[0] = ih == 0 ? fw : -fw;
    fw = fq[0] - fw;
    for (int i = 1; i <= jz; i++) fw += fq[i];
    y[1] = ih == 0 ? fw : -fw;
    return n & 7;
}

static const double INV_PIO2 = 6.36619772367581382433e-01, PIO2_1 = 1.57079632673412561417e+00,
                    PIO2_1T = 6.07710050650619224932e-11, PIO2_2 = 6.07710050630396597660e-11,
                    PIO2_2T = 2.02226624879595063154e-21, PIO2_3 = 2.02226624871116645580e-21,
                    PIO2_3T = 8.47842766036889956997e-32;

// x of a medium size reduced, by rounding x / (pi/2).
static int remPio2Medium(double x, uint32_t ix, double *y) {
    static const double TO_INT = 1.5 / 2.2204460492503131e-16;
    double tmp = x * INV_PIO2 + TO_INT;
    double fn = tmp - TO_INT;
    int n = (int32_t)fn;
    double r = x - fn * PIO2_1;
    double w = fn * PIO2_1T;  // First round, good to 85 bits.
    y[0] = r - w;
    int ey = (int)((bitsOf(y[0]) >> 52) & 0x7ff);
    int ex = (int)(ix >> 20);
    if (ex - ey > 16) {  // Second round, good to 118 bits.
        double t = r;
        w = fn * PIO2_2;
        r = t - w;
        w = fn * PIO2_2T - ((t - r) - w);
        y[0] = r - w;
        ey = (int)((bitsOf(y[0]) >> 52) & 0x7ff);
        if (ex - ey > 49) {  // Third round, good to 151 bits: every case.
            t = r;
            w = fn * PIO2_3;
            r = t - w;
            w = fn * PIO2_3T - ((t - r) - w);
            y[0] = r - w;
        }
    }
    y[1] = (r - y[0]) - w;
    return n;
}

// x - n pi/2 as y[0] + y[1]; gives n.
static int remPio2(double x, double *y) {
    int sign = (int)(bitsOf(x) >> 63);
    uint32_t ix = highWord(x) & 0x7fffffff;
    if (ix <= 0x400f6a7a) {  // |x| ~<= 5pi/4
        if ((ix & 0xfffff) == 0x921fb) return remPio2Medium(x, ix, y);  // |x| ~= pi/2 or pi
        double k = ix <= 0x4002d97c ? 1.0 : 2.0;                       // |x| ~<= 3pi/4
        double z = sign ? x + k * PIO2_1 : x - k * PIO2_1;
        y[0] = sign ? z + k * PIO2_1T : z - k * PIO2_1T;
        y[1] = sign ? (z - y[0]) + k * PIO2_1T : (z - y[0]) - k * PIO2_1T;
        return sign ? -(int)k : (int)k;
    }
    if (ix <= 0x401c463b) {  // |x| ~<= 9pi/4
        if (ix == 0x4012d97c || ix == 0x401921fb) return remPio2Medium(x, ix, y);  // 3pi/2, 2pi
        double k = ix <= 0x4015fdbc ? 3.0 : 4.0;                                   // |x| ~<= 7pi/4
        double z = sign ? x + k * PIO2_1 : x - k * PIO2_1;
        y[0] = sign ? z + k * PIO2_1T : z - k * PIO2_1T;
        y[1] = sign ? (z - y[0]) + k * PIO2_1T : (z - y[0]) - k * PIO2_1T;
        return sign ? -(int)k : (int)k;
    }
    if (ix < 0x413921fb) return remPio2Medium(x, ix, y);  // |x| ~< 2^20 pi/2
    if (ix >= 0x7ff00000) {                               // Infinity or NaN.
        y[0] = y[1] = x - x;
        return 0;
    }
    // z = scalbn(|x|, -ilogb(x) + 23), in three pieces of 24 bits.
    uint64_t ui = bitsOf(x);
    ui &= (uint64_t)-1 >> 12;
    ui |= (uint64_t)(0x3ff + 23) << 52;
    double z = fromBits(ui);
    double tx[3];
    for (int i = 0; i < 2; i++) {
        tx[i] = (double)(int32_t)z;
        z = (z - tx[i]) * TWO_24;
    }
    tx[2] = z;
    int count = 3;
    while (count > 1 && tx[count - 1] == 0.0) count--;  // The first is never 0.
    double ty[2];
    int n = remPio2Large(tx, ty, (int)(ix >> 20) - (0x3ff + 23), count);
    if (sign) {
        y[0] = -ty[0];
        y[1] = -ty[1];
        return -n;
    }
    y[0] = ty[0];
    y[1] = ty[1];
    return n;
}

double noxSin(double x) {
    uint32_t ix = highWord(x) & 0x7fffffff;
    if (ix <= 0x3fe921fb) {                // |x| ~< pi/4
        if (ix < 0x3e500000) return x;     // |x| < 2^-26
        return kernelSin(x, 0.0, 0);
    }
    if (ix >= 0x7ff00000) return x - x;  // Infinity or NaN.
    double y[2];
    switch (remPio2(x, y) & 3) {
        case 0: return kernelSin(y[0], y[1], 1);
        case 1: return kernelCos(y[0], y[1]);
        case 2: return -kernelSin(y[0], y[1], 1);
        default: return -kernelCos(y[0], y[1]);
    }
}

double noxCos(double x) {
    uint32_t ix = highWord(x) & 0x7fffffff;
    if (ix <= 0x3fe921fb) {                       // |x| ~< pi/4
        if (ix < 0x3e46a09e) return 1.0;          // |x| < 2^-27 sqrt(2)
        return kernelCos(x, 0.0);
    }
    if (ix >= 0x7ff00000) return x - x;
    double y[2];
    switch (remPio2(x, y) & 3) {
        case 0: return kernelCos(y[0], y[1]);
        case 1: return -kernelSin(y[0], y[1], 1);
        case 2: return -kernelCos(y[0], y[1]);
        default: return kernelSin(y[0], y[1], 1);
    }
}

double noxTan(double x) {
    uint32_t ix = highWord(x) & 0x7fffffff;
    if (ix <= 0x3fe921fb) {                // |x| ~< pi/4
        if (ix < 0x3e400000) return x;     // |x| < 2^-27
        return kernelTan(x, 0.0, 0);
    }
    if (ix >= 0x7ff00000) return x - x;
    double y[2];
    int n = remPio2(x, y);
    return kernelTan(y[0], y[1], n & 1);
}

// ---------------------------------------------------------------------
// Arc sine and cosine: (asin(x) - x) / x^3 as a rational function.

static const double PIO2_HI = 1.57079632679489655800e+00, PIO2_LO = 6.12323399573676603587e-17;

static double arcRatio(double z) {
    static const double P0 = 1.66666666666666657415e-01, P1 = -3.25565818622400915405e-01,
                        P2 = 2.01212532134862925881e-01, P3 = -4.00555345006794114027e-02,
                        P4 = 7.91534994289814532176e-04, P5 = 3.47933107596021167570e-05,
                        Q1 = -2.40339491173441421878e+00, Q2 = 2.02094576023350569471e+00,
                        Q3 = -6.88283971605453293030e-01, Q4 = 7.70381505559019352791e-02;
    double p = z * (P0 + z * (P1 + z * (P2 + z * (P3 + z * (P4 + z * P5)))));
    double q = 1.0 + z * (Q1 + z * (Q2 + z * (Q3 + z * Q4)));
    return p / q;
}

double noxAsin(double x) {
    uint32_t hx = highWord(x);
    uint32_t ix = hx & 0x7fffffff;
    if (ix >= 0x3ff00000) {  // |x| >= 1, or NaN.
        if (((ix - 0x3ff00000) | lowWord(x)) == 0) return x * PIO2_HI + TWO_M120;
        return notANumber();
    }
    if (ix < 0x3fe00000) {  // |x| < 0.5
        if (ix < 0x3e500000 && ix >= 0x00100000) return x;
        return x + x * arcRatio(x * x);
    }
    // 0.5 <= |x| < 1.
    double z = (1.0 - fabs(x)) * 0.5;
    double s = sqrt(z);
    double r = arcRatio(z);
    if (ix >= 0x3fef3333) {  // |x| > 0.975
        x = PIO2_HI - (2.0 * (s + s * r) - PIO2_LO);
    } else {
        double f = withLowWord(s, 0);  // f + c = sqrt(z)
        double c = (z - f * f) / (s + f);
        x = 0.5 * PIO2_HI - (2.0 * s * r - (PIO2_LO - 2.0 * c) - (0.5 * PIO2_HI - 2.0 * f));
    }
    return hx >> 31 ? -x : x;
}

double noxAcos(double x) {
    uint32_t hx = highWord(x);
    uint32_t ix = hx & 0x7fffffff;
    if (ix >= 0x3ff00000) {  // |x| >= 1, or NaN.
        if (((ix - 0x3ff00000) | lowWord(x)) == 0) return hx >> 31 ? 2.0 * PIO2_HI + TWO_M120 : 0.0;
        return notANumber();
    }
    if (ix < 0x3fe00000) {                                // |x| < 0.5
        if (ix <= 0x3c600000) return PIO2_HI + TWO_M120;  // |x| < 2^-57
        return PIO2_HI - (x - (PIO2_LO - x * arcRatio(x * x)));
    }
    if (hx >> 31) {  // x < -0.5
        double z = (1.0 + x) * 0.5;
        double s = sqrt(z);
        double w = arcRatio(z) * s - PIO2_LO;
        return 2.0 * (PIO2_HI - (s + w));
    }
    // x > 0.5
    double z = (1.0 - x) * 0.5;
    double s = sqrt(z);
    double df = withLowWord(s, 0);
    double c = (z - df * df) / (s + df);
    double w = arcRatio(z) * s + c;
    return 2.0 * (df + w);
}

// ---------------------------------------------------------------------
// Arc tangent.

double noxAtan(double x) {
    static const double ATANHI[] = {4.63647609000806093515e-01, 7.85398163397448278999e-01,
                                    9.82793723247329054082e-01, 1.57079632679489655800e+00};
    static const double ATANLO[] = {2.26987774529616870924e-17, 3.06161699786838301793e-17,
                                    1.39033110312309984516e-17, 6.12323399573676603587e-17};
    static const double AT[] = {
        3.33333333333329318027e-01,  -1.99999999998764832476e-01, 1.42857142725034663711e-01,
        -1.11111104054623557880e-01, 9.09088713343650656196e-02,  -7.69187620504482999495e-02,
        6.66107313738753120669e-02,  -5.83357013379057348645e-02, 4.97687799461593236017e-02,
        -3.65315727442169155270e-02, 1.62858201153657823623e-02,
    };
    uint32_t ix = highWord(x);
    uint32_t sign = ix >> 31;
    ix &= 0x7fffffff;
    if (ix >= 0x44100000) {  // |x| >= 2^66, or NaN.
        if (x != x) return x;
        return sign ? -ATANHI[3] : ATANHI[3];
    }
    int id;
    if (ix < 0x3fdc0000) {              // |x| < 0.4375
        if (ix < 0x3e400000) return x;  // |x| < 2^-27
        id = -1;
    } else {
        x = fabs(x);
        if (ix < 0x3ff30000) {    // |x| < 1.1875
            if (ix < 0x3fe60000) {  // 7/16 <= |x| < 11/16
                id = 0;
                x = (2.0 * x - 1.0) / (2.0 + x);
            } else {  // 11/16 <= |x| < 19/16
                id = 1;
                x = (x - 1.0) / (x + 1.0);
            }
        } else if (ix < 0x40038000) {  // |x| < 2.4375
            id = 2;
            x = (x - 1.5) / (1.0 + 1.5 * x);
        } else {  // 2.4375 <= |x| < 2^66
            id = 3;
            x = -1.0 / x;
        }
    }
    double z = x * x;
    double w = z * z;
    // The sum of AT[i] z^(i+1), split into an odd and an even polynomial.
    double s1 = z * (AT[0] + w * (AT[2] + w * (AT[4] + w * (AT[6] + w * (AT[8] + w * AT[10])))));
    double s2 = w * (AT[1] + w * (AT[3] + w * (AT[5] + w * (AT[7] + w * AT[9]))));
    if (id < 0) return x - x * (s1 + s2);
    z = ATANHI[id] - (x * (s1 + s2) - ATANLO[id] - x);
    return sign ? -z : z;
}

double noxAtan2(double y, double x) {
    static const double PI = 3.1415926535897931160E+00, PI_LO = 1.2246467991473531772E-16;
    if (x != x || y != y) return x + y;
    uint32_t ix = highWord(x), lx = lowWord(x);
    uint32_t iy = highWord(y), ly = lowWord(y);
    if (((ix - 0x3ff00000) | lx) == 0) return noxAtan(y);  // x = 1
    uint32_t m = ((iy >> 31) & 1) | ((ix >> 30) & 2);      // 2 sign(x) + sign(y)
    ix &= 0x7fffffff;
    iy &= 0x7fffffff;
    if ((iy | ly) == 0) {  // y = 0
        switch (m) {
            case 0:
            case 1: return y;
            case 2: return PI;
            default: return -PI;
        }
    }
    if ((ix | lx) == 0) return m & 1 ? -PI / 2 : PI / 2;  // x = 0
    if (ix == 0x7ff00000) {                                 // x infinite
        if (iy == 0x7ff00000) {
            switch (m) {
                case 0: return PI / 4;
                case 1: return -PI / 4;
                case 2: return 3 * PI / 4;
                default: return -3 * PI / 4;
            }
        }
        switch (m) {
            case 0: return 0.0;
            case 1: return -0.0;
            case 2: return PI;
            default: return -PI;
        }
    }
    if (ix + (64u << 20) < iy || iy == 0x7ff00000) return m & 1 ? -PI / 2 : PI / 2;  // |y/x| > 2^64
    double z;
    if ((m & 2) && iy + (64u << 20) < ix) {
        z = 0.0;  // |y/x| < 2^-64, x < 0
    } else {
        z = noxAtan(fabs(y / x));
    }
    switch (m) {
        case 0: return z;
        case 1: return -z;
        case 2: return PI - (z - PI_LO);
        default: return (z - PI_LO) - PI;
    }
}

// ---------------------------------------------------------------------
// e^x.

double noxExp(double x) {
    static const double HALF[] = {0.5, -0.5};
    static const double LN2HI = 6.93147180369123816490e-01, LN2LO = 1.90821492927058770002e-10,
                        INVLN2 = 1.44269504088896338700e+00, P1 = 1.66666666666666019037e-01,
                        P2 = -2.77777777770155933842e-03, P3 = 6.61375632143793436117e-05,
                        P4 = -1.65339022054652515390e-06, P5 = 4.13813679705723846039e-08;
    uint32_t hx = highWord(x);
    int sign = (int)(hx >> 31);
    hx &= 0x7fffffff;
    if (hx >= 0x4086232b) {  // |x| >= 708.39..., or NaN.
        if (x != x) return x;
        if (x > 709.782712893383973096) return x * TWO_1023;  // Overflow.
        if (x < -745.13321910194110842) return 0.0;           // Underflow.
    }
    double hi, lo;
    int k;
    if (hx > 0x3fd62e42) {      // |x| > 0.5 ln2
        if (hx >= 0x3ff0a2b2) {  // |x| >= 1.5 ln2
            k = (int)(INVLN2 * x + HALF[sign]);
        } else {
            k = 1 - sign - sign;
        }
        hi = x - k * LN2HI;  // Exact here.
        lo = k * LN2LO;
        x = hi - lo;
    } else if (hx > 0x3e300000) {  // |x| > 2^-28
        k = 0;
        hi = x;
        lo = 0.0;
    } else {
        return 1.0 + x;
    }
    double xx = x * x;
    double c = x - xx * (P1 + xx * (P2 + xx * (P3 + xx * (P4 + xx * P5))));
    double y = 1.0 + (x * c / (2.0 - c) - lo + hi);
    return k == 0 ? y : scalbnOf(y, k);
}

// ---------------------------------------------------------------------
// The natural logarithm.

double noxLog(double x) {
    static const double LN2_HI = 6.93147180369123816490e-01, LN2_LO = 1.90821492927058770002e-10,
                        LG1 = 6.666666666666735130e-01, LG2 = 3.999999999940941908e-01,
                        LG3 = 2.857142874366239149e-01, LG4 = 2.222219843214978396e-01,
                        LG5 = 1.818357216161805012e-01, LG6 = 1.531383769920937332e-01,
                        LG7 = 1.479819860511658591e-01;
    uint64_t ui = bitsOf(x);
    uint32_t hx = (uint32_t)(ui >> 32);
    int k = 0;
    if (hx < 0x00100000 || (hx >> 31)) {
        if (ui << 1 == 0) return -1.0 / (x * x);  // log(+-0) = -infinity
        if (hx >> 31) return notANumber();  // log(negative) = NaN
        // A subnormal number, scaled up.
        k -= 54;
        x *= TWO_54;
        ui = bitsOf(x);
        hx = (uint32_t)(ui >> 32);
    } else if (hx >= 0x7ff00000) {
        return x;
    } else if (hx == 0x3ff00000 && ui << 32 == 0) {
        return 0.0;
    }
    // x into [sqrt(2)/2, sqrt(2)].
    hx += 0x3ff00000 - 0x3fe6a09e;
    k += (int)(hx >> 20) - 0x3ff;
    hx = (hx & 0x000fffff) + 0x3fe6a09e;
    ui = ((uint64_t)hx << 32) | (ui & 0xffffffff);
    x = fromBits(ui);
    double f = x - 1.0;
    double hfsq = 0.5 * f * f;
    double s = f / (2.0 + f);
    double z = s * s;
    double w = z * z;
    double t1 = w * (LG2 + w * (LG4 + w * LG6));
    double t2 = z * (LG1 + w * (LG3 + w * (LG5 + w * LG7)));
    double r = t2 + t1;
    double dk = k;
    return s * (hfsq + r) + dk * LN2_LO - hfsq + f + dk * LN2_HI;
}

// ---------------------------------------------------------------------
// x^y.

double noxPow(double x, double y) {
    static const double BP[] = {1.0, 1.5};
    static const double DP_H[] = {0.0, 5.84962487220764160156e-01};
    static const double DP_L[] = {0.0, 1.35003920212974897128e-08};
    static const double TWO53 = 9007199254740992.0, HUGE_ = 1.0e300, TINY = 1.0e-300,
                        L1 = 5.99999999999994648725e-01, L2 = 4.28571428578550184252e-01,
                        L3 = 3.33333329818377432918e-01, L4 = 2.72728123808534006489e-01,
                        L5 = 2.30660745775561754067e-01, L6 = 2.06975017800338417784e-01,
                        P1 = 1.66666666666666019037e-01, P2 = -2.77777777770155933842e-03,
                        P3 = 6.61375632143793436117e-05, P4 = -1.65339022054652515390e-06,
                        P5 = 4.13813679705723846039e-08, LG2 = 6.93147180559945286227e-01,
                        LG2_H = 6.93147182464599609375e-01, LG2_L = -1.90465429995776804525e-09,
                        OVT = 8.0085662595372944372e-017, CP = 9.61796693925975554329e-01,
                        CP_H = 9.61796700954437255859e-01, CP_L = -7.02846165095275826516e-09,
                        IVLN2 = 1.44269504088896338700e+00, IVLN2_H = 1.44269502162933349609e+00,
                        IVLN2_L = 1.92596299112661746887e-08;
    int32_t hx = (int32_t)highWord(x);
    uint32_t lx = lowWord(x);
    int32_t hy = (int32_t)highWord(y);
    uint32_t ly = lowWord(y);
    int32_t ix = hx & 0x7fffffff;
    int32_t iy = hy & 0x7fffffff;
    double t1, t2;

    if (((uint32_t)iy | ly) == 0) return 1.0;           // x^0 = 1, even for a NaN x.
    if (hx == 0x3ff00000 && lx == 0) return 1.0;        // 1^y = 1, even for a NaN y.
    if (ix > 0x7ff00000 || (ix == 0x7ff00000 && lx != 0) || iy > 0x7ff00000 || (iy == 0x7ff00000 && ly != 0)) {
        return x + y;  // NaN
    }

    // For x < 0, whether y is an integer: 0 not, 1 odd, 2 even.
    int yisint = 0;
    if (hx < 0) {
        if (iy >= 0x43400000) {
            yisint = 2;
        } else if (iy >= 0x3ff00000) {
            int k = (iy >> 20) - 0x3ff;  // The exponent.
            if (k > 20) {
                uint32_t j = ly >> (52 - k);
                if ((j << (52 - k)) == ly) yisint = 2 - (int)(j & 1);
            } else if (ly == 0) {
                uint32_t j = (uint32_t)iy >> (20 - k);
                if ((j << (20 - k)) == (uint32_t)iy) yisint = 2 - (int)(j & 1);
            }
        }
    }

    if (ly == 0) {  // A special y.
        if (iy == 0x7ff00000) {  // y is +-infinity.
            if (((ix - 0x3ff00000) | (int32_t)lx) == 0) return 1.0;  // (-1)^+-infinity
            if (ix >= 0x3ff00000) return hy >= 0 ? y : 0.0;        // (|x| > 1)^+-infinity
            return hy >= 0 ? 0.0 : -y;                              // (|x| < 1)^+-infinity
        }
        if (iy == 0x3ff00000) return hy >= 0 ? x : 1.0 / x;  // y is +-1
        if (hy == 0x40000000) return x * x;                  // y is 2
        if (hy == 0x3fe00000 && hx >= 0) return sqrt(x);     // y is 0.5, x >= +0
    }

    double ax = fabs(x);
    if (lx == 0 && (ix == 0x7ff00000 || ix == 0 || ix == 0x3ff00000)) {  // x is +-0, +-infinity, +-1
        double z = ax;
        if (hy < 0) z = 1.0 / z;
        if (hx < 0) {
            if (((ix - 0x3ff00000) | yisint) == 0) {
                z = notANumber();  // (-1)^non-integer is NaN
            } else if (yisint == 1) {
                z = -z;
            }
        }
        return z;
    }

    double s = 1.0;  // The sign of the result.
    if (hx < 0) {
        if (yisint == 0) return notANumber();  // (x < 0)^non-integer is NaN
        if (yisint == 1) s = -1.0;
    }

    if (iy > 0x41e00000) {  // |y| > 2^31
        if (iy > 0x43f00000) {  // |y| > 2^64: it must over- or underflow.
            if (ix <= 0x3fefffff) return hy < 0 ? HUGE_ * HUGE_ : TINY * TINY;
            return hy > 0 ? HUGE_ * HUGE_ : TINY * TINY;
        }
        if (ix < 0x3fefffff) return hy < 0 ? s * HUGE_ * HUGE_ : s * TINY * TINY;
        if (ix > 0x3ff00000) return hy > 0 ? s * HUGE_ * HUGE_ : s * TINY * TINY;
        // |1 - x| <= 2^-20: log(x) by x - x^2/2 + x^3/3 - x^4/4.
        double t = ax - 1.0;
        double w = (t * t) * (0.5 - t * (0.3333333333333333333333 - t * 0.25));
        double u = IVLN2_H * t;
        double v = t * IVLN2_L - w * IVLN2;
        t1 = withLowWord(u + v, 0);
        t2 = v - (t1 - u);
    } else {
        int n = 0;
        if (ix < 0x00100000) {  // A subnormal x.
            ax *= TWO53;
            n -= 53;
            ix = (int32_t)highWord(ax);
        }
        n += (ix >> 20) - 0x3ff;
        int32_t j = ix & 0x000fffff;
        int k;
        ix = j | 0x3ff00000;  // Normalized.
        if (j <= 0x3988E) {   // |x| < sqrt(3/2)
            k = 0;
        } else if (j < 0xBB67A) {  // |x| < sqrt(3)
            k = 1;
        } else {
            k = 0;
            n += 1;
            ix -= 0x00100000;
        }
        ax = withHighWord(ax, (uint32_t)ix);

        // ss = s_h + s_l = (x - 1) / (x + 1) or (x - 1.5) / (x + 1.5).
        double u = ax - BP[k];
        double v = 1.0 / (ax + BP[k]);
        double ss = u * v;
        double s_h = withLowWord(ss, 0);
        double t_h = withHighWord(0.0, (((uint32_t)ix >> 1) | 0x20000000) + 0x00080000 + ((uint32_t)k << 18));
        double t_l = ax - (t_h - BP[k]);
        double s_l = v * ((u - s_h * t_h) - s_h * t_l);

        // log(ax).
        double s2 = ss * ss;
        double r = s2 * s2 * (L1 + s2 * (L2 + s2 * (L3 + s2 * (L4 + s2 * (L5 + s2 * L6)))));
        r += s_l * (s_h + ss);
        s2 = s_h * s_h;
        t_h = withLowWord(3.0 + s2 + r, 0);
        t_l = r - ((t_h - 3.0) - s2);
        u = s_h * t_h;  // u + v = ss (1 + ...)
        v = s_l * t_h + t_l * ss;
        double p_h = withLowWord(u + v, 0);  // 2/(3 log2) (ss + ...)
        double p_l = v - (p_h - u);
        double z_h = CP_H * p_h;
        double z_l = CP_L * p_h + p_l * CP + DP_L[k];
        // log2(ax) = (ss + ...) 2/(3 log2) = n + dp_h + z_h + z_l
        double t = (double)n;
        t1 = withLowWord(((z_h + z_l) + DP_H[k]) + t, 0);
        t2 = z_l - (((t1 - t) - DP_H[k]) - z_h);
    }

    // (y1 + y2)(t1 + t2), y split into y1 + y2.
    double y1 = withLowWord(y, 0);
    double p_l = (y - y1) * t1 + y * t2;
    double p_h = y1 * t1;
    double z = p_l + p_h;
    int32_t j = (int32_t)highWord(z);
    int32_t i = (int32_t)lowWord(z);
    if (j >= 0x40900000) {  // z >= 1024
        if (((j - 0x40900000) | i) != 0) return s * HUGE_ * HUGE_;
        if (p_l + OVT > z - p_h) return s * HUGE_ * HUGE_;
    } else if ((j & 0x7fffffff) >= 0x4090cc00) {  // z <= -1075
        if ((((uint32_t)j - 0xc090cc00u) | (uint32_t)i) != 0) return s * TINY * TINY;
        if (p_l <= z - p_h) return s * TINY * TINY;
    }

    // 2^(p_h + p_l).
    i = j & 0x7fffffff;
    int k = (i >> 20) - 0x3ff;
    int32_t n = 0;
    if (i > 0x3fe00000) {  // |z| > 0.5: n = [z + 0.5]
        n = j + (0x00100000 >> (k + 1));
        k = ((n & 0x7fffffff) >> 20) - 0x3ff;  // The new k, for n.
        double t = withHighWord(0.0, (uint32_t)n & ~(0x000fffffu >> k));
        n = ((n & 0x000fffff) | 0x00100000) >> (20 - k);
        if (j < 0) n = -n;
        p_h -= t;
    }
    double t = withLowWord(p_l + p_h, 0);
    double u = t * LG2_H;
    double v = (p_l - (t - p_h)) * LG2 + t * LG2_L;
    z = u + v;
    double w = v - (z - u);
    t = z * z;
    t1 = z - t * (P1 + t * (P2 + t * (P3 + t * (P4 + t * P5))));
    double r = (z * t1) / (t1 - 2.0) - (w + z * w);
    z = 1.0 - (r - z);
    j = (int32_t)highWord(z);
    j += (int32_t)((uint32_t)n << 20);
    if ((j >> 20) <= 0) {
        z = scalbnOf(z, n);  // A subnormal result.
    } else {
        z = withHighWord(z, (uint32_t)j);
    }
    return s * z;
}
