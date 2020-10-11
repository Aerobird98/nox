# Makefile for building a single configuration of the interpreter. It expects
# variables to be passed in for:
#
# MODE         "debug" or "release".
# NAME		   Name of the executable.
# EXT          extension of the executable (.exe for windows, non for others)

MODE ?= debug
NAME ?= nox

CFLAGS := -std=c99 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function

# Mode configuration.
ifeq ($(MODE),debug)
	CFLAGS += -O0 -DDEBUG -DDEBUG_PRINT_CODE -DDEBUG_TRACE_EXECUTION -DDEBUG_LOG_MEMORY -g
else
	CFLAGS += -O3 -flto
endif

# Files.
HEADERS := $(wildcard *.h)
SOURCES := $(wildcard *.c)
OBJECTS := $(notdir $(SOURCES:.c=.o))

# Targets ---------------------------------------------------------------------

.PHONY: build, clean

# Link the interpreter.
$(NAME)$(EXT): $(OBJECTS)
	@ $(CC) $(CFLAGS) $^ -o $@

# Compile object files.
%.o: %.c $(HEADERS)
	@ $(CC) -c $(CFLAGS) -o $@ $<

build: $(NAME)$(EXT)

# Clean object files & executables.
clean:
	@ $(RM) $(OBJECTS)
	@ $(RM) $(NAME)$(EXT)
