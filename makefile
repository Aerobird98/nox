# DEBUG Level.
GG ?= 0

# Name of the program.
NM ?= nox

# Command used to copy files to another location.
CP ?= install -C -m 755

# Command used to delete files.
RM ?= rm -f

# Command used to create directories.
MKDIR ?= mkdir -p

# Archiver used to build the static library.
AR ?= ar

# Compiler.
CC ?= gcc

# Destination directory.
DESTDIR ?= ~/../usr

# Compiler flags.
CFLAGS := -std=c99 -Wpedantic -Werror -Wall -Wextra -Wno-unused-parameter
# No multiplication and addition fused into one rounding, which some
# processors offer and others do not: a script's numbers come out the same
# on every system (src/fmath.c).
CFLAGS += -ffp-contract=off

# Linker flags.
LDFLAGS :=

# Libraries to link against (the math library for `%` and sqrt).
LDLIBS := -lm

# Append additional compiler flags based on DEBUG level.
ifneq ($(GG),0)
	CFLAGS += -Og -g3 -DDEBUG=$(GG) -DNOX_ASSERTS
else
	CFLAGS += -O3
endif

# Extra compiler flags, for example the portable configuration:
# make NOX_FLAGS="-DNOX_NAN_BOXING=0 -DNOX_COMPUTED_GOTO=0"
CFLAGS += $(NOX_FLAGS)

# Directories.
LIBDIR := $(DESTDIR)/lib
BINDIR := $(DESTDIR)/bin
INCDIR := $(DESTDIR)/include
OBJDIR := build

