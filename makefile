# Makefile for building a single configuration of the clox interpreter. It expects
# variables to be passed in for:
#
# MODE         "debug" or "release".
# NAME		   Name of the executable. (usualy clox)
# POSTFIX      postfix of the executable (.exe for windows, non for others)

MODE := release
NAME := clox

CFLAGS := -std=c99 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function

# Mode configuration.
ifeq ($(MODE),debug)
	CFLAGS += -O0 -DDEBUG -g
else
	CFLAGS += -O3 -flto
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

# Clean object files & executables.
clean:
	@ $(RM) $(OBJECTS)
	@ $(RM) $(NAME)$(POSTFIX)

