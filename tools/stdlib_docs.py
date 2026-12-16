#!/usr/bin/env python3
"""Writes cli/stdlib_docs.h: the text of docs/stdlib.md as a C string, which
the language server (nox --lsp) reads its help on the standard library
from, the same way it reads the documents an application gives of its
own modules. So docs/stdlib.md stays the one place it is written.

Usage: tools/stdlib_docs.py [--check]
  --check  only say whether cli/stdlib_docs.h is as it would be written
"""
import sys

DOCUMENT = "docs/stdlib.md"
HEADER = "cli/stdlib_docs.h"


def header(text):
    lines = []
    for line in text.splitlines(True):
        escaped = line.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")
        lines.append('    "%s",' % escaped)
    # A line a string: a compiler need not take a longer one than 4095 bytes.
    return (
        "/* Written by tools/stdlib_docs.py from docs/stdlib.md: change that, and\n"
        " * run the tool again. Its lines, one a string. */\n\n"
        "static const char *const stdlibDocument[] = {\n" + "\n".join(lines) + "\n    NULL,\n};\n"
    )


def main():
    with open(DOCUMENT, encoding="utf-8") as file:
        written = header(file.read())
    if "--check" in sys.argv[1:]:
        try:
            with open(HEADER, encoding="utf-8") as file:
                current = file.read()
        except OSError:
            current = None
        if current != written:
            print("%s is not as %s says: run tools/stdlib_docs.py" % (HEADER, DOCUMENT))
            return 1
        print("Standard library help: up to date")
        return 0
    with open(HEADER, "w", encoding="utf-8", newline="\n") as file:
        file.write(written)
    return 0


if __name__ == "__main__":
    sys.exit(main())
