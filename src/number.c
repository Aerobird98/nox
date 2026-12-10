/* Reading and writing numbers independently of the C locale.

   Reading switches the calling thread to a "C" locale object around
   strtod() (POSIX uselocale, which only that thread sees) where the C
   library's strtod() follows the locale (glibc, Apple, the BSDs), and
   uses _strtod_l() on Windows. The others (musl, Android's bionic,
   OpenBSD) have no locale with another decimal point, so their strtod()
   is already right. Not strtod_l() on glibc: it wants _GNU_SOURCE, which
   newer glibc headers answer with C11 _Generic macros.

   Writing has no portable snprintf_l() (glibc lacks one), so it formats
   with snprintf() and puts a '.' in place of whatever decimal point the
   locale wrote: a finite number formatted with %g or %f holds nothing but
   digits, a sign, an exponent and that one separator. */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
    #define _POSIX_C_SOURCE 200809L  // For newlocale and uselocale, under -std=c99.
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
    #define _DARWIN_C_SOURCE  // For the same in Apple's xlocale.h, under -std=c99.
#endif

#include "number.h"

#include <locale.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #include <windows.h>
    #define NUMBER_LOCALE 1
typedef _locale_t NumberLocale;
    #define NO_LOCALE           NULL
    #define newCLocale()        _create_locale(LC_NUMERIC, "C")
    #define freeCLocale(locale) _free_locale(locale)
#elif defined(__GLIBC__) || defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
    #if defined(__APPLE__) || defined(__FreeBSD__) || defined(__DragonFly__)
        #include <xlocale.h>
    #endif
    #define NUMBER_LOCALE 1
typedef locale_t NumberLocale;
    #define NO_LOCALE           ((locale_t)0)
    #define newCLocale()        newlocale(LC_NUMERIC_MASK, "C", (locale_t)0)
    #define freeCLocale(locale) freelocale(locale)
#else
    #define NUMBER_LOCALE 0
#endif

#if NUMBER_LOCALE
// Made on first use and kept for the life of the process. Two threads
// that race to make it each make one; the first one stored wins and the
// other is freed. Loads and stores are atomic, without a lock.
static NumberLocale cLocale = NO_LOCALE;

    #if defined(_WIN32)
static NumberLocale loadLocale(void) {
    return (NumberLocale)InterlockedCompareExchangePointer((PVOID volatile *)&cLocale, NULL, NULL);
}

static NumberLocale storeLocale(NumberLocale locale) {
    PVOID old = InterlockedCompareExchangePointer((PVOID volatile *)&cLocale, (PVOID)locale, NULL);
    return old == NULL ? locale : (NumberLocale)old;
}
    #else
static NumberLocale loadLocale(void) {
    return __atomic_load_n(&cLocale, __ATOMIC_ACQUIRE);
}

static NumberLocale storeLocale(NumberLocale locale) {
    NumberLocale expected = NO_LOCALE;
    if (__atomic_compare_exchange_n(&cLocale, &expected, locale, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return locale;
    }
    return expected;
}
    #endif

// The "C" locale, or NO_LOCALE if there is no memory to make it.
static NumberLocale getCLocale(void) {
    NumberLocale locale = loadLocale();
    if (locale != NO_LOCALE) {
        return locale;
    }
    locale = newCLocale();
    if (locale == NO_LOCALE) {
        return NO_LOCALE;
    }
    NumberLocale stored = storeLocale(locale);
    if (stored != locale) {
        freeCLocale(locale);
    }
    return stored;
}
#endif

double noxStringToNumber(const char *chars, char **end) {
#if NUMBER_LOCALE
    NumberLocale locale = getCLocale();
    #if defined(_WIN32)
    if (locale != NO_LOCALE) {
        return _strtod_l(chars, end, locale);
    }
    #else
    locale_t old = locale != NO_LOCALE ? uselocale(locale) : NO_LOCALE;
    if (old != NO_LOCALE) {
        double number = strtod(chars, end);
        uselocale(old);
        return number;
    }
    #endif
#endif
    return strtod(chars, end);  // Right unless out of memory under a foreign locale.
}

static bool isNumberChar(char c) {
    return (c >= '0' && c <= '9') || c == '-' || c == '+' || c == 'e' || c == 'E';
}

int noxFormatDouble(char *out, size_t size, char conversion, int precision, double number) {
    int length = conversion == 'f' ? snprintf(out, size, "%.*f", precision, number)
                                   : snprintf(out, size, "%.*g", precision, number);
    if (length < 0 || (size_t)length >= size) {
        return length;  // An error, or cut short: as snprintf says.
    }
    if (number - number != 0) {
        return length;  // NaN or an infinity: letters, and no decimal point.
    }

    // The decimal point, possibly several bytes ("\xd9\xab" in some
    // Arabic locales), is the only run of other bytes.
    int start = 0;
    while (start < length && isNumberChar(out[start])) {
        start++;
    }
    if (start == length || (out[start] == '.' && (start + 1 == length || isNumberChar(out[start + 1])))) {
        return length;
    }
    int stop = start;
    while (stop < length && !isNumberChar(out[stop])) {
        stop++;
    }
    out[start] = '.';
    memmove(out + start + 1, out + stop, (size_t)(length - stop) + 1);
    return length - (stop - start - 1);
}
