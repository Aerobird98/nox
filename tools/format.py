#!/usr/bin/env python3
"""Writes every Nox script of the repository the one way (nox -f): the
.nox files git knows, and the ```nox blocks of its Markdown files. With
--check it changes nothing and fails, naming them, if any is not written
so. A script the formatter cannot read as tokens (a test of a syntax
error) is left as it is.

Usage: tools/format.py [--check] [--root FOLDER] [path/to/nox]

--root formats another repository (its git files), with this nox: an
application that embeds Nox runs it from its copy of Nox.
"""
import fnmatch
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
BLOCK = re.compile(r"^```nox\n(.*?)^```$", re.M | re.S)


def formatted(nox, text):
    """The text written the one way, or None if it cannot be read."""
    with tempfile.NamedTemporaryFile("w", suffix=".nox", delete=False, encoding="utf-8") as file:
        file.write(text)
    try:
        run = subprocess.run([nox, "-f", file.name], capture_output=True, text=True)
        if run.returncode != 0:
            return None
        with open(file.name, encoding="utf-8") as done:
            return done.read()
    finally:
        os.remove(file.name)


# Folders a walk passes over: builds, copies of other repositories.
SKIPPED = ("build", "extern", "node_modules")


def files(root, pattern):
    """The files of the repository at [root] that match [pattern] ("*.nox"):
    those git knows, or where there is no git (Termux, a source archive)
    those of the folder, builds and other repositories left out."""
    try:
        listed = subprocess.run(["git", "ls-files", "-z", pattern], cwd=root, capture_output=True, text=True,
                                check=True).stdout
        return [os.path.join(root, name) for name in listed.split("\0") if name]
    except (OSError, subprocess.CalledProcessError):
        pass
    found = []
    for folder, folders, names in os.walk(root):
        folders[:] = sorted(f for f in folders if not f.startswith(".") and f not in SKIPPED)
        found += [os.path.join(folder, name) for name in sorted(names) if fnmatch.fnmatch(name, pattern)]
    return found


def main():
    arguments = sys.argv[1:]
    check = "--check" in arguments
    arguments = [a for a in arguments if a != "--check"]
    root = ROOT
    if "--root" in arguments:
        at = arguments.index("--root")
        root = os.path.abspath(arguments[at + 1])
        del arguments[at:at + 2]
    nox = os.path.abspath(arguments[0] if arguments else os.path.join(ROOT, "nox"))
    unformatted = []
    for path in files(root, "*.nox"):
        with open(path, encoding="utf-8") as file:
            text = file.read()
        done = formatted(nox, text)
        if done is not None and done != text:
            unformatted.append(path)
            if not check:
                with open(path, "w", encoding="utf-8") as file:
                    file.write(done)
    for path in files(root, "*.md"):
        with open(path, encoding="utf-8") as file:
            text = file.read()
        def block(match):
            done = formatted(nox, match.group(1))
            return "```nox\n" + (done if done is not None else match.group(1)) + "```"
        done = BLOCK.sub(block, text)
        if done != text:
            unformatted.append(path)
            if not check:
                with open(path, "w", encoding="utf-8") as file:
                    file.write(done)
    names = [os.path.relpath(path, root) for path in unformatted]
    if check:
        for name in names:
            print("FAIL format: %s is not formatted (tools/format.py)" % name)
        if names:
            return 1
        print("Format: every script is formatted")
    else:
        print("Formatted %d files" % len(names))
    return 0


if __name__ == "__main__":
    sys.exit(main())
