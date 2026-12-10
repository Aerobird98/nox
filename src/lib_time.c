/* The time module: the time of day, the calendar and a clock for measuring.
   Written on the public API alone, like a module an application adds. The
   C library has all of it but a clock finer than a second: that one comes
   from the system, where the system is one this file knows. */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
    #define _POSIX_C_SOURCE 200112L  // For clock_gettime and localtime_r, under -std=c99.
#endif
// A 64-bit time_t on 32-bit systems whose C library offers both (glibc
// 2.34 and later), so that dates before 1901 and after 2038 work there too.
#if !defined(_WIN32) && !defined(_TIME_BITS)
    #ifndef _FILE_OFFSET_BITS
        #define _FILE_OFFSET_BITS 64  // Which _TIME_BITS needs.
    #endif
    #define _TIME_BITS 64
#endif

#include <stdbool.h>
#include <time.h>

#ifdef _WIN32
    #define WIN32_LEAN_AND_MEAN
    #include <windows.h>
#elif defined(__unix__) || defined(__APPLE__)
    #include <unistd.h>
#endif

#include "nox.h"

// Seconds since 1970, with a fraction where the system tells one.
static double wallSeconds(void) {
#ifdef _WIN32
    FILETIME fileTime;
    ULARGE_INTEGER ticks;
    GetSystemTimeAsFileTime(&fileTime);
    ticks.LowPart = fileTime.dwLowDateTime;
    ticks.HighPart = fileTime.dwHighDateTime;
    // In units of 100 ns since 1601.
    return (double)ticks.QuadPart / 1e7 - 11644473600.0;
#elif defined(_POSIX_TIMERS) && _POSIX_TIMERS > 0 || defined(__APPLE__)
    struct timespec now;
    if (clock_gettime(CLOCK_REALTIME, &now) == 0) {
        return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
    }
    return (double)time(NULL);
#else
    return (double)time(NULL);
#endif
}

// Seconds on a clock that only goes forward, from a start of its own.
static double steadySeconds(void) {
#ifdef _WIN32
    LARGE_INTEGER frequency, counter;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart / (double)frequency.QuadPart;
#elif defined(_POSIX_MONOTONIC_CLOCK) && _POSIX_MONOTONIC_CLOCK >= 0 || defined(__APPLE__)
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
        return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
    }
    return (double)clock() / CLOCKS_PER_SEC;
#else
    return (double)clock() / CLOCKS_PER_SEC;  // Processor time: the best there is.
#endif
}

// now() is the time of day: seconds since the start of 1970 (UTC).
static int timeNow(NoxVM *vm, int argc) {
    (void)argc;
    nox_push_number(vm, wallSeconds());
    return 1;
}

// clock() is for measuring: seconds, counted from a moment of its own, on
// a clock that setting the time of day does not move.
static int timeClock(NoxVM *vm, int argc) {
    (void)argc;
    nox_push_number(vm, steadySeconds());
    return 1;
}

// The argument [arg], a time as now() gives it, or the present moment if
// it is left out. False, with an error reported, if it cannot be a time.
static bool checkTime(NoxVM *vm, int arg, time_t *result) {
    double seconds = nox_opt_number(vm, arg, wallSeconds());
    if (nox_has_error(vm)) {
        return false;
    }
    // Years 0 to 9999, which every C library can break down.
    if (!(seconds >= -62167219200.0 && seconds <= 253402300799.0)) {
        nox_error_kind(vm, "value", "Time out of range");
        return false;
    }
    double whole = seconds < 0 && seconds != (double)(long long)seconds ? (double)(long long)seconds - 1 : (double)(long long)seconds;
    *result = (time_t)whole;
    return true;
}

// Breaks [when] down into [fields], in local time or UTC. Not with
// gmtime() and localtime(): they share one buffer between all threads, and
// another VM in another thread may be using it.
static bool breakDown(NoxVM *vm, time_t when, bool utc, struct tm *fields) {
#ifdef _WIN32
    bool broken = (utc ? gmtime_s(fields, &when) : localtime_s(fields, &when)) == 0;
#else
    bool broken = (utc ? gmtime_r(&when, fields) : localtime_r(&when, fields)) != NULL;
#endif
    if (!broken) {
        nox_error_kind(vm, "value", "Time out of range");
        return false;
    }
    return true;
}

static void setNumber(NoxVM *vm, const char *name, double value) {
    nox_push_number(vm, value);
    nox_set_field(vm, -2, name);
}

