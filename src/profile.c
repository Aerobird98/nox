/* The profiler: where a script's time goes. It is the hook of
   nox_set_hook, so it sees every statement mark of the scripts compiled in
   debug mode: the time from one mark to the next is spent at the first
   one, in its line and its function (self time). Every millisecond it also
   looks down the stack and counts the time for every function there (total
   time, sampled). It reads the clock last thing before handing back to the
   script, so its own time is left out. */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "clock.h"
#include "memory.h"
#include "number.h"
#include "profile.h"
#include "vm.h"

#define SAMPLE_SECONDS 0.001  // How often the stack is looked at.
#define DEFAULT_ROWS   20     // The rows of each table of the report.

// A function, or a line (no function): what time is spent at. The key is
// the strings nox_get_frame gave, which stay put while their function
// lives; the copies tell a key whose strings were freed and allocated again
// from the real one.
typedef struct {
    const char *moduleKey;
    const char *functionKey;  // NULL for a line.
    int line;                 // A function's start, or the line.
    char *module;
    char *function;
    double self;   // Seconds at its own statements.
    double total;  // Seconds it was on the stack, counted at the samples.
    long calls;    // Calls of a function, runs of a line.
    unsigned seen; // The last sample that counted it: recursion counts once.
    bool runs;     // A line the compiler marked as one that runs (coverage).
} Site;

struct sProfile {
    Site *sites;
    int count;
    int capacity;  // A power of two: open addressing.
    bool debugWas; // Debug mode before the profiler turned it on.
    double last;   // When the hook last handed back to the script.
    double overhead; // What reading the clock and getting to the hook take.
    double every;  // Seconds between two looks at the stack.
    double unsampled;
    double spent;  // All self time.
    int function;  // Where the script is now, as indexes into sites; -1
    int line;      // before the first mark.
    unsigned samples;
};

// Written on the public API but for two things: its state hangs on the VM,
// since the hook is called at every statement and gets nothing but the VM,
// and it allocates through the VM's allocator without counting toward the
// collector, since it may run in the middle of a collection.
static char *copyText(VM *vm, const char *text) {
    size_t length = strlen(text) + 1;
    char *copy = (char *)noxRawReallocate(vm, NULL, length);
    memcpy(copy, text, length);
    return copy;
}

static unsigned hashKey(const char *module, const char *function, int line) {
    size_t bits = (size_t)module * 31u ^ (size_t)function * 17u ^ (size_t)line * 2654435761u;
    return (unsigned)(bits ^ bits >> 16);
}

static bool isSite(const Site *site, const char *module, const char *function, int line) {
    if (site->moduleKey != module || site->functionKey != function || site->line != line) {
        return false;
    }
    return strcmp(site->module, module) == 0 && (function == NULL || strcmp(site->function, function) == 0);
}

static void grow(VM *vm, Profile *profile) {
    int capacity = profile->capacity < 64 ? 64 : profile->capacity * 2;
    Site *sites = (Site *)noxRawReallocate(vm, NULL, sizeof(Site) * (size_t)capacity);
    memset(sites, 0, sizeof(Site) * (size_t)capacity);
    // The indexes of where the script is now move with their sites.
    int function = profile->function;
    int line = profile->line;
    for (int i = 0; i < profile->capacity; i++) {
        Site *site = &profile->sites[i];
        if (site->module == NULL) {
            continue;
        }
        unsigned slot = hashKey(site->moduleKey, site->functionKey, site->line) & (unsigned)(capacity - 1);
        while (sites[slot].module != NULL) {
            slot = (slot + 1) & (unsigned)(capacity - 1);
        }
        sites[slot] = *site;
        if (function == i) {
            profile->function = (int)slot;
        }
        if (line == i) {
            profile->line = (int)slot;
        }
    }
    noxRawReallocate(vm, profile->sites, 0);
    profile->sites = sites;
    profile->capacity = capacity;
}

