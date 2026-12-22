/* The functions of numbers whose results C's library leaves to each
   system, worked out here the same on all (see fmath.h). The
   trigonometry is ported from Rust's libm 0.2.11 (MIT), itself a port of
   musl (MIT), whose functions come from FreeBSD's msun and Sun's fdlibm;
   e^x, log and x^y are musl's, from Arm's optimized routines (below): */

/* ====================================================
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
   restriction (the MIT License). */

/* The floating-point status flags (inexact, underflow) are not raised on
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

static double withLowWord(double x, uint32_t low) {
    return fromBits((bitsOf(x) & 0xffffffff00000000u) | low);
}

// Powers of two, written in decimal: C++98 (which must compile this file
// too) has no hexadecimal floating literals. Each is exact.
#define TWO_1023 8.98846567431158e+307
#define TWO_M969 2.004168360008973e-292
#define TWO_24 16777216.0
#define TWO_52 4503599627370496.0
#define TWO_1009 5.486124068793689e+303
#define TWO_M1022 2.2250738585072014e-308
#define TWO_M24 5.960464477539063e-08
#define TWO_M120 7.52316384526264e-37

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
// e^x, the natural logarithm and x^y: Arm's optimized routines (Copyright
// (c) 2018, Arm Limited, MIT), as musl has them, in their form without
// fused multiply-add. A table of 128 rows each: the logarithm and the
// exponential of x^y serve log and e^x too.

static const double LOG_LN2_HI = 0.6931471805598903, LOG_LN2_LO = 5.497923018708371e-14;
static const double LOG_POLY[] = {-0.5, -0.6666666666666679, 0.5000000000000007, 0.7999999995323976, -0.6666666663487739, -1.142909628459501, 1.0000415263675542};
static const struct { double invc, logc, logctail; } LOG_TABLE[] = {
    {1.4140625, -0.3464667673462145, 5.929407345889625e-15},
    {1.40625, -0.34092658697056777, -2.544157440035963e-14},
    {1.3984375, -0.3353555419211034, -3.443525940775045e-14},
    {1.390625, -0.3297532863724655, -2.500123826022799e-15},
    {1.3828125, -0.32411946865420305, -8.929337133850617e-15},
    {1.375, -0.31845373111855224, 1.7625431312172662e-14},
    {1.3671875, -0.31275571000389846, 1.5688303180062087e-15},
    {1.359375, -0.3070250352949415, 2.9655274673691784e-14},
    {1.3515625, -0.3012613305781997, 3.7923164802093147e-14},
    {1.34375, -0.2954642128938758, 3.993416384387844e-14},
    {1.3359375, -0.28963329258306203, 1.9352855826489123e-14},
    {1.3359375, -0.28963329258306203, 1.9352855826489123e-14},
    {1.328125, -0.28376817313062475, -1.9852665484979036e-14},
    {1.3203125, -0.27786845100342816, -2.814323765595281e-14},
    {1.3125, -0.2719337154836694, 2.7643769993528702e-14},
    {1.3046875, -0.2659635484970977, -4.025092402293806e-14},
    {1.296875, -0.25995752443691345, -1.2621729398885316e-14},
    {1.2890625, -0.25391520998095984, -3.600176732637335e-15},
    {1.2890625, -0.25391520998095984, -3.600176732637335e-15},
    {1.28125, -0.2478361639045943, 1.3029797173308663e-14},
    {1.2734375, -0.2417199368871934, 4.8230289429940886e-14},
    {1.265625, -0.23556607131274632, -2.0592242769647135e-14},
    {1.2578125, -0.22937410106487732, 3.149265065191484e-14},
    {1.25, -0.22314355131425145, 4.169796584527195e-14},
    {1.25, -0.22314355131425145, 4.169796584527195e-14},
    {1.2421875, -0.21687393830063684, 2.2477465222466186e-14},
    {1.234375, -0.21056476910735, 3.6507188831790577e-16},
    {1.2265625, -0.2042155414286526, -3.827767260205414e-14},
    {1.2265625, -0.2042155414286526, -3.827767260205414e-14},
    {1.21875, -0.19782574332987224, -4.7641388950792196e-14},
    {1.2109375, -0.19139485299967873, 4.9278276214647115e-14},
    {1.203125, -0.18492233849406148, 4.9485167661250996e-14},
    {1.203125, -0.18492233849406148, 4.9485167661250996e-14},
    {1.1953125, -0.1784076574728033, -1.5003333854266542e-14},
    {1.1875, -0.17185025692663203, -2.7194441649495324e-14},
    {1.1875, -0.17185025692663203, -2.7194441649495324e-14},
    {1.1796875, -0.1652495728952772, -2.99659267292569e-14},
    {1.171875, -0.15860503017665906, 2.0472357800461955e-14},
    {1.171875, -0.15860503017665906, 2.0472357800461955e-14},
    {1.1640625, -0.15191604202584585, 3.879296723063646e-15},
    {1.15625, -0.1451820098444614, -3.6506824353335045e-14},
    {1.1484375, -0.13840232285906495, -5.4183331379008994e-14},
    {1.1484375, -0.13840232285906495, -5.4183331379008994e-14},
    {1.140625, -0.131576357788731, 1.1729485484531301e-14},
    {1.140625, -0.131576357788731, 1.1729485484531301e-14},
    {1.1328125, -0.12470347850091912, -3.811763084710266e-14},
    {1.125, -0.11778303565643, 4.654729747598445e-14},
    {1.125, -0.11778303565643, 4.654729747598445e-14},
    {1.1171875, -0.11081436634026431, -2.5799991283069902e-14},
    {1.109375, -0.10379679368168127, 3.7700471749674615e-14},
    {1.109375, -0.10379679368168127, 3.7700471749674615e-14},
    {1.1015625, -0.09672962645856842, 1.7306161136093256e-14},
    {1.1015625, -0.09672962645856842, 1.7306161136093256e-14},
    {1.09375, -0.089612158689647, -4.012913552726574e-14},
    {1.0859375, -0.08244366921110213, 2.7541708360737882e-14},
    {1.0859375, -0.08244366921110213, 2.7541708360737882e-14},
    {1.078125, -0.07522342123763792, 5.0396178134370583e-14},
    {1.078125, -0.07522342123763792, 5.0396178134370583e-14},
    {1.0703125, -0.06795066190852594, 1.8195060030168815e-14},
    {1.0625, -0.06062462181648698, 5.213620639136504e-14},
    {1.0625, -0.06062462181648698, 5.213620639136504e-14},
    {1.0546875, -0.053244514518837605, 2.532168943117445e-14},
    {1.0546875, -0.053244514518837605, 2.532168943117445e-14},
    {1.046875, -0.045809536031242715, -5.148849572685811e-14},
    {1.046875, -0.045809536031242715, -5.148849572685811e-14},
    {1.0390625, -0.038318864302141264, 4.6652946995830086e-15},
    {1.0390625, -0.038318864302141264, 4.6652946995830086e-15},
    {1.03125, -0.03077165866670839, -4.529814257790929e-14},
    {1.03125, -0.03077165866670839, -4.529814257790929e-14},
    {1.0234375, -0.023167059281490765, -4.361324067851568e-14},
    {1.015625, -0.015504186535963527, -1.7274567499706107e-15},
    {1.015625, -0.015504186535963527, -1.7274567499706107e-15},
    {1.0078125, -0.0077821404420319595, -2.298941004620351e-14},
    {1.0078125, -0.0077821404420319595, -2.298941004620351e-14},
    {1.0, 0.0, 0.0},
    {1.0, 0.0, 0.0},
    {0.9921875, 0.007843177461040796, -1.4902732911301337e-14},
    {0.984375, 0.01574835696817445, -3.527980389655325e-14},
    {0.9765625, 0.023716526617363343, -4.730054772033249e-14},
    {0.96875, 0.03174869831457272, 7.580310369375161e-15},
    {0.9609375, 0.039845908547249564, -4.9893776716773285e-14},
    {0.953125, 0.048009219186383234, -2.262629393030674e-14},
    {0.9453125, 0.056239718322899535, -2.345674491018699e-14},
    {0.94140625, 0.06038051098892083, -1.3352588834854848e-14},
    {0.93359375, 0.06871389254808946, -3.765296820388875e-14},
    {0.92578125, 0.07711730334438016, 5.1128335719851986e-14},
    {0.91796875, 0.08559193033545398, -5.046674438470119e-14},
    {0.9140625, 0.08985632912185793, 3.1218748807418837e-15},
    {0.90625, 0.09844007281321865, 3.3871241029241416e-14},
    {0.8984375, 0.10709813555638448, -1.7376727386423858e-14},
    {0.89453125, 0.11145544092528326, 3.957125899799804e-14},
    {0.88671875, 0.12022742699821265, -5.2849453521890294e-14},
    {0.8828125, 0.12464244520731427, -3.767012502308738e-14},
    {0.875, 0.13353139262449076, 3.1859736349078334e-14},
    {0.87109375, 0.13800567301939282, 5.0900642926060466e-14},
    {0.86328125, 0.14701474296180095, 8.710783796122478e-15},
    {0.859375, 0.15154989812720032, 6.157896229122976e-16},
    {0.8515625, 0.16068238169043525, 3.821577743916796e-14},
    {0.84765625, 0.16528009093906348, 3.9440046718453496e-14},
    {0.83984375, 0.17453941635187675, 2.2924522154618074e-14},
    {0.8359375, 0.17920142945774842, -3.742530094732263e-14},
    {0.83203125, 0.18388527877016259, -2.5223102140407338e-14},
    {0.82421875, 0.1933193110035063, -1.0320443688698849e-14},
    {0.8203125, 0.19806991376208316, 1.0634128304268335e-14},
    {0.8125, 0.20763936477828793, -4.3425422595242564e-14},
    {0.80859375, 0.21245865121420593, -1.2527395755711364e-14},
    {0.8046875, 0.21730127569003344, -5.204008743405884e-14},
    {0.80078125, 0.22216746534115828, -3.979844515951702e-15},
    {0.79296875, 0.2319714654378231, -4.7955860343296286e-14},
    {0.7890625, 0.2369097470783572, 5.015686013791602e-16},
    {0.78515625, 0.24187253642048745, -7.252318953240293e-16},
    {0.78125, 0.2468600779315011, 2.4688324156011588e-14},
    {0.7734375, 0.2569104137850218, 5.465121253624792e-15},
    {0.76953125, 0.26197371574153294, 4.102651071698446e-14},
    {0.765625, 0.2670627852490952, -4.996736502345936e-14},
    {0.76171875, 0.27217788591576664, 4.903580708156347e-14},
    {0.7578125, 0.27731928541618345, 5.089628039500759e-14},
    {0.75390625, 0.28248725557466514, 1.1782016386565151e-14},
    {0.74609375, 0.29290401643288533, 4.727452940514406e-14},
    {0.7421875, 0.29815337231912054, -4.4204083338755686e-14},
    {0.73828125, 0.3034304294199046, 1.548345993498083e-14},
    {0.734375, 0.30873548164959175, 2.1522127491642888e-14},
    {0.73046875, 0.3140688276249648, 1.1054030169005386e-14},
    {0.7265625, 0.31943077076641657, -5.534326352070679e-14},
    {0.72265625, 0.3248216194012912, -5.351646604259541e-14},
    {0.71875, 0.33024168687052224, 5.4612144489920215e-14},
    {0.71484375, 0.3356912916381134, 2.8136969901227338e-14},
    {0.7109375, 0.3411707574027787, -1.156568624616423e-14},
};
static const double EXP_INV_LN2_N = 184.6649652337873, EXP_SHIFT = 6755399441055744.0, EXP_NEG_LN2_HI_N = -0.005415212348111709, EXP_NEG_LN2_LO_N = -1.2864023111638346e-14;
static const double EXP_POLY[] = {0.49999999999996786, 0.16666666666665886, 0.0416666808410674, 0.008333335853059549};
static const uint64_t EXP_TABLE[] = {
    0x0000000000000000u, 0x3ff0000000000000u,
    0x3c9b3b4f1a88bf6eu, 0x3feff63da9fb3335u,
    0xbc7160139cd8dc5du, 0x3fefec9a3e778061u,
    0xbc905e7a108766d1u, 0x3fefe315e86e7f85u,
    0x3c8cd2523567f613u, 0x3fefd9b0d3158574u,
    0xbc8bce8023f98efau, 0x3fefd06b29ddf6deu,
    0x3c60f74e61e6c861u, 0x3fefc74518759bc8u,
    0x3c90a3e45b33d399u, 0x3fefbe3ecac6f383u,
    0x3c979aa65d837b6du, 0x3fefb5586cf9890fu,
    0x3c8eb51a92fdeffcu, 0x3fefac922b7247f7u,
    0x3c3ebe3d702f9cd1u, 0x3fefa3ec32d3d1a2u,
    0xbc6a033489906e0bu, 0x3fef9b66affed31bu,
    0xbc9556522a2fbd0eu, 0x3fef9301d0125b51u,
    0xbc5080ef8c4eea55u, 0x3fef8abdc06c31ccu,
    0xbc91c923b9d5f416u, 0x3fef829aaea92de0u,
    0x3c80d3e3e95c55afu, 0x3fef7a98c8a58e51u,
    0xbc801b15eaa59348u, 0x3fef72b83c7d517bu,
    0xbc8f1ff055de323du, 0x3fef6af9388c8deau,
    0x3c8b898c3f1353bfu, 0x3fef635beb6fcb75u,
    0xbc96d99c7611eb26u, 0x3fef5be084045cd4u,
    0x3c9aecf73e3a2f60u, 0x3fef54873168b9aau,
    0xbc8fe782cb86389du, 0x3fef4d5022fcd91du,
    0x3c8a6f4144a6c38du, 0x3fef463b88628cd6u,
    0x3c807a05b0e4047du, 0x3fef3f49917ddc96u,
    0x3c968efde3a8a894u, 0x3fef387a6e756238u,
    0x3c875e18f274487du, 0x3fef31ce4fb2a63fu,
    0x3c80472b981fe7f2u, 0x3fef2b4565e27cddu,
    0xbc96b87b3f71085eu, 0x3fef24dfe1f56381u,
    0x3c82f7e16d09ab31u, 0x3fef1e9df51fdee1u,
    0xbc3d219b1a6fbffau, 0x3fef187fd0dad990u,
    0x3c8b3782720c0ab4u, 0x3fef1285a6e4030bu,
    0x3c6e149289cecb8fu, 0x3fef0cafa93e2f56u,
    0x3c834d754db0abb6u, 0x3fef06fe0a31b715u,
    0x3c864201e2ac744cu, 0x3fef0170fc4cd831u,
    0x3c8fdd395dd3f84au, 0x3feefc08b26416ffu,
    0xbc86a3803b8e5b04u, 0x3feef6c55f929ff1u,
    0xbc924aedcc4b5068u, 0x3feef1a7373aa9cbu,
    0xbc9907f81b512d8eu, 0x3feeecae6d05d866u,
    0xbc71d1e83e9436d2u, 0x3feee7db34e59ff7u,
    0xbc991919b3ce1b15u, 0x3feee32dc313a8e5u,
    0x3c859f48a72a4c6du, 0x3feedea64c123422u,
    0xbc9312607a28698au, 0x3feeda4504ac801cu,
    0xbc58a78f4817895bu, 0x3feed60a21f72e2au,
    0xbc7c2c9b67499a1bu, 0x3feed1f5d950a897u,
    0x3c4363ed60c2ac11u, 0x3feece086061892du,
    0x3c9666093b0664efu, 0x3feeca41ed1d0057u,
    0x3c6ecce1daa10379u, 0x3feec6a2b5c13cd0u,
    0x3c93ff8e3f0f1230u, 0x3feec32af0d7d3deu,
    0x3c7690cebb7aafb0u, 0x3feebfdad5362a27u,
    0x3c931dbdeb54e077u, 0x3feebcb299fddd0du,
    0xbc8f94340071a38eu, 0x3feeb9b2769d2ca7u,
    0xbc87deccdc93a349u, 0x3feeb6daa2cf6642u,
    0xbc78dec6bd0f385fu, 0x3feeb42b569d4f82u,
    0xbc861246ec7b5cf6u, 0x3feeb1a4ca5d920fu,
    0x3c93350518fdd78eu, 0x3feeaf4736b527dau,
    0x3c7b98b72f8a9b05u, 0x3feead12d497c7fdu,
    0x3c9063e1e21c5409u, 0x3feeab07dd485429u,
    0x3c34c7855019c6eau, 0x3feea9268a5946b7u,
    0x3c9432e62b64c035u, 0x3feea76f15ad2148u,
    0xbc8ce44a6199769fu, 0x3feea5e1b976dc09u,
    0xbc8c33c53bef4da8u, 0x3feea47eb03a5585u,
    0xbc845378892be9aeu, 0x3feea34634ccc320u,
    0xbc93cedd78565858u, 0x3feea23882552225u,
    0x3c5710aa807e1964u, 0x3feea155d44ca973u,
    0xbc93b3efbf5e2228u, 0x3feea09e667f3bcdu,
    0xbc6a12ad8734b982u, 0x3feea012750bdabfu,
    0xbc6367efb86da9eeu, 0x3fee9fb23c651a2fu,
    0xbc80dc3d54e08851u, 0x3fee9f7df9519484u,
    0xbc781f647e5a3ecfu, 0x3fee9f75e8ec5f74u,
    0xbc86ee4ac08b7db0u, 0x3fee9f9a48a58174u,
    0xbc8619321e55e68au, 0x3fee9feb564267c9u,
    0x3c909ccb5e09d4d3u, 0x3feea0694fde5d3fu,
    0xbc7b32dcb94da51du, 0x3feea11473eb0187u,
    0x3c94ecfd5467c06bu, 0x3feea1ed0130c132u,
    0x3c65ebe1abd66c55u, 0x3feea2f336cf4e62u,
    0xbc88a1c52fb3cf42u, 0x3feea427543e1a12u,
    0xbc9369b6f13b3734u, 0x3feea589994cce13u,
    0xbc805e843a19ff1eu, 0x3feea71a4623c7adu,
    0xbc94d450d872576eu, 0x3feea8d99b4492edu,
    0x3c90ad675b0e8a00u, 0x3feeaac7d98a6699u,
    0x3c8db72fc1f0eab4u, 0x3feeace5422aa0dbu,
    0xbc65b6609cc5e7ffu, 0x3feeaf3216b5448cu,
    0x3c7bf68359f35f44u, 0x3feeb1ae99157736u,
    0xbc93091fa71e3d83u, 0x3feeb45b0b91ffc6u,
    0xbc5da9b88b6c1e29u, 0x3feeb737b0cdc5e5u,
    0xbc6c23f97c90b959u, 0x3feeba44cbc8520fu,
    0xbc92434322f4f9aau, 0x3feebd829fde4e50u,
    0xbc85ca6cd7668e4bu, 0x3feec0f170ca07bau,
    0x3c71affc2b91ce27u, 0x3feec49182a3f090u,
    0x3c6dd235e10a73bbu, 0x3feec86319e32323u,
    0xbc87c50422622263u, 0x3feecc667b5de565u,
    0x3c8b1c86e3e231d5u, 0x3feed09bec4a2d33u,
    0xbc91bbd1d3bcbb15u, 0x3feed503b23e255du,
    0x3c90cc319cee31d2u, 0x3feed99e1330b358u,
    0x3c8469846e735ab3u, 0x3feede6b5579fdbfu,
    0xbc82dfcd978e9db4u, 0x3feee36bbfd3f37au,
    0x3c8c1a7792cb3387u, 0x3feee89f995ad3adu,
    0xbc907b8f4ad1d9fau, 0x3feeee07298db666u,
    0xbc55c3d956dcaebau, 0x3feef3a2b84f15fbu,
    0xbc90a40e3da6f640u, 0x3feef9728de5593au,
    0xbc68d6f438ad9334u, 0x3feeff76f2fb5e47u,
    0xbc91eee26b588a35u, 0x3fef05b030a1064au,
    0x3c74ffd70a5fddcdu, 0x3fef0c1e904bc1d2u,
    0xbc91bdfbfa9298acu, 0x3fef12c25bd71e09u,
    0x3c736eae30af0cb3u, 0x3fef199bdd85529cu,
    0x3c8ee3325c9ffd94u, 0x3fef20ab5fffd07au,
    0x3c84e08fd10959acu, 0x3fef27f12e57d14bu,
    0x3c63cdaf384e1a67u, 0x3fef2f6d9406e7b5u,
    0x3c676b2c6c921968u, 0x3fef3720dcef9069u,
    0xbc808a1883ccb5d2u, 0x3fef3f0b555dc3fau,
    0xbc8fad5d3ffffa6fu, 0x3fef472d4a07897cu,
    0xbc900dae3875a949u, 0x3fef4f87080d89f2u,
    0x3c74a385a63d07a7u, 0x3fef5818dcfba487u,
    0xbc82919e2040220fu, 0x3fef60e316c98398u,
    0x3c8e5a50d5c192acu, 0x3fef69e603db3285u,
    0x3c843a59ac016b4bu, 0x3fef7321f301b460u,
    0xbc82d52107b43e1fu, 0x3fef7c97337b9b5fu,
    0xbc892ab93b470dc9u, 0x3fef864614f5a129u,
    0x3c74b604603a88d3u, 0x3fef902ee78b3ff6u,
    0x3c83c5ec519d7271u, 0x3fef9a51fbc74c83u,
    0xbc8ff7128fd391f0u, 0x3fefa4afa2a490dau,
    0xbc8dae98e223747du, 0x3fefaf482d8e67f1u,
    0x3c8ec3bc41aa2008u, 0x3fefba1bee615a27u,
    0x3c842b94c3a9eb32u, 0x3fefc52b376bba97u,
    0x3c8a64a931d185eeu, 0x3fefd0765b6e4540u,
    0xbc8e37bae43be3edu, 0x3fefdbfdad9cbe14u,
    0x3c77893b4d91cd9du, 0x3fefe7c1819e90d8u,
    0x3c5305c14160cc89u, 0x3feff3c22b8f71f1u,
};


// The sign and exponent bits of x.
static uint32_t top12(double x) {
    return (uint32_t)(bitsOf(x) >> 52);
}

// The results too large or too small for a double, of the given sign.
static double overflowOf(uint32_t negative) {
    return fromBits(negative ? 0xfff0000000000000u : 0x7ff0000000000000u);
}

static double underflowOf(uint32_t negative) {
    return fromBits(negative ? 0x8000000000000000u : 0);
}

// log(x) as its rounded result plus *tail, about 15 bits more. ix is the
// bits of x, a subnormal x normalized with the sign bit for its exponent.
static double logInline(uint64_t ix, double *tail) {
    // x = 2^k z, z in [OFF, 2 OFF) split into 128 ranges around a c each:
    // log(x) = k ln2 + log(c) + log1p(z/c - 1).
    uint64_t tmp = ix - 0x3fe6955500000000u;
    int i = (int)((tmp >> 45) % 128);
    int k = (int)((int64_t)tmp >> 52);  // An arithmetic shift.
    uint64_t iz = ix - (tmp & ((uint64_t)0xfff << 52));
    double z = fromBits(iz), kd = (double)k;
    double invc = LOG_TABLE[i].invc, logc = LOG_TABLE[i].logc, logctail = LOG_TABLE[i].logctail;

    // z split so that rhi, rlo and rhi * rhi are exact and |rlo| <= |r|.
    double zhi = fromBits((iz + ((uint64_t)1 << 31)) & ~(uint64_t)0xffffffffu);
    double zlo = z - zhi;
    double rhi = zhi * invc - 1.0;
    double rlo = zlo * invc;
    double r = rhi + rlo;

    // k ln2 + log(c) + r.
    double t1 = kd * LOG_LN2_HI + logc;
    double t2 = t1 + r;
    double lo1 = kd * LOG_LN2_LO + logctail;
    double lo2 = t1 - t2 + r;

    // + A[0] r^2, A[0] = -0.5.
    double ar = LOG_POLY[0] * r;
    double ar2 = r * ar;
    double ar3 = r * ar2;
    double arhi = LOG_POLY[0] * rhi;
    double arhi2 = rhi * arhi;
    double hi = t2 + arhi2;
    double lo3 = rlo * (ar + arhi);
    double lo4 = t2 - hi + arhi2;

    // log1p(r) - r - A[0] r^2.
    const double *a = LOG_POLY;
    double p = ar3 * (a[1] + r * a[2] + ar2 * (a[3] + r * a[4] + ar2 * (a[5] + r * a[6])));
    double lo = lo1 + lo2 + lo3 + lo4 + p;
    double y = hi + lo;
    *tail = hi - y + lo;
    return y;
}

// scale (1 + tmp) for a result that may over- or underflow; sbits are the
// bits of scale, its exponent maybe overflown into the sign bit, ki the k
// of the reduction (positive: may overflow).
static double expSpecial(double tmp, uint64_t sbits, uint64_t ki) {
    if ((ki & 0x80000000u) == 0) {
        // k > 0: the exponent of scale may have overflown by <= 460.
        sbits -= (uint64_t)1009 << 52;
        double scale = fromBits(sbits);
        return TWO_1009 * (scale + scale * tmp);
    }
    // k < 0: care in the subnormal range.
    sbits += (uint64_t)1022 << 52;
    double scale = fromBits(sbits);  // Signed.
    double y = scale + scale * tmp;
    if (fabs(y) < 1.0) {
        // Round y to its precision before scaling it into the subnormal
        // range, so that it does not round twice.
        double one = y < 0.0 ? -1.0 : 1.0;
        double lo = scale - y + scale * tmp;
        double hi = one + y;
        lo = one - hi + y + lo;
        y = (hi + lo) - one;
        if (y == 0.0) y = fromBits(sbits & 0x8000000000000000u);  // The sign of 0.
    }
    return TWO_M1022 * y;
}

// sign e^(x + xtail), |xtail| < 2^-15 and |xtail| <= |x|; the sign is -1 if
// negative is 1.
static double expInline(double x, double xtail, uint32_t negative) {
    uint32_t abstop = top12(x) & 0x7ff;
    if (abstop - 0x3c9 >= 0x408 - 0x3c9) {  // |x| < 2^-54 or >= 512
        if (abstop - 0x3c9 >= 0x80000000u) {  // Tiny: e^x = 1 + x.
            double one = 1.0 + x;
            return negative ? -one : one;
        }
        if (abstop >= 0x409) {  // |x| >= 1024 (infinity and NaN are not here)
            return bitsOf(x) >> 63 ? underflowOf(negative) : overflowOf(negative);
        }
        abstop = 0;  // A large x, below.
    }

    // e^x = 2^(k/128) e^r, x = k ln2/128 + r, r in [-ln2/256, ln2/256].
    double kd = EXP_INV_LN2_N * x + EXP_SHIFT;
    uint64_t ki = bitsOf(kd);
    kd -= EXP_SHIFT;
    double r = x + kd * EXP_NEG_LN2_HI_N + kd * EXP_NEG_LN2_LO_N;
    r += xtail;
    // 2^(k/128) ~ scale (1 + tail).
    uint64_t idx = 2 * (ki % 128);
    uint64_t top = (ki + ((uint64_t)negative << 18)) << 45;
    double tail = fromBits(EXP_TABLE[idx]);
    uint64_t sbits = EXP_TABLE[idx + 1] + top;  // Scale while -1023*128 < k < 1024*128.
    // e^x ~ scale + scale (tail + e^r - 1).
    double r2 = r * r;
    const double *c = EXP_POLY;
    double tmp = tail + r + r2 * (c[0] + r * c[1]) + r2 * r2 * (c[2] + r * c[3]);
    if (abstop == 0) return expSpecial(tmp, sbits, ki);
    double scale = fromBits(sbits);
    return scale + scale * tmp;
}

double noxExp(double x) {
    if ((top12(x) & 0x7ff) == 0x7ff) {  // Infinity or NaN.
        return bitsOf(x) == 0xfff0000000000000u ? 0.0 : x + x;
    }
    return expInline(x, 0.0, 0);
}

double noxLog(double x) {
    uint64_t ix = bitsOf(x);
    uint32_t top = top12(x);
    if (top - 0x001 >= 0x7ff - 0x001) {  // Below 2^-1022, negative, infinity or NaN.
        if (ix << 1 == 0) return overflowOf(1);  // log(+-0) = -infinity
        if (ix == 0x7ff0000000000000u) return x;  // log(infinity)
        if ((top & 0x800) || (top & 0x7ff) == 0x7ff) return notANumber();
        // A subnormal number, normalized.
        ix = bitsOf(x * TWO_52) - ((uint64_t)52 << 52);
    }
    double tail;
    return logInline(ix, &tail);
}

// 0 if the bits iy of a finite, non-zero y are no integer, 1 if an odd
// one, 2 if an even one.
static int integerKind(uint64_t iy) {
    int e = (int)(iy >> 52 & 0x7ff);
    if (e < 0x3ff) return 0;
    if (e > 0x3ff + 52) return 2;
    if (iy & (((uint64_t)1 << (0x3ff + 52 - e)) - 1)) return 0;
    if (iy & ((uint64_t)1 << (0x3ff + 52 - e))) return 1;
    return 2;
}

// Whether i are the bits of 0, infinity or NaN.
static int zeroInfinityOrNan(uint64_t i) {
    return 2 * i - 1 >= 2 * (uint64_t)0x7ff0000000000000u - 1;
}

double noxPow(double x, double y) {
    uint32_t negative = 0;
    uint64_t ix = bitsOf(x), iy = bitsOf(y);
    uint32_t topx = top12(x), topy = top12(y);
    uint32_t ey = topy & 0x7ff;  // The exponent of y.
    int extremeY = ey < 0x3be || ey >= 0x43e;
    if (topx - 0x001 >= 0x7ff - 0x001 || extremeY) {
        // x < 2^-1022, negative, infinity or NaN; or |y| < 2^-65, >= 2^63
        // or NaN (x^y is then 1, 0 or infinity).
        if (zeroInfinityOrNan(iy)) {
            if (2 * iy == 0) return 1.0;
            if (ix == 0x3ff0000000000000u) return 1.0;
            if (2 * ix > 2 * (uint64_t)0x7ff0000000000000u || 2 * iy > 2 * (uint64_t)0x7ff0000000000000u) return x + y;
            if (2 * ix == 2 * (uint64_t)0x3ff0000000000000u) return 1.0;
            if ((2 * ix < 2 * (uint64_t)0x3ff0000000000000u) == !(iy >> 63)) return 0.0;  // |x| < 1 and y = inf, or |x| > 1 and y = -inf
            return y * y;
        }
        if (zeroInfinityOrNan(ix)) {
            double x2 = x * x;
            if (ix >> 63 && integerKind(iy) == 1) x2 = -x2;
            return iy >> 63 ? 1 / x2 : x2;
        }
        // x and y are finite and not 0.
        if (ix >> 63) {
            int kind = integerKind(iy);
            if (kind == 0) return notANumber();  // (x < 0)^non-integer
            if (kind == 1) negative = 1;
            ix &= 0x7fffffffffffffffu;
            topx &= 0x7ff;
        }
        if (extremeY) {
            if (ix == 0x3ff0000000000000u) return 1.0;
            if (ey < 0x3be) {  // |y| < 2^-65: x^y = 1 + y log(x).
                return ix > 0x3ff0000000000000u ? 1.0 + y : 1.0 - y;
            }
            return (ix > 0x3ff0000000000000u) == (topy < 0x800) ? overflowOf(0) : underflowOf(0);
        }
        if (topx == 0) {  // A subnormal x, normalized.
            ix = bitsOf(x * TWO_52) & 0x7fffffffffffffffu;
            ix -= (uint64_t)52 << 52;
        }
    }

    double lo;
    double hi = logInline(ix, &lo);
    // y (hi + lo) as ehi + elo.
    double yhi = fromBits(iy & ~(uint64_t)0x7ffffff);
    double ylo = y - yhi;
    double lhi = fromBits(bitsOf(hi) & ~(uint64_t)0x7ffffff);
    double llo = hi - lhi + lo;
    double ehi = yhi * lhi;
    double elo = ylo * lhi + y * llo;  // |elo| < |ehi| 2^-25
    return expInline(ehi, elo, negative);
}
