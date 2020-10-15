# Makefile for building a single configuration of the interpreter. It expects
# variables to be passed in for:
#
# MODE         "debug" or "release".
# NAME		   Name of the executable.

MODE ?= release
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

default: build

# Link the interpreter.
$(NAME): $(OBJECTS)
	@ $(CC) $(CFLAGS) $^ -o $@

# Compile object files.
%.o: %.c $(HEADERS)
	@ $(CC) -c $(CFLAGS) -o $@ $<

build: $(NAME)

# Clean object files & executables.
clean:
	@ $(RM) $(OBJECTS)
	@ $(RM) $(NAME)
