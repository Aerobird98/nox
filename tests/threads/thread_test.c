/*
 * Several VMs, each in a thread of its own, running at the same time: Nox
 * promises that separate VMs share nothing a thread could race on. Each
 * thread runs the same script, which uses what goes through the C library
 * (dates, number text, JSON, string formatting, the collector), and must
 * print exactly what the same script prints alone. POSIX threads only.
 * Built and run by `make threads`, and under ThreadSanitizer by `make tsan`.
 */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nox.h"

#define THREADS 8
#define ROUNDS  20

static const char *script =
    "import json;\n"
    "import time;\n"
    "import gc;\n"
    "var parts = [];\n"
    "for i in range(300) {\n"
    "  var when = 86400 * 365.25 * (i % 60) + 3600 * i + 0.5;\n"
    "  var d = time.utc(when);\n"
    "  var l = time.date(when);\n"
    "  var at = time.at(2000 + i % 30, 1 + i % 12, 1 + i % 28, i % 24);\n"
    "  var text = json.encode([d.year, d.month, d.day, d.hour, i / 7, -i * 1.5e-3]);\n"
    "  var back = json.decode(text);\n"
    "  parts[#parts] = \"%(text) %(back[4]:.3) %(num(str(i / 3))) %(l.yearday) %(time.utc(at).month)\";\n"
    "  if i % 50 == 0 { gc.collect(); }\n"
    "}\n"
    "print(time.format(\"%Y-%m-%d %H:%M:%S\", 1e9), #parts);\n"
    "for p in parts { print(p); }\n";

typedef struct {
    char *text;
    size_t length;
    size_t capacity;
} Output;

static void writeOutput(NoxVM *vm, const char *text) {
    Output *output = (Output *)nox_get_userdata(vm);
    size_t add = strlen(text);
    if (output->length + add + 1 > output->capacity) {
        output->capacity = (output->length + add + 1) * 2;
        output->text = (char *)realloc(output->text, output->capacity);
        if (output->text == NULL) {
            abort();
        }
    }
    memcpy(output->text + output->length, text, add + 1);
    output->length += add;
}

static void *plainReallocate(void *memory, size_t newSize, void *userData) {
    (void)userData;
    if (newSize == 0) {
        free(memory);
        return NULL;
    }
    return realloc(memory, newSize);
}

// Runs the script once in a VM of its own; false if it failed.
static int runOnce(Output *output) {
    NoxConfig config;
    nox_init_config(&config);
    config.reallocate = plainReallocate;
    config.write = writeOutput;
    config.userData = output;
    NoxVM *vm = nox_new(&config);
    if (vm == NULL) {
        return 0;
    }
    nox_open_libs(vm);
    nox_open_json(vm);
    output->length = 0;
    if (output->text != NULL) {
        output->text[0] = '\0';
    }
    NoxResult result = nox_eval(vm, "threads", script);
    nox_free(vm);
    return result == NOX_OK;
}

typedef struct {
    const Output *expected;
    int failures;
} Worker;

static void *work(void *argument) {
    Worker *worker = (Worker *)argument;
    Output output = {NULL, 0, 0};
    for (int round = 0; round < ROUNDS; round++) {
        if (!runOnce(&output) || output.length != worker->expected->length ||
            memcmp(output.text, worker->expected->text, output.length) != 0) {
            worker->failures++;
        }
    }
    free(output.text);
    return NULL;
}

int main(void) {
    Output expected = {NULL, 0, 0};
    if (!runOnce(&expected)) {
        fprintf(stderr, "Thread tests: the script failed on its own\n");
        return 1;
    }

    pthread_t threads[THREADS];
    Worker workers[THREADS];
    for (int i = 0; i < THREADS; i++) {
        workers[i].expected = &expected;
        workers[i].failures = 0;
        if (pthread_create(&threads[i], NULL, work, &workers[i]) != 0) {
            fprintf(stderr, "Thread tests: cannot start a thread\n");
            return 1;
        }
    }
    int failures = 0;
    for (int i = 0; i < THREADS; i++) {
        pthread_join(threads[i], NULL);
        failures += workers[i].failures;
    }
    free(expected.text);

    if (failures > 0) {
        fprintf(stderr, "Thread tests: %d of %d runs printed something else\n", failures, THREADS * ROUNDS);
        return 1;
    }
    printf("Thread tests: %d VMs in %d threads agreed\n", THREADS * ROUNDS, THREADS);
    return 0;
}
