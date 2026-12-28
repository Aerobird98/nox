/* The nox command: runs a script file, does with it what an option says,
   or starts the REPL. */

#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
    #include <io.h>
    #define writeError(text, length) _write(2, text, (unsigned)(length))
#else
    #include <unistd.h>
    #define writeError(text, length) write(2, text, length)
#endif

#include "dap.h"
#include "host.h"
#include "lsp.h"
#include "nox.h"
#include "reducer.h"
#include "repl.h"
#include "test.h"

/* The options */

// What is done with the operands of the command line.
typedef enum {
    MODE_RUN,
    MODE_EVAL,
    MODE_CHECK,
    MODE_PROFILE,
    MODE_COVERAGE,
    MODE_FORMAT,
    MODE_TEST,
    MODE_REPORT,
    MODE_REDUCE,
    MODE_DEBUG,
    MODE_LSP,
    MODE_DAP,
    MODE_VERSION,
    MODE_HELP
} Mode;

typedef struct {
    const char *name;
    const char *longName;  // NULL when it has no other.
    Mode mode;
    const char *operands;  // What must follow it, "" for nothing.
    const char *help;
} Option;

static const Option options[] = {
    {"-e", "--eval", MODE_EVAL, "code [arguments]", "run the code given"},
    {"-c", "--check", MODE_CHECK, "script", "look for mistakes in a script and the modules it\nimports, running nothing"},
    {"-p", "--profile", MODE_PROFILE, "script [arguments]", "run a script and tell where its time\nwent"},
    {"-C", "--coverage", MODE_COVERAGE, "script [arguments]", "run a script and write which lines ran into\nlcov.info"},
    {"-f", "--format", MODE_FORMAT, "script...", "format the scripts in place: indent, spaces and\ncomments the one way"},
    {"-t", "--test", MODE_TEST, "script...", "run the tests of the scripts: each function named\ntest...; script:name runs one"},
    {"-r", "--report", MODE_REPORT, "script [arguments]",
     "run a script and, if it fails, write the error and\nthe variables of each function running into\nnox-report.json"},
    {"-R", "--reduce", MODE_REDUCE, "script [arguments]",
     "if the script fails, write the smallest script that\nfails the same way beside it, as\nscript.reduced.nox"},
    {"-d", "--debug", MODE_DEBUG, "script [arguments]",
     "run a script in the debugger: it stops at the first\nline; help lists its commands"},
    {"--lsp", NULL, MODE_LSP, "", "serve an editor: the language server protocol on\nstandard input and output"},
    {"--dap", NULL, MODE_DAP, "", "debug for an editor: the debug adapter protocol on\nstandard input and output"},
    {"-v", "--version", MODE_VERSION, "", "print the version"},
    {"-h", "--help", MODE_HELP, "", "print this"},
    {"--", NULL, MODE_RUN, "script [arguments]", "run a script whose name starts with a dash"},
};

#define OPTION_COUNT (sizeof(options) / sizeof(options[0]))

static const Option *optionNamed(const char *name) {
    for (size_t i = 0; i < OPTION_COUNT; i++) {
        if (strcmp(name, options[i].name) == 0 || (options[i].longName != NULL && strcmp(name, options[i].longName) == 0)) {
            return &options[i];
        }
    }
    return NULL;
}

// Prints a row of the usage: what is typed, and what it does, whose lines
// stand under each other.
static void printRow(FILE *file, const char *name, const char *operands, const char *help, const char *longName) {
    enum { WIDTH = 24 };
    int typed = fprintf(file, "  %s%s%s", name, *name != '\0' ? " " : "", operands);
    for (; *help != '\0'; help += *help == '\n') {
        int length = (int)strcspn(help, "\n");
        fprintf(file, "%*s%.*s", WIDTH - typed, "", length, help);
        help += length;
        if (*help == '\0' && longName != NULL) {
            fprintf(file, " (also %s)", longName);
        }
        fputc('\n', file);
        typed = 0;
    }
}