# The library (src/) is built into libnox.a, the command line interpreter
# (cli/) links against it and only uses the public header include/nox.h.
LIB         := $(OBJDIR)/libnox.a
LIB_HEADERS := $(wildcard include/*.h src/*.h)
LIB_SOURCES := $(wildcard src/*.c)
LIB_OBJECTS := $(patsubst src/%.c,$(OBJDIR)/src/%.o,$(LIB_SOURCES))
CLI_SOURCES := $(wildcard cli/*.c)
CLI_OBJECTS := $(patsubst cli/%.c,$(OBJDIR)/cli/%.o,$(CLI_SOURCES))

# A Windows program (a name that ends in .exe) carries the icon of Nox,
# which windres compiles from cli/icon.rc.
WINDRES ?= windres
ifneq ($(filter %.exe,$(NM)),)
CLI_OBJECTS += $(OBJDIR)/cli/icon.o
endif

# Build all targets.
.PHONY: all
all: $(NM)

# Compile library object files.
$(OBJDIR)/src/%.o: src/%.c $(LIB_HEADERS)
	@ $(MKDIR) $(dir $@)
	@ $(CC) -c $(CFLAGS) -Iinclude -o $@ $<

# Compile command line interpreter object files (public header only).
$(OBJDIR)/cli/%.o: cli/%.c include/nox.h $(wildcard cli/*.h)
	@ $(MKDIR) $(dir $@)
	@ $(CC) -c $(CFLAGS) -Iinclude -o $@ $<

# Compile the icon of the Windows program.
$(OBJDIR)/cli/icon.o: cli/icon.rc cli/icon.ico
	@ $(MKDIR) $(dir $@)
	@ $(WINDRES) -I cli -O coff -o $@ $<

# Archive the static library.
$(LIB): $(LIB_OBJECTS)
	@ $(RM) $@
	@ $(AR) rcs $@ $^

# Link the command line interpreter.
$(NM): $(CLI_OBJECTS) $(LIB)
	@ $(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

# Build the C API tests against the public API.
$(OBJDIR)/api_test: tests/api/api_test.c include/nox.h $(LIB)
	@ $(CC) $(CFLAGS) -Iinclude $(LDFLAGS) tests/api/api_test.c $(LIB) $(LDLIBS) -o $@

# Build the out-of-memory tests against the public API.
$(OBJDIR)/oom_test: tests/api/oom_test.c include/nox.h $(LIB)
	@ $(CC) $(CFLAGS) -Iinclude $(LDFLAGS) tests/api/oom_test.c $(LIB) $(LDLIBS) -o $@

# Build the unit tests against the inside of the library (the headers of src/).
$(OBJDIR)/unit_test: tests/unit/unit_test.c $(LIB_HEADERS) $(LIB)
	@ $(CC) $(CFLAGS) -Iinclude -Isrc $(LDFLAGS) tests/unit/unit_test.c $(LIB) $(LDLIBS) -o $@

# Build the embedding example against the public API.
$(OBJDIR)/embed: examples/embed.c include/nox.h $(LIB)
	@ $(CC) $(CFLAGS) -Iinclude $(LDFLAGS) examples/embed.c $(LIB) $(LDLIBS) -o $@

.PHONY: example
example: $(OBJDIR)/embed

# Build only the library.
.PHONY: lib
lib: $(LIB)

# Install all built files.
.PHONY: install
install: $(NM) $(LIB)
	@ $(CP) $(NM) $(BINDIR)/
	@ install -C -m 644 $(LIB) $(LIBDIR)/
	@ install -C -m 644 include/nox.h $(INCDIR)/

# Uninstall all built files.
.PHONY: uninstall
uninstall:
	@ $(RM) $(BINDIR)/$(NM)
	@ $(RM) $(LIBDIR)/libnox.a
	@ $(RM) $(INCDIR)/nox.h

# Clean all built files.
.PHONY: clean
clean:
	@ $(RM) -r $(OBJDIR)
	@ $(RM) $(NM)

# Run the test suite. The out-of-memory tests try every point of failure
# here, and every 10th or 400th in the slower builds below. The unit tests
# also check the bytecode of every script of TEST_SCRIPTS.
TEST_SCRIPTS = $(shell find tests examples -name '*.nox' | sort)
.PHONY: test
test: $(NM) $(OBJDIR)/embed $(OBJDIR)/api_test $(OBJDIR)/oom_test $(OBJDIR)/unit_test
	@ python3 tools/test.py ./$(NM) tests
	@ python3 tools/test.py ./$(NM) examples
	@ python3 tools/test_repl.py ./$(NM)
	@ python3 tools/test_cli.py ./$(NM)
	@ python3 tools/format.py --check ./$(NM)
	@ python3 tools/test_lsp.py ./$(NM)
	@ python3 tools/test_dap.py ./$(NM)
	@ ./$(OBJDIR)/api_test
	@ ./$(OBJDIR)/unit_test $(TEST_SCRIPTS)
	@ ./$(OBJDIR)/oom_test
	@ ./$(OBJDIR)/embed
	@ python3 tools/check_api_docs.py
	@ python3 tools/stdlib_docs.py --check

# Like sanitize, with the collector at its most disruptive. Twice: first a
# full collection on every allocation, which frees at once anything that is
# not reachable when it should be; then (NOX_STRESS_GC=N) a sliver of an
# incremental cycle on every allocation, which checks that nothing the
# collector has already looked at gets to hide an unmarked object. The
# checks of the whole heap make the slowest scripts slower than the usual
# timeout allows.
STRESS_CFLAGS = -std=c99 -Wall -Wextra -Wno-unused-parameter -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -DNOX_ASSERTS
.PHONY: stress
stress: clean
	@ $(MAKE) CFLAGS="$(STRESS_CFLAGS) -DNOX_STRESS_GC" LDFLAGS="-fsanitize=address,undefined" $(NM) $(OBJDIR)/embed $(OBJDIR)/api_test $(OBJDIR)/oom_test $(OBJDIR)/unit_test
	@ NOX_TEST_TIMEOUT=30 python3 tools/test.py ./$(NM) tests
	@ python3 tools/test.py ./$(NM) examples
	@ python3 tools/test_repl.py ./$(NM)
	@ ./$(OBJDIR)/api_test
	@ ./$(OBJDIR)/unit_test $(TEST_SCRIPTS)
	@ ./$(OBJDIR)/oom_test 400
	@ ./$(OBJDIR)/embed
	@ $(MAKE) clean
	@ $(MAKE) CFLAGS="$(STRESS_CFLAGS) -DNOX_STRESS_GC=65" LDFLAGS="-fsanitize=address,undefined" $(NM) $(OBJDIR)/embed $(OBJDIR)/api_test $(OBJDIR)/oom_test $(OBJDIR)/unit_test
	@ NOX_TEST_TIMEOUT=30 python3 tools/test.py ./$(NM) tests
	@ python3 tools/test.py ./$(NM) examples
	@ python3 tools/test_repl.py ./$(NM)
	@ ./$(OBJDIR)/api_test
	@ ./$(OBJDIR)/unit_test $(TEST_SCRIPTS)
	@ ./$(OBJDIR)/oom_test 400
	@ ./$(OBJDIR)/embed

# Build with AddressSanitizer and UndefinedBehaviorSanitizer and the internal
# checks (NOX_ASSERT), then run the tests.
.PHONY: sanitize
sanitize: clean
	@ $(MAKE) CFLAGS="-std=c99 -Wall -Wextra -Wno-unused-parameter -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -DNOX_ASSERTS" LDFLAGS="-fsanitize=address,undefined" $(NM) $(OBJDIR)/embed $(OBJDIR)/api_test $(OBJDIR)/oom_test $(OBJDIR)/unit_test
	@ python3 tools/test.py ./$(NM) tests
	@ python3 tools/test.py ./$(NM) examples
	@ python3 tools/test_repl.py ./$(NM)
	@ python3 tools/test_lsp.py ./$(NM)
	@ python3 tools/test_dap.py ./$(NM)
	@ ./$(OBJDIR)/api_test
	@ ./$(OBJDIR)/unit_test $(TEST_SCRIPTS)
	@ ./$(OBJDIR)/oom_test 10
	@ ./$(OBJDIR)/embed

# Run VMs in several threads at once (tests/threads, POSIX threads): each
# must print what the same script prints alone.
.PHONY: threads
threads: $(LIB)
	@ $(CC) $(CFLAGS) -Iinclude $(LDFLAGS) -pthread tests/threads/thread_test.c $(LIB) $(LDLIBS) -o $(OBJDIR)/thread_test
	@ ./$(OBJDIR)/thread_test

# The same under ThreadSanitizer, which reports any memory that two threads
# touch without an order between them (but for what tests/threads/tsan.supp
# says is the C library's own business).
.PHONY: tsan
tsan: clean
	@ TSAN_OPTIONS="suppressions=$(CURDIR)/tests/threads/tsan.supp halt_on_error=1" $(MAKE) CFLAGS="-std=c99 -Wall -Wextra -Wno-unused-parameter -g -O1 -fsanitize=thread -fno-omit-frame-pointer -DNOX_ASSERTS" LDFLAGS="-fsanitize=thread" threads

# Fuzz the compiler and the VM (fuzz/fuzz.c): run FUZZ_COUNT scripts made by
# damaging the ones in tests/, examples/ and fuzz/corpus/ at random, with
# the sanitizers on, dropping in the pieces of fuzz/nox.dict. A script that
# breaks Nox is left in fuzz-last.nox. FUZZ_SEED picks another series of
# scripts.
FUZZ_COUNT ?= 100000
FUZZ_SEED ?= 1
FUZZ_CFLAGS = -std=c99 -Wall -Wextra -Wno-unused-parameter -g -O1 -fno-omit-frame-pointer -fno-sanitize-recover=undefined -DNOX_ASSERTS $(NOX_FLAGS) -Iinclude
FUZZ_CORPUS = $(TEST_SCRIPTS) $(wildcard fuzz/corpus/*)
FUZZ_DICT = fuzz/nox.dict
.PHONY: fuzz
fuzz:
	@ $(MKDIR) $(OBJDIR)
	@ $(CC) $(FUZZ_CFLAGS) -fsanitize=address,undefined -DNOX_FUZZ_STANDALONE $(LIB_SOURCES) fuzz/fuzz.c $(LDLIBS) -o $(OBJDIR)/fuzz
	@ ./$(OBJDIR)/fuzz -n $(FUZZ_COUNT) -s $(FUZZ_SEED) -d $(FUZZ_DICT) $(FUZZ_CORPUS)

# Make GRAMMAR_COUNT scripts from the rules of docs/grammar.md
# (fuzz/grammar.c), then compile and run each with the sanitizers on. A
# syntax error the grammar does not explain means that it and the compiler
# disagree: the script is left in grammar-fail.nox. One that breaks Nox is
# left in grammar-last.nox. FUZZ_SEED picks another series.
GRAMMAR_COUNT ?= 3000
.PHONY: grammar
grammar:
	@ $(MKDIR) $(OBJDIR)
	@ $(CC) $(FUZZ_CFLAGS) -fsanitize=address,undefined $(LIB_SOURCES) fuzz/grammar.c $(LDLIBS) -o $(OBJDIR)/grammar
	@ ./$(OBJDIR)/grammar -n $(GRAMMAR_COUNT) -s $(FUZZ_SEED) docs/grammar.md

# The C API driven by random sequences of calls (fuzz/api.c), checked
# against a model of the stack window after each one: API_FUZZ_COUNT
# sequences with the sanitizers on, then a tenth as many with a slice of
# collection at every allocation. A sequence that fails is left in
# api-last.bin; NOX_API_TRACE=1 build/api-fuzz api-last.bin lists its calls.
API_FUZZ_COUNT ?= 3000
.PHONY: api-fuzz
api-fuzz:
	@ $(MKDIR) $(OBJDIR)
	@ $(CC) $(FUZZ_CFLAGS) -fsanitize=address,undefined -DNOX_FUZZ_STANDALONE $(LIB_SOURCES) fuzz/api.c $(LDLIBS) -o $(OBJDIR)/api-fuzz
	@ ./$(OBJDIR)/api-fuzz -n $(API_FUZZ_COUNT) -s $(FUZZ_SEED)
	@ $(CC) $(FUZZ_CFLAGS) -fsanitize=address,undefined -DNOX_FUZZ_STANDALONE -DNOX_STRESS_GC=65 $(LIB_SOURCES) fuzz/api.c $(LDLIBS) -o $(OBJDIR)/api-fuzz-stress
	@ ./$(OBJDIR)/api-fuzz-stress -n $$(( $(API_FUZZ_COUNT) / 10 )) -s $(FUZZ_SEED)

# Property tests (fuzz/properties.nox): laws of the built-in functions
# (sort, split and join, json, utf8, strings, lists, maps, arithmetic)
# checked on PROPERTY_COUNT rounds of random values, with the sanitizers on.
# A failure names the property, the seed and the values.
PROPERTY_COUNT ?= 300
.PHONY: property
property:
	@ $(MKDIR) $(OBJDIR)
	@ $(CC) $(FUZZ_CFLAGS) -fsanitize=address,undefined $(LIB_SOURCES) $(CLI_SOURCES) $(LDLIBS) -o $(OBJDIR)/property-nox
	@ ./$(OBJDIR)/property-nox fuzz/properties.nox $(FUZZ_SEED) $(PROPERTY_COUNT)

# Metamorphic tests: METAMORPHIC_COUNT scripts made from the grammar run
# twice, plain and with changes that must not change what they write
# (`gc.collect();` before every statement, a block around every expression
# statement). A script whose two runs differ is left in grammar-fail.nox.
METAMORPHIC_COUNT ?= 2000
.PHONY: metamorphic
metamorphic:
	@ $(MKDIR) $(OBJDIR)
	@ $(CC) $(FUZZ_CFLAGS) -fsanitize=address,undefined $(LIB_SOURCES) fuzz/grammar.c $(LDLIBS) -o $(OBJDIR)/grammar
	@ ./$(OBJDIR)/grammar -m -n $(METAMORPHIC_COUNT) -s $(FUZZ_SEED) docs/grammar.md

# Differential tests: fuzz/run.c built in several ways runs the test
# scripts, the fuzz seeds and DIFF_COUNT scripts made from the grammar, and
# every build must print the same as the first (tools/differential.py).
# The builds: the default one, the portable one (no NaN boxing, a switch
# for dispatch), one without the compiler's optimizations
# (NOX_NO_OPTIMIZE) and, with DIFF_M32=1, a 32-bit one (gcc-multilib).
DIFF_COUNT ?= 2000
DIFF_DIR = $(OBJDIR)/differential
DIFF_CFLAGS = -std=c99 -O1 -g -Iinclude -DNOX_ASSERTS
DIFF_RUNNERS = $(DIFF_DIR)/run-default $(DIFF_DIR)/run-portable $(DIFF_DIR)/run-unoptimized $(if $(DIFF_M32),$(DIFF_DIR)/run-32)
.PHONY: differential
differential:
	@ $(RM) -r $(DIFF_DIR)
	@ $(MKDIR) $(DIFF_DIR)/scripts
	@ $(CC) $(DIFF_CFLAGS) $(LIB_SOURCES) fuzz/grammar.c $(LDLIBS) -o $(DIFF_DIR)/grammar
	@ ./$(DIFF_DIR)/grammar -n $(DIFF_COUNT) -s $(FUZZ_SEED) -o $(DIFF_DIR)/scripts docs/grammar.md
	@ $(CC) $(DIFF_CFLAGS) $(LIB_SOURCES) fuzz/run.c $(LDLIBS) -o $(DIFF_DIR)/run-default
	@ $(CC) $(DIFF_CFLAGS) -DNOX_NAN_BOXING=0 -DNOX_COMPUTED_GOTO=0 $(LIB_SOURCES) fuzz/run.c $(LDLIBS) -o $(DIFF_DIR)/run-portable
	@ $(CC) $(DIFF_CFLAGS) -DNOX_NO_OPTIMIZE=1 $(LIB_SOURCES) fuzz/run.c $(LDLIBS) -o $(DIFF_DIR)/run-unoptimized
	@ $(if $(DIFF_M32),$(CC) $(DIFF_CFLAGS) -m32 $(LIB_SOURCES) fuzz/run.c $(LDLIBS) -o $(DIFF_DIR)/run-32,true)
	@ { find tests examples -name '*.nox' | sort; ls fuzz/corpus/* $(DIFF_DIR)/scripts/*.nox; } > $(DIFF_DIR)/scripts.txt
	@ python3 tools/differential.py $(DIFF_DIR)/scripts.txt $(DIFF_RUNNERS)

# The same target driven by libFuzzer, which looks at what each script made
# the code do and keeps the ones that got somewhere new in FUZZ_DIR. It
# starts from that folder, the seeds in fuzz/corpus/ and the test scripts.
# Needs Clang. FUZZ_TIME is in seconds; what it finds is left in a crash-*
# file.
FUZZ_TIME ?= 60
FUZZ_DIR ?= $(OBJDIR)/corpus
LIBFUZZER_FLAGS = -dict=$(FUZZ_DICT) -max_len=16384 -timeout=20 -rss_limit_mb=2048
.PHONY: libfuzzer
libfuzzer: $(OBJDIR)/libfuzzer
	@ $(MKDIR) $(FUZZ_DIR)
	@ ./$(OBJDIR)/libfuzzer $(LIBFUZZER_FLAGS) -max_total_time=$(FUZZ_TIME) -print_final_stats=1 $(FUZZ_DIR) fuzz/corpus tests examples

$(OBJDIR)/libfuzzer: $(LIB_SOURCES) $(LIB_HEADERS) fuzz/fuzz.c
	@ $(MKDIR) $(OBJDIR)
	@ clang $(FUZZ_CFLAGS) -fsanitize=fuzzer,address,undefined $(LIB_SOURCES) fuzz/fuzz.c $(LDLIBS) -o $@

# Shrink FUZZ_DIR to the fewest scripts that still reach everything its
# scripts reach together: what is left is worth keeping between runs (CI
# keeps it in its cache).
.PHONY: fuzz-merge
fuzz-merge: $(OBJDIR)/libfuzzer
	@ $(RM) -r $(FUZZ_DIR)-merged
	@ $(MKDIR) $(FUZZ_DIR) $(FUZZ_DIR)-merged
	@ ./$(OBJDIR)/libfuzzer $(LIBFUZZER_FLAGS) -merge=1 $(FUZZ_DIR)-merged $(FUZZ_DIR) 2> $(OBJDIR)/fuzz-merge.log || { cat $(OBJDIR)/fuzz-merge.log; exit 1; }
	@ $(RM) -r $(FUZZ_DIR)
	@ mv $(FUZZ_DIR)-merged $(FUZZ_DIR)
	@ echo "Fuzz corpus: $$(ls $(FUZZ_DIR) | wc -l) scripts kept in $(FUZZ_DIR)"

# Build with MemorySanitizer, which reports a read of memory that was never
# written, and run the tests. Clang only. A test script may take longer
# than usual: the biggest ones take a while with every byte shadowed.
MSAN_CFLAGS = -std=c99 -Wall -Wextra -Wno-unused-parameter -g -O1 -fsanitize=memory -fsanitize-memory-track-origins -fno-omit-frame-pointer -DNOX_ASSERTS $(NOX_FLAGS)
.PHONY: msan
msan: clean
	@ $(MAKE) CC=clang CFLAGS="$(MSAN_CFLAGS)" LDFLAGS="-fsanitize=memory" $(NM) $(OBJDIR)/embed $(OBJDIR)/api_test $(OBJDIR)/oom_test $(OBJDIR)/unit_test
	@ NOX_TEST_TIMEOUT=120 python3 tools/test.py ./$(NM) tests
	@ python3 tools/test.py ./$(NM) examples
	@ python3 tools/test_repl.py ./$(NM)
	@ python3 tools/test_cli.py ./$(NM)
	@ python3 tools/test_lsp.py ./$(NM)
	@ python3 tools/test_dap.py ./$(NM)
	@ ./$(OBJDIR)/api_test
	@ ./$(OBJDIR)/unit_test $(TEST_SCRIPTS)
	@ ./$(OBJDIR)/oom_test 10
	@ ./$(OBJDIR)/embed

# Valgrind's memcheck runs the tests on a build that sends every
# allocation to the host's allocator (NOX_POOL=0), so that it sees each of
# them: a read of memory never written or already freed, and a leak, fail.
# Slow (minutes); CI runs it weekly (.github/workflows/weekly.yml).
VALGRIND = valgrind -q --error-exitcode=99 --leak-check=full --errors-for-leak-kinds=definite,indirect
.PHONY: valgrind
valgrind: clean
	@ $(MAKE) CFLAGS="-std=c99 -g -O1 -DNOX_POOL=0 -DNOX_ASSERTS" $(NM) $(OBJDIR)/embed $(OBJDIR)/api_test $(OBJDIR)/unit_test
	@ printf '#!/bin/sh\nexec $(VALGRIND) "%s/$(NM)" "$$@"\n' "$$PWD" > $(OBJDIR)/valgrind-nox
	@ chmod +x $(OBJDIR)/valgrind-nox
	@ NOX_TEST_TIMEOUT=120 python3 tools/test.py $(OBJDIR)/valgrind-nox tests
	@ NOX_TEST_TIMEOUT=120 python3 tools/test.py $(OBJDIR)/valgrind-nox examples
	@ $(VALGRIND) ./$(OBJDIR)/api_test
	@ $(VALGRIND) ./$(OBJDIR)/unit_test $(TEST_SCRIPTS)
	@ $(VALGRIND) ./$(OBJDIR)/embed

# The tests on a big-endian machine (IBM Z, s390x) under QEMU, built with a
# cross compiler: needs gcc-s390x-linux-gnu and qemu-user. Nox makes no
# promise to run on big-endian systems; CI runs this weekly to know.
BE_CC ?= s390x-linux-gnu-gcc
BE_RUN = qemu-s390x -L /usr/s390x-linux-gnu
BE_DIR = $(OBJDIR)/big-endian
BE_CFLAGS = -std=c99 -O1 -g -DNOX_ASSERTS -Iinclude
.PHONY: big-endian
big-endian:
	@ $(MKDIR) $(BE_DIR)
	@ $(BE_CC) $(BE_CFLAGS) $(LIB_SOURCES) $(CLI_SOURCES) $(LDLIBS) -o $(BE_DIR)/nox
	@ $(BE_CC) $(BE_CFLAGS) $(LIB_SOURCES) tests/api/api_test.c $(LDLIBS) -o $(BE_DIR)/api_test
	@ $(BE_CC) $(BE_CFLAGS) -Isrc $(LIB_SOURCES) tests/unit/unit_test.c $(LDLIBS) -o $(BE_DIR)/unit_test
	@ printf '#!/bin/sh\nexec $(BE_RUN) "%s/$(BE_DIR)/nox" "$$@"\n' "$$PWD" > $(BE_DIR)/run
	@ chmod +x $(BE_DIR)/run
	@ NOX_TEST_TIMEOUT=60 python3 tools/test.py $(BE_DIR)/run tests
	@ NOX_TEST_TIMEOUT=60 python3 tools/test.py $(BE_DIR)/run examples
	@ $(BE_RUN) $(BE_DIR)/api_test
	@ $(BE_RUN) $(BE_DIR)/unit_test $(TEST_SCRIPTS)

# Mutation testing: MUTATION_COUNT mutants of the C sources, each a small
# change such as `<` to `<=`, built and tested; a survivor is a change no
# test noticed. It writes build/mutation/report.md and never fails on the
# score. CI runs it weekly.
MUTATION_COUNT ?= 200
.PHONY: mutation
mutation:
	@ python3 tools/mutate.py -n $(MUTATION_COUNT) -s $(FUZZ_SEED)

# Static analysis: Clang's analyzer and cppcheck look at every file of
# src/ and cli/ without running them, with the internal checks on so that
# both know the invariants. Any finding fails, as it does in CI. A finding
# that is wrong is silenced where it is, with a comment that says why.
ANALYZE_FLAGS = -std=c99 -DNOX_ASSERTS -Iinclude -Isrc
CPPCHECK_FLAGS = --std=c99 --enable=warning,style,performance,portability --inline-suppr --quiet \
	--error-exitcode=1 --suppress=missingIncludeSystem --suppress=constVariablePointer \
	--suppress=constParameterPointer --suppress=constVariable --suppress=shadowFunction
.PHONY: analyze
analyze:
	@ clang --version | head -1
	@ for file in $(LIB_SOURCES) $(CLI_SOURCES); do \
		clang --analyze -Xclang -analyzer-werror $(ANALYZE_FLAGS) $$file -o /dev/null || exit 1; \
	done
	@ cppcheck $(CPPCHECK_FLAGS) -DNOX_ASSERTS -Iinclude -Isrc src cli
	@ echo "Static analysis: no findings"

# Measure which lines of src/ the tests run (Clang's source-based coverage):
# a summary goes to $(OBJDIR)/coverage/summary.txt and a report to browse to
# $(OBJDIR)/coverage/html/index.html.
COVERAGE_CFLAGS = -std=c99 -Wall -Wextra -Wno-unused-parameter -O0 -g -fprofile-instr-generate -fcoverage-mapping $(NOX_FLAGS)
# The LLVM tools of the Clang that builds: some systems (Ubuntu) only have
# them under a versioned name.
CLANG_MAJOR = $(shell clang -dumpversion 2>/dev/null | cut -d. -f1)
LLVM_PROFDATA ?= $(if $(shell command -v llvm-profdata-$(CLANG_MAJOR) 2>/dev/null),llvm-profdata-$(CLANG_MAJOR),llvm-profdata)
LLVM_COV ?= $(if $(shell command -v llvm-cov-$(CLANG_MAJOR) 2>/dev/null),llvm-cov-$(CLANG_MAJOR),llvm-cov)
COVERAGE_OBJECTS = -object $(OBJDIR)/api_test -object $(OBJDIR)/unit_test -object $(OBJDIR)/oom_test -object $(OBJDIR)/embed
.PHONY: coverage
coverage: clean
	@ $(MAKE) CC=clang CFLAGS="$(COVERAGE_CFLAGS)" LDFLAGS="-fprofile-instr-generate" $(NM) $(OBJDIR)/embed $(OBJDIR)/api_test $(OBJDIR)/oom_test $(OBJDIR)/unit_test
	@ $(MKDIR) $(OBJDIR)/coverage/raw
	@ export LLVM_PROFILE_FILE="$(CURDIR)/$(OBJDIR)/coverage/raw/%p-%m.profraw"; \
	  python3 tools/test.py ./$(NM) tests && \
	  python3 tools/test.py ./$(NM) examples && \
	  python3 tools/test_repl.py ./$(NM) && \
	  python3 tools/test_cli.py ./$(NM) && \
	  python3 tools/test_lsp.py ./$(NM) && \
	  python3 tools/test_dap.py ./$(NM) && \
	  ./$(OBJDIR)/api_test && \
	  ./$(OBJDIR)/unit_test $(TEST_SCRIPTS) && \
	  ./$(OBJDIR)/oom_test 10 && \
	  ./$(OBJDIR)/embed
	@ $(LLVM_PROFDATA) merge -sparse $(OBJDIR)/coverage/raw/*.profraw -o $(OBJDIR)/coverage/nox.profdata
	@ $(LLVM_COV) report ./$(NM) $(COVERAGE_OBJECTS) -instr-profile=$(OBJDIR)/coverage/nox.profdata $(LIB_SOURCES) > $(OBJDIR)/coverage/summary.txt
	@ $(LLVM_COV) show ./$(NM) $(COVERAGE_OBJECTS) -instr-profile=$(OBJDIR)/coverage/nox.profdata -format=html -output-dir=$(OBJDIR)/coverage/html $(LIB_SOURCES)
	@ tail -n 1 $(OBJDIR)/coverage/summary.txt

# Build the library, the interpreter and the API tests as C++98 and run the
# tests: an application written in C++ may compile Nox with its own compiler.
CXX ?= g++
CXX_CFLAGS = -x c++ -std=c++98 -O2 -Wall -Wextra -Wno-unused-parameter -Werror $(NOX_FLAGS)
.PHONY: cxx
cxx: clean
	@ $(MAKE) CC="$(CXX)" CFLAGS="$(CXX_CFLAGS)" $(NM)
	@ $(CXX) $(CXX_CFLAGS) -Iinclude tests/api/api_test.c -x none $(LIB) $(LDLIBS) -o $(OBJDIR)/api_test
	@ python3 tools/test.py ./$(NM) tests
	@ $(CXX) $(CXX_CFLAGS) -Iinclude -Isrc tests/unit/unit_test.c -x none $(LIB) $(LDLIBS) -o $(OBJDIR)/unit_test
	@ python3 tools/test.py ./$(NM) examples
	@ ./$(OBJDIR)/api_test
	@ ./$(OBJDIR)/unit_test $(TEST_SCRIPTS)
	@ $(MAKE) clean

# Join the library into one file: build/single/nox.c, with nox.h beside it
# (tools/amalgamate.py). An application can add those two to its own build
# in place of linking against libnox.a.
SINGLE := $(OBJDIR)/single
.PHONY: amalgamation
amalgamation:
	@ python3 tools/amalgamate.py $(SINGLE)

# Build the interpreter and the API tests from that one file and run the
# tests, so that it keeps working as the files of src/ change.
.PHONY: single
single: amalgamation
	@ $(CC) -c $(CFLAGS) -I$(SINGLE) -o $(SINGLE)/nox.o $(SINGLE)/nox.c
	@ $(CC) $(CFLAGS) -I$(SINGLE) $(LDFLAGS) $(CLI_SOURCES) $(SINGLE)/nox.o $(LDLIBS) -o $(SINGLE)/$(NM)
	@ $(CC) $(CFLAGS) -I$(SINGLE) $(LDFLAGS) tests/api/api_test.c $(SINGLE)/nox.o $(LDLIBS) -o $(SINGLE)/api_test
	@ $(CC) $(CFLAGS) -I$(SINGLE) $(LDFLAGS) tests/api/oom_test.c $(SINGLE)/nox.o $(LDLIBS) -o $(SINGLE)/oom_test
	@ python3 tools/test.py $(SINGLE)/$(NM) tests
	@ python3 tools/test.py $(SINGLE)/$(NM) examples
	@ python3 tools/test_repl.py $(SINGLE)/$(NM)
	@ python3 tools/test_cli.py $(SINGLE)/$(NM)
	@ python3 tools/test_lsp.py $(SINGLE)/$(NM)
	@ python3 tools/test_dap.py $(SINGLE)/$(NM)
	@ ./$(SINGLE)/api_test
	@ ./$(SINGLE)/oom_test

# Gather what a release holds for one platform into build/dist/$(DIST): the
# interpreter, the library with its header, the licence and the documents.
# The release workflow (.github/workflows/release.yml) packs the folder.
DIST ?= nox
.PHONY: dist
dist: $(NM) $(LIB)
	@ $(RM) -r $(OBJDIR)/dist/$(DIST)
	@ $(MKDIR) $(OBJDIR)/dist/$(DIST)/docs
	@ cp $(NM) $(LIB) include/nox.h LICENSE.txt README.md CHANGELOG.md $(OBJDIR)/dist/$(DIST)/
	@ cp docs/*.md $(OBJDIR)/dist/$(DIST)/docs/

# Time the benchmarks in bench/ (an optimized build; needs Python 3).
.PHONY: bench
bench: $(NM)
	@ python3 tools/bench.py
