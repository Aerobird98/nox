#!/usr/bin/env python3
"""Writes cli/stdlib_docs.h from docs/stdlib.md: the name, the call and the
line of description of every base function and every name of a built-in
module, for what the language server shows (nox --lsp: hover, completion,
signature help). docs/stdlib.md stays the one place they are written.

Usage: tools/stdlib_docs.py [--check]
  --check  only say whether cli/stdlib_docs.h is as it would be written
"""
import re
import sys

DOCUMENT = "docs/stdlib.md"
HEADER = "cli/stdlib_docs.h"


def entries(text):
    """(module, name, call or None, description) for each name of a table
    row: base functions have the module ""."""
    module = None
    for line in text.splitlines():
        if line.startswith("## "):
            module = "" if line == "## Base functions" else None
        elif line.startswith("### "):
            # The modules are the sections under ## Modules; the rest (### clone) is prose.
            name = line[4:].strip()
            module = name if re.fullmatch(r"[a-z0-9]+", name) and module != "" else module
        elif module is not None and line.startswith("| `"):
            cells = [cell.strip() for cell in line.strip().strip("|").split("|")]
            if len(cells) < 2:
                continue
            description = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", cells[1])
            for span in re.findall(r"`([^`]*)`", cells[0]):
                match = re.fullmatch(r"([A-Za-z_][A-Za-z0-9_]*)(\(.*\))?", span)
                if match:
                    yield module, match.group(1), span if match.group(2) else None, description


def quote(text):
    if text is None:
        return "NULL"
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def header(text):
    found = {}
    for module, name, call, description in entries(text):
        # A name called more than one way (random(), random(n)) has its calls together.
        if (module, name) in found:
            calls = found[(module, name)][0]
            found[(module, name)][0] = ", ".join(c for c in (calls, call) if c) or None
        else:
            found[(module, name)] = [call, description]
    rows = ["    {%s, %s, %s, %s}," % (quote(module), quote(name), quote(call), quote(description))
            for (module, name), (call, description) in found.items()]
    return (
        "/* Written by tools/stdlib_docs.py from docs/stdlib.md: change that, and\n"
        " * run the tool again. What the language server tells of the base\n"
        " * functions (module \"\") and of the names of the built-in modules. */\n\n"
        "typedef struct {\n"
        "    const char *module;\n"
        "    const char *name;\n"
        "    const char *call;  /* NULL for a name that is not called. */\n"
        "    const char *text;\n"
        "} StdlibDoc;\n\n"
        "static const StdlibDoc stdlibDocs[] = {\n" + "\n".join(rows) + "\n    {NULL, NULL, NULL, NULL},\n};\n"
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
        print("Standard library help: %d names" % (written.count("\n    {") - 1))
        return 0
    with open(HEADER, "w", encoding="utf-8", newline="\n") as file:
        file.write(written)
    return 0


if __name__ == "__main__":
    sys.exit(main())