static void printUsage(FILE *file, const char *program) {
    fprintf(file, "Usage: %s [option] [script [arguments]]\n\n", program);
    printRow(file, "", "", "without either: start the interactive prompt", NULL);
    printRow(file, "", "script [arguments]", "run a script file", NULL);
    for (size_t i = 0; i < OPTION_COUNT; i++) {
        printRow(file, options[i].name, options[i].operands, options[i].help, options[i].longName);
    }
    fputs("\n"
          "A script finds its arguments in os.args. The command ends with the\n"
          "number the script returns from its top level, 0 without one, 65 for\n"
          "a syntax error or anything a check finds, and 70 for an error while\n"
          "running.\n",
          file);
}

/* Running a script file */

// The debugger's commands, typed after a prompt.
static bool readDebugCommand(NoxVM *vm, char *line, size_t size, void *data) {
    (void)vm, (void)data;
    fputs("(debug) ", stdout);
    fflush(stdout);
    return fgets(line, (int)size, stdin) != NULL;
}

// A crash of the program (in C: a bug of Nox's or of a library) says
// which line of the scripts it came from before it ends the program as
// the crash would have.
static NoxVM *crashVM = NULL;

static void onCrash(int signal_) {
    static char where[4096];
    static const char head[] = "nox: crashed while running:\n";
    size_t length = nox_where(crashVM, where, sizeof(where));
    (void)!writeError(head, sizeof(head) - 1);
    (void)!writeError(where, length);
    signal(signal_, SIG_DFL);
    raise(signal_);
}

static void catchCrashes(NoxVM *vm) {
    static const int signals[] = {SIGSEGV, SIGFPE, SIGILL, SIGABRT,
#ifdef SIGBUS
                                  SIGBUS
#endif
    };
    crashVM = vm;
    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++) {
        signal(signals[i], onCrash);
    }
}

// Writes the string on top of the stack, popped, into the file [name] of
// the current folder.
static bool writeTop(NoxVM *vm, const char *name) {
    size_t length;
    const char *text = nox_to_string(vm, -1, &length);
    bool written = writeFile(name, text, length);
    nox_pop(vm, 1);
    return written;
}

// The main script of the program being measured, for measuredFile.
typedef struct {
    const char *name;
    const char *path;
    char file[NOX_PATH_MAX];
} MainScript;

static const char *measuredFile(NoxVM *vm, const char *module, void *data) {
    (void)vm;
    MainScript *main = (MainScript *)data;
    return programFile(module, main->name, main->path, main->file, sizeof(main->file)) ? main->file : NULL;
}

// Tells where the time of the run went, and writes that of each line into
// nox-profile.json, for an editor to show beside the lines.
static void tellProfile(NoxVM *vm, MainScript *main) {
    if (nox_profile_lines(vm, measuredFile, main)) {
        writeTop(vm, "nox-profile.json");
    }
    if (nox_profile_stop(vm, 0)) {
        fprintf(stderr, "\n%s", nox_to_string(vm, -1, NULL));
        nox_pop(vm, 1);
    }
}

// Writes the coverage of the run into lcov.info, and how much of each file
// ran onto standard error, from the LH and LF lines of each file.
static void tellCoverage(NoxVM *vm, MainScript *main) {
    if (!nox_profile_coverage(vm, measuredFile, main)) {
        return;
    }
    nox_push_value(vm, -1);
    if (writeTop(vm, "lcov.info")) {
        fprintf(stderr, "\nCoverage, written to lcov.info:\n");
    }
    const char *file = "";
    int length = 0, hit = 0;
    for (const char *line = nox_to_string(vm, -1, NULL); *line != '\0'; line += strcspn(line, "\n") + 1) {
        if (strncmp(line, "SF:", 3) == 0) {
            file = line + 3;
            length = (int)strcspn(file, "\n");
        } else if (strncmp(line, "LH:", 3) == 0) {
            hit = atoi(line + 3);
        } else if (strncmp(line, "LF:", 3) == 0) {
            int found = atoi(line + 3);
            fprintf(stderr, "%6.1f%% %5d of %5d lines  %.*s\n", found > 0 ? 100.0 * hit / found : 100.0, hit, found, length, file);
        }
    }
    nox_pop(vm, 1);
}

