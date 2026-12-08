#!/usr/bin/env python3
"""Checks that docs/api.md names everything include/nox.h declares.

Usage: tools/check_api_docs.py [header] [document]
"""
import re
import sys


def main():
    header = sys.argv[1] if len(sys.argv) > 1 else "include/nox.h"
    document = sys.argv[2] if len(sys.argv) > 2 else "docs/api.md"
    with open(header, encoding="utf-8") as file:
        source = file.read()
    with open(document, encoding="utf-8") as file:
        text = file.read()

    # Comments mention names too; only declarations count.
    code = re.sub(r"/\*.*?\*/", "", source, flags=re.S)
    names = set(re.findall(r"\b(nox_[a-z0-9_]+)\s*\(", code))
    names |= set(re.findall(r"\b(Nox[A-Z][A-Za-z]+)\b", code))
    names |= set(re.findall(r"#define\s+(NOX_[A-Z0-9_]+)", code))

    missing = sorted(name for name in names if name not in text)
    if missing:
        print("%s does not mention: %s" % (document, ", ".join(missing)))
        return 1
    print("API reference: %d names documented" % len(names))
    return 0


if __name__ == "__main__":
    sys.exit(main())
