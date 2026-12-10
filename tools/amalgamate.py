#!/usr/bin/env python3
"""Joins the library (src/) into one C file, for applications that would
rather add two files to their own build than link against a library.

Usage: tools/amalgamate.py [directory]

Writes nox.c and a copy of nox.h into the directory (build/single unless
another is given). nox.c holds every file of src/ in turn, with each
internal header put in place of the first #include that names it.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, "src")
HEADER = os.path.join(ROOT, "include", "nox.h")

INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"')

# What a file asks of the system before its first #include has to be asked
# before the first #include of the whole: src/lib_time.c wants the clock,
# src/number.c the locale functions.
PREAMBLE = """\
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
    #define _POSIX_C_SOURCE 200112L
#endif
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
    #define _GNU_SOURCE
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
    #define _DARWIN_C_SOURCE
#endif

#include "nox.h"
"""


def read(path):
    with open(path, encoding="utf-8") as file:
        return file.read().splitlines()


def expand(name, seen, out):
    """Appends a file of src/ to out, with its internal headers inlined."""
    if name in seen:
        return
    seen.add(name)
    out.append("/* ---- %s ---- */" % name)
    for line in read(os.path.join(SOURCE, name)):
        match = INCLUDE.match(line)
        if match is None:
            out.append(line)
        elif match.group(1) == "nox.h":
            continue  # The preamble has it.
        elif os.path.exists(os.path.join(SOURCE, match.group(1))):
            expand(match.group(1), seen, out)
            out.append("/* ---- %s, continued ---- */" % name)
        else:
            sys.exit("%s includes %s, which is not in src/" % (name, match.group(1)))
    out.append("")


def version():
    for line in read(HEADER):
        match = re.match(r'#define\s+NOX_VERSION_STRING\s+"([^"]+)"', line)
        if match:
            return match.group(1)
    sys.exit("include/nox.h has no NOX_VERSION_STRING")


def main():
    target = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "single")
    os.makedirs(target, exist_ok=True)

    out = [
        "/*",
        " * nox.c - the Nox scripting language %s in one file." % version(),
        " *",
        " * Made by tools/amalgamate.py from the files of src/: change those, not",
        " * this one. Compile it with nox.h beside it, and link the C math",
        " * library (-lm) where that is a library of its own.",
        " */",
    ]
    license = read(os.path.join(ROOT, "LICENSE.txt"))
    out += ["/*"] + [(" * " + line).rstrip() for line in license] + [" */", ""]
    out += PREAMBLE.splitlines() + [""]

    seen = set()
    sources = sorted(name for name in os.listdir(SOURCE) if name.endswith(".c"))
    for name in sources:
        expand(name, seen, out)

    with open(os.path.join(target, "nox.c"), "w", encoding="utf-8", newline="\n") as file:
        file.write("\n".join(out) + "\n")
    with open(os.path.join(target, "nox.h"), "w", encoding="utf-8", newline="\n") as file:
        file.write("\n".join(read(HEADER)) + "\n")
    print("%s: %d files of src/, %d lines" % (os.path.join(target, "nox.c"), len(seen), len(out)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