// Runs the script in the file [path], measured or in the debugger as [mode]
// says, or only checks it and the modules it imports (nox_check), which
// ends with 65 if anything was found.
static int runFile(NoxVM *vm, const char *path, Mode mode) {
    char *source = readFile(path);
    char name[256];
    scriptName(path, name, sizeof(name));
    MainScript main = {name, path, ""};
    NoxDebugIO io = {readDebugCommand, NULL, NULL, NULL};
    switch (mode) {
        case MODE_PROFILE:
        case MODE_COVERAGE:
            nox_profile_start(vm);
            break;
        case MODE_DEBUG:
            nox_debug_attach(vm, &io);
            break;
        case MODE_REPORT:
            nox_set_report(vm, true);
            break;
        default:
            break;
    }
    int code = mode != MODE_CHECK ? runSource(vm, name, source) : nox_check(vm, name, source) ? 0 : 65;
    free(source);
    fflush(stdout);  // The script's output before what is said of it.
    if (mode == MODE_PROFILE) {
        tellProfile(vm, &main);
    } else if (mode == MODE_COVERAGE) {
        tellCoverage(vm, &main);
    } else if (mode == MODE_REPORT && nox_error_report(vm) != NULL) {
        const char *report = nox_error_report(vm);
        if (writeFile("nox-report.json", report, strlen(report))) {
            fprintf(stderr, "The error and the variables it saw are written to nox-report.json.\n");
        }
    }
    return code;
}

// Formats each file of [paths] in place (nox_format), writing only those
// that change; ends with 65 if one cannot be read as tokens.
static int formatFiles(NoxVM *vm, const char *const *paths, int count) {
    int status = 0;
    for (int i = 0; i < count; i++) {
        char *source = readFile(paths[i]);
        bool formatted = nox_format(vm, source);
        size_t length;
        const char *text = nox_to_string(vm, -1, &length);
        if (!formatted) {
            fprintf(stderr, "%s: %s\n", paths[i], text);
            status = 65;
        } else if (strcmp(source, text) != 0 && !writeFile(paths[i], text, length)) {
            status = 74;  // EX_IOERR
        }
        nox_pop(vm, 1);
        free(source);
    }
    return status;
}

int main(int argc, const char *argv[]) {
    const Option *option = argc > 1 ? optionNamed(argv[1]) : NULL;
    Mode mode = option != NULL ? option->mode : MODE_RUN;
    // The script, or the code to run, and what follows it.
    const char **operands = argv + (option != NULL ? 2 : 1);
    int count = argc - (int)(operands - argv);
    if (option == NULL && count > 0 && operands[0][0] == '-' && operands[0][1] != '\0') {
        fprintf(stderr, "%s: unknown option '%s'.\n", argv[0], operands[0]);
        printUsage(stderr, argv[0]);
        return 64;  // EX_USAGE
    }
    if (option != NULL && option->operands[0] != '\0' && count == 0) {
        fprintf(stderr, "%s: %s needs the %.*s.\n", argv[0], argv[1], (int)strcspn(option->operands, " ."), option->operands);
        return 64;  // EX_USAGE
    }
    switch (mode) {
        case MODE_VERSION:
            printf("nox %s\n", NOX_VERSION_STRING);
            return 0;
        case MODE_HELP:
            printUsage(stdout, argv[0]);
            return 0;
        case MODE_LSP:
            return runLanguageServer();
        case MODE_DAP:
            return runDebugAdapter(NULL);
        case MODE_TEST:
            return runTests(NULL, NULL, operands, count);  // A VM for each file.
        case MODE_REDUCE:
            return reduceFile(operands[0], operands + 1, count - 1);  // A VM for each try.
        default:
            break;
    }

    NoxConfig config;
    nox_init_config(&config);
    config.load = loadModule;
    if (count == 0) {
        config.error = replError;
    }
    NoxVM *vm = nox_new(&config);
    if (vm == NULL) {
        fprintf(stderr, "Not enough memory to create the VM.\n");
        return 70;  // EX_SOFTWARE
    }
    openLibraries(vm);
    setArguments(vm, count > 0 ? count - 1 : 0, operands + 1);
    catchCrashes(vm);

    int status = 0;
    if (count == 0) {
        printf("%s %s Copyright (c) 2020-2026 Aerobird98\n", argv[0], NOX_VERSION_STRING);
        repl(vm);
    } else if (mode == MODE_EVAL) {
        status = runSource(vm, "eval", operands[0]);
    } else if (mode == MODE_FORMAT) {
        status = formatFiles(vm, operands, count);
    } else {
        setModuleDirectory(operands[0]);
        status = runFile(vm, operands[0], mode);
    }
    nox_free(vm);
    return status;
}
