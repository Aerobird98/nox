# Makefile for building a single configuration of the interpreter. It expects
# some optional variables to be passed in for:
#
# MODE         "debug" or "release".
# NAME         Name of the executable.

MODE ?= release
NAME ?= nox

CC ?= gcc
RM ?= rm -f

CFLAGS := -std=c99 -Wpedantic -Werror -Wall -Wextra -Wno-unused-parameter

# Mode configuration.
ifeq ($(MODE),debug)
	CFLAGS += -Og -g3 -DDEBUG
else
	CFLAGS += -O3
endif

# Files.
HEADERS := $(wildcard *.h)
SOURCES := $(wildcard *.c)
OBJECTS := $(notdir $(SOURCES:.c=.o))

# Targets ---------------------------------------------------------------------

.PHONY: clean

# Link the interpreter.
$(NAME): $(OBJECTS)
	@ $(CC) $(CFLAGS) $^ -o $@

# Compile object files.
%.o: %.c $(HEADERS)
	@ $(CC) -c $(CFLAGS) -o $@ $<

# Clean all built files.
clean:
	@ $(RM) $(OBJECTS)
	@ $(RM) $(NAME)