// The index of a site, made if it is new.
static int siteOf(VM *vm, Profile *profile, const char *module, const char *function, int line) {
    if ((profile->count + 1) * 4 > profile->capacity * 3) {
        grow(vm, profile);
    }
    unsigned mask = (unsigned)(profile->capacity - 1);
    unsigned slot = hashKey(module, function, line) & mask;
    for (;;) {
        Site *site = &profile->sites[slot];
        if (site->module == NULL) {
            break;
        }
        if (isSite(site, module, function, line)) {
            return (int)slot;
        }
        slot = (slot + 1) & mask;
    }
    Site *site = &profile->sites[slot];
    site->moduleKey = module;
    site->functionKey = function;
    site->line = line;
    site->module = copyText(vm, module);
    site->function = function != NULL ? copyText(vm, function) : NULL;
    profile->count++;
    return (int)slot;
}

static int functionOf(VM *vm, Profile *profile, const NoxFrame *frame) {
    return siteOf(vm, profile, frame->module, frame->function, frame->start);
}

// Counts the time since the last sample for every function on the stack.
static void sample(VM *vm, Profile *profile) {
    unsigned seen = ++profile->samples;
    NoxFrame frame;
    for (int level = 0; nox_get_frame(vm, level, &frame); level++) {
        // (The index first: a new site may move the sites.)
        int index = functionOf(vm, profile, &frame);
        Site *site = &profile->sites[index];
        if (site->seen != seen) {
            site->seen = seen;
            site->total += profile->unsampled;
        }
    }
    profile->unsampled = 0;
}

static void profileHook(NoxVM *vm, int event, int line) {
    Profile *profile = vm->profile;
    double spent = noxSteadySeconds() - profile->last - profile->overhead;
    if (spent < 0) {
        spent = 0;
    }
    if (profile->function >= 0) {
        profile->sites[profile->function].self += spent;
        profile->sites[profile->line].self += spent;
        profile->spent += spent;
        profile->unsampled += spent;
    }

    // After a return, the time until the next mark is the caller's.
    NoxFrame frame;
    if (nox_get_frame(vm, event == NOX_HOOK_RETURN ? 1 : 0, &frame)) {
        profile->function = functionOf(vm, profile, &frame);
        profile->line = siteOf(vm, profile, frame.module, NULL, event == NOX_HOOK_RETURN ? frame.line : line);
        if (event == NOX_HOOK_CALL) {
            profile->sites[profile->function].calls++;
        }
        // A call runs the head of a function; the top level has none.
        if (event == NOX_HOOK_LINE || (event == NOX_HOOK_CALL && frame.start != 0)) {
            profile->sites[profile->line].calls++;
        }
    } else {
        profile->function = -1;  // The script is done.
    }

    if (profile->unsampled >= profile->every) {
        sample(vm, profile);
    }
    profile->last = noxSteadySeconds();
}

// What one reading of the clock costs: every span the hook measures holds
// one, which is not the script's.
static double clockCost(void) {
    enum { READS = 1000 };
    double start = noxSteadySeconds();
    for (int i = 0; i < READS; i++) {
        noxSteadySeconds();
    }
    return (noxSteadySeconds() - start) / (READS + 1);
}

bool nox_profile_start(NoxVM *vm) {
    if (vm->profile != NULL || vm->debugger != NULL) {
        return false;
    }
    Profile *profile = (Profile *)noxRawReallocate(vm, NULL, sizeof(Profile));
    memset(profile, 0, sizeof(Profile));
    profile->debugWas = vm->debugMarks;
    profile->function = -1;
    profile->line = -1;
    profile->overhead = clockCost();
    profile->every = SAMPLE_SECONDS;
    vm->profile = profile;
    nox_set_debug(vm, true);
    nox_set_hook(vm, profileHook, NOX_HOOK_CALL | NOX_HOOK_RETURN | NOX_HOOK_LINE);
    profile->last = noxSteadySeconds();
    return true;
}

void noxProfileSampleEvery(VM *vm, double seconds) {
    if (vm->profile != NULL) {
        vm->profile->every = seconds;
    }
}

void noxProfileLine(VM *vm, const char *module, int line) {
    Profile *profile = vm->profile;
    int site = siteOf(vm, profile, module, NULL, line);  // It may move the sites.
    profile->sites[site].runs = true;
}