static int pushDate(NoxVM *vm, bool utc) {
    time_t when;
    struct tm fields;
    if (!checkTime(vm, 1, &when) || !breakDown(vm, when, utc, &fields)) {
        return 0;
    }
    nox_new_map(vm);
    setNumber(vm, "year", fields.tm_year + 1900);
    setNumber(vm, "month", fields.tm_mon + 1);
    setNumber(vm, "day", fields.tm_mday);
    setNumber(vm, "hour", fields.tm_hour);
    setNumber(vm, "minute", fields.tm_min);
    setNumber(vm, "second", fields.tm_sec);
    setNumber(vm, "weekday", fields.tm_wday == 0 ? 7 : fields.tm_wday);
    setNumber(vm, "yearday", fields.tm_yday + 1);
    return 1;
}

// date(t) is the calendar date and the time of day of [t] (now, if left
// out) where the computer is: a map with year, month (1 to 12), day, hour,
// minute, second, weekday (1, Monday, to 7) and yearday (from 1).
static int timeDate(NoxVM *vm, int argc) {
    (void)argc;
    return pushDate(vm, false);
}

// utc(t) is the same in UTC.
static int timeUtc(NoxVM *vm, int argc) {
    (void)argc;
    return pushDate(vm, true);
}

// at(year, month, day, hour, minute, second) is the time, as now() gives
// it, of that local date; what is left out is the start of the day. Values
// out of range carry over: day 0 is the last day of the month before.
static int timeAt(NoxVM *vm, int argc) {
    (void)argc;
    struct tm fields;
    fields.tm_year = nox_check_integer(vm, 1) - 1900;
    fields.tm_mon = nox_check_integer(vm, 2) - 1;
    fields.tm_mday = nox_check_integer(vm, 3);
    fields.tm_hour = nox_opt_integer(vm, 4, 0);
    fields.tm_min = nox_opt_integer(vm, 5, 0);
    fields.tm_sec = nox_opt_integer(vm, 6, 0);
    fields.tm_wday = 0;
    fields.tm_yday = 0;
    fields.tm_isdst = -1;  // Let the library work out summer time.
    if (nox_has_error(vm)) {
        return 0;
    }
    if (fields.tm_year < -1900 || fields.tm_year > 8099) {
        return nox_error_kind(vm, "value", "Time out of range");
    }
    time_t when = mktime(&fields);
    if (when == (time_t)-1 && !(fields.tm_year == 69 || fields.tm_year == 70)) {
        return nox_error_kind(vm, "value", "Time out of range");
    }
    nox_push_number(vm, (double)when);
    return 1;
}

// format(pattern, t) writes the local date and time of [t] (now, if left
// out) the way [pattern] says, in the notation of C's strftime:
// format("%Y-%m-%d %H:%M:%S").
static int timeFormat(NoxVM *vm, int argc) {
    (void)argc;
    size_t length = 0;
    const char *pattern = nox_check_string(vm, 1, &length);
    time_t when;
    struct tm fields;
    if (pattern == NULL || !checkTime(vm, 2, &when) || !breakDown(vm, when, false, &fields)) {
        return 0;
    }
    // Only what every C library has had since C89: the rest is not the
    // same everywhere, and an unknown one stops the program on Windows.
    for (size_t i = 0; i < length; i++) {
        if (pattern[i] != '%') {
            continue;
        }
        char letter = pattern[++i];
        const char *known = "aAbBcdHIjmMpSUwWxXyYZ%";
        bool found = false;
        for (const char *k = known; *k != '\0' && letter != '\0'; k++) {
            found = found || *k == letter;
        }
        if (!found) {
            if (i >= length) {
                return nox_error_kind(vm, "value", "The pattern ends in the middle of '%%'");
            }
            return nox_error_kind(vm, "value", "Unknown time format '%%%c'", letter);
        }
    }
    if (length == 0) {
        nox_push_string(vm, "");
        return 1;
    }
    char buffer[512];
    size_t written = strftime(buffer, sizeof(buffer), pattern, &fields);
    if (written == 0) {
        // Too long, or a pattern that writes nothing (%p in some places).
        if (length > 64) {
            return nox_error_kind(vm, "value", "The formatted time is too long");
        }
        nox_push_string(vm, "");
        return 1;
    }
    nox_push_lstring(vm, buffer, written);
    return 1;
}

static const NoxFunction timeFunctions[] = {
    {"now", timeNow, 0, 0}, {"clock", timeClock, 0, 0}, {"date", timeDate, 0, 1}, {"utc", timeUtc, 0, 1}, {"at", timeAt, 3, 6}, {"format", timeFormat, 1, 2}, {NULL, NULL, 0, 0},
};

void nox_open_time(NoxVM *vm) {
    nox_new_library(vm, "time", timeFunctions);
    nox_register_module(vm, "time");
}
