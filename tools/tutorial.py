#!/usr/bin/env python3
"""Checks that docs/tutorial.md shows the scripts of examples/tutorial as
they are, and what they print as their tests expect, so that the
tutorial cannot drift from what Nox does. `make test` runs the scripts
themselves (tools/test.py) and this check.

A step of the tutorial is a ```nox block whose first line names its file
(`// examples/tutorial/3_choices.nox`). The block is the file without its
`// What it prints:` part. The plain ``` block after it, if the file has
`// Expect:` lines, is those lines. Every file of examples/tutorial is
shown once.

Usage: tools/tutorial.py
"""
import pathlib, re, sys

DOCUMENT = pathlib.Path("docs/tutorial.md")
FOLDER = pathlib.Path("examples/tutorial")
TAIL = "\n// What it prints:\n"


def blocks(text):
    """The fenced blocks of a markdown text: (language, lines)."""
    found = []
    for match in re.finditer(r"^```(\w*)\n(.*?)^```$", text, re.M | re.S):
        found.append((match.group(1), match.group(2).rstrip("\n").split("\n")))
    return found


def main():
    problems = []
    shown = set()
    found = blocks(DOCUMENT.read_text(encoding="utf-8"))
    for i, (language, lines) in enumerate(found):
        name = re.fullmatch(r"// (examples/tutorial/\S+\.nox)", lines[0]) if language == "nox" else None
        if name is None:
            continue
        path = pathlib.Path(name.group(1))
        shown.add(path)
        if not path.exists():
            problems.append(f"{path}: shown in {DOCUMENT}, but there is no such file")
            continue
        source = path.read_text(encoding="utf-8")
        code, _, tail = source.partition(TAIL)
        if lines[1:] != code.rstrip("\n").split("\n"):
            problems.append(f"{path}: {DOCUMENT} shows other code than the file has")
        expected = re.findall(r"^// Expect: ?(.*)$", tail, re.M)
        if expected:
            after = found[i + 1] if i + 1 < len(found) else None
            if after is None or after[0] != "" or after[1] != expected:
                problems.append(f"{path}: the block after it in {DOCUMENT} is not what it prints: {expected}")
    for path in sorted(FOLDER.glob("*.nox")):
        if path not in shown:
            problems.append(f"{path}: not shown in {DOCUMENT}")
    for problem in problems:
        print(problem)
    print(f"Tutorial: {len(shown)} scripts " + ("shown as they are" if not problems else "differ"))
    sys.exit(1 if problems else 0)


main()