/* The report. */

// The text being written, grown as needed.
typedef struct {
    VM *vm;
    char *chars;
    size_t length;
    size_t capacity;
} Report;

static void add(Report *text, const char *format, ...) {
    char buffer[512];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    if (length < 0) {
        return;
    }
    if ((size_t)length >= sizeof(buffer)) {
        length = (int)sizeof(buffer) - 1;
    }
    if (text->length + (size_t)length + 1 > text->capacity) {
        size_t capacity = (text->capacity + (size_t)length + 1) * 2;
        text->chars = (char *)noxRawReallocate(text->vm, text->chars, capacity);
        text->capacity = capacity;
    }
    memcpy(text->chars + text->length, buffer, (size_t)length + 1);
    text->length += (size_t)length;
}

static int bySelf(const void *a, const void *b) {
    double x = (*(Site *const *)a)->self;
    double y = (*(Site *const *)b)->self;
    return x < y ? 1 : x > y ? -1 : 0;
}

static double percent(double part, double whole) {
    return whole > 0 ? 100.0 * part / whole : 0.0;
}

// The sites that are functions (or lines), most self time first, as many as
// [rows]: listed in [sorted].
static int ranked(Profile *profile, bool functions, Site **sorted, int rows) {
    int count = 0;
    for (int i = 0; i < profile->capacity; i++) {
        Site *site = &profile->sites[i];
        if (site->module != NULL && (site->function != NULL) == functions) {
            sorted[count++] = site;
        }
    }
    qsort(sorted, (size_t)count, sizeof(Site *), bySelf);
    return count < rows ? count : rows;
}

// Lines first by module, then in order.
static int byPlace(const void *a, const void *b) {
    const Site *x = *(Site *const *)a;
    const Site *y = *(Site *const *)b;
    int module = strcmp(x->module, y->module);
    return module != 0 ? module : x->line - y->line;
}

// The lines of the profile that can run, sorted by file and line, to
// free (noxRawReallocate); their number in [count].
static Site **linesOf(VM *vm, Profile *profile, int *count) {
    Site **lines = (Site **)noxRawReallocate(vm, NULL, sizeof(Site *) * (size_t)(profile->count + 1));
    *count = 0;
    for (int i = 0; i < profile->capacity; i++) {
        Site *site = &profile->sites[i];
        // Not the lines time was only spent at (the top level's start, a
        // return), unless they ran: a module compiled before the profile.
        if (site->module != NULL && site->function == NULL && (site->runs || site->calls > 0)) {
            lines[(*count)++] = site;
        }
    }
    qsort(lines, (size_t)*count, sizeof(Site *), byPlace);
    return lines;
}

// The file of [module], if the host knows it.
static const char *fileName(NoxVM *vm, const char *module, NoxFileFn fileOf, void *data) {
    const char *file = fileOf != NULL ? fileOf(vm, module, data) : NULL;
    return file != NULL ? file : module;
}

bool nox_profile_coverage(NoxVM *vm, NoxFileFn fileOf, void *data) {
    Profile *profile = vm->profile;
    if (profile == NULL) {
        return false;
    }
    int count;
    Site **lines = linesOf(vm, profile, &count);

    // LCOV's tracefile: per file its lines and how often each ran, and
    // how many there are (LF) and ran (LH).
    Report text = {vm, NULL, 0, 0};
    for (int i = 0; i < count;) {
        const char *module = lines[i]->module;
        add(&text, "SF:%s\n", fileName(vm, module, fileOf, data));
        int found = 0, hit = 0;
        for (; i < count && strcmp(lines[i]->module, module) == 0; i++) {
            add(&text, "DA:%d,%ld\n", lines[i]->line, lines[i]->calls);
            found++;
            hit += lines[i]->calls > 0;
        }
        add(&text, "LH:%d\nLF:%d\nend_of_record\n", hit, found);
    }
    nox_push_lstring(vm, text.chars != NULL ? text.chars : "", text.length);
    noxRawReallocate(vm, text.chars, 0);
    noxRawReallocate(vm, lines, 0);
    return true;
}

// [text] as a JSON string.
static void addJsonString(Report *text, const char *chars) {
    add(text, "\"");
    for (const unsigned char *c = (const unsigned char *)chars; *c != '\0'; c++) {
        if (*c == '"' || *c == '\\') {
            add(text, "\\%c", *c);
        } else if (*c < 0x20) {
            add(text, "\\u%04x", *c);
        } else {
            add(text, "%c", *c);
        }
    }
    add(text, "\"");
}

// [seconds] as JSON writes a number, whatever the locale.
static void addSeconds(Report *text, double seconds) {
    char number[64];
    noxFormatDouble(number, sizeof(number), 'f', 6, seconds);
    add(text, "%s", number);
}

bool nox_profile_lines(NoxVM *vm, NoxFileFn fileOf, void *data) {
    Profile *profile = vm->profile;
    if (profile == NULL) {
        return false;
    }
    int count;
    Site **lines = linesOf(vm, profile, &count);
    Report text = {vm, NULL, 0, 0};
    add(&text, "{\"seconds\": ");
    addSeconds(&text, profile->spent);
    add(&text, ", \"files\": {");
    for (int i = 0; i < count;) {
        const char *module = lines[i]->module;
        add(&text, i > 0 ? ",\n  " : "\n  ");
        addJsonString(&text, fileName(vm, module, fileOf, data));
        add(&text, ": [");
        for (int first = i; i < count && strcmp(lines[i]->module, module) == 0; i++) {
            add(&text, "%s[%d, %ld, ", i > first ? ", " : "", lines[i]->line, lines[i]->calls);
            addSeconds(&text, lines[i]->self);
            add(&text, "]");
        }
        add(&text, "]");
    }
    add(&text, "\n}}\n");
    nox_push_lstring(vm, text.chars, text.length);
    noxRawReallocate(vm, text.chars, 0);
    noxRawReallocate(vm, lines, 0);
    return true;
}

bool nox_profile_stop(NoxVM *vm, int rows) {
    Profile *profile = vm->profile;
    if (profile == NULL) {
        return false;
    }
    nox_set_hook(vm, NULL, 0);
    nox_set_debug(vm, profile->debugWas);
    if (rows <= 0) {
        rows = DEFAULT_ROWS;
    }

    Report text = {vm, NULL, 0, 0};
    Site **sorted = (Site **)noxRawReallocate(vm, NULL, sizeof(Site *) * (size_t)(profile->count + 1));
    double whole = profile->spent;
    add(&text, "Profile: %.3f s in the script, the profiler's own time left out.\n", whole);
    add(&text, "Total is the time the function was running or waiting on a call.\n\n");

    add(&text, " self %%  total %%       calls  function\n");
    int count = ranked(profile, true, sorted, rows);
    for (int i = 0; i < count; i++) {
        Site *site = sorted[i];
        add(&text, "%7.1f %8.1f %11ld  ", percent(site->self, whole), percent(site->total, whole), site->calls);
        if (site->line == 0) {
            add(&text, "top level of %s\n", site->module);
        } else {
            add(&text, "%s (%s:%d)\n", site->function, site->module, site->line);
        }
    }

    add(&text, "\n self %%        runs  line\n");
    count = ranked(profile, false, sorted, rows);
    for (int i = 0; i < count; i++) {
        Site *site = sorted[i];
        add(&text, "%7.1f %11ld  %s:%d\n", percent(site->self, whole), site->calls, site->module, site->line);
    }

    nox_push_lstring(vm, text.chars, text.length);
    noxRawReallocate(vm, text.chars, 0);
    noxRawReallocate(vm, sorted, 0);
    noxFreeProfile(vm);
    return true;
}

void noxFreeProfile(VM *vm) {
    Profile *profile = vm->profile;
    if (profile == NULL) {
        return;
    }
    for (int i = 0; i < profile->capacity; i++) {
        noxRawReallocate(vm, profile->sites[i].module, 0);
        noxRawReallocate(vm, profile->sites[i].function, 0);
    }
    noxRawReallocate(vm, profile->sites, 0);
    noxRawReallocate(vm, profile, 0);
    vm->profile = NULL;
}
