#!/usr/bin/env python3
"""Checks that every list of the words of the language is whole: the
keywords of src/lexer.c, the types of src/object.c and the functions and
modules of docs/stdlib.md, which the editors color, the prompt completes and
the documents name.

Usage: tools/check_words.py
"""
import re
import sys


def read(path):
    with open(path, encoding="utf-8") as file:
        return file.read()


def keywords():
    return set(re.findall(r'\bWORD\("(\w+)"', read("src/lexer.c")))


def types():
    return set(re.findall(r'(\w+)"', re.search(r"\bkinds\[\w*\] = {(.*?)}", read("src/object.c"), re.S).group(1)))


def library():
    text = read("docs/stdlib.md")
    base = re.search(r"\n## Base functions\n.*?\n### ", text, re.S).group()
    modules = re.search(r"\n## Modules\n.*?\n## ", text, re.S).group()
    return set(re.findall(r"^\| `(\w+)\(", base, re.M)), set(re.findall(r"^### (\w+)$", modules, re.M))


def main():
    words = keywords()
    functions, modules = library()
    everything = words | functions | modules
    # Where a list is, how its lines look, and what has to be on them.
    lists = [
        ("docs/language.md", r"\n## Keywords\n.*?```\n(.*?)```", words),
        ("docs/language.md", r"`is` asks what kind (.*?)\n", types()),
        ("docs/grammar.md", r"\nKEYWORD +->(.*?);", words),
        ("docs/grammar.md", r"\nTYPE +->(.*?);", types()),
        ("cli/repl.c", r"\bkeywords\[\] = {(.*?)}", words),
        ("cli/repl.c", r"\bbaseNames\[\] = {(.*?)}", functions),
        ("cli/repl.c", r"\bmoduleNames\[\] = {(.*?)}", modules),
        ("editors/nano/nox.nanorc", r"\ncolor \w+ (.*?)(?=\n)", everything),
        ("editors/vim/syntax/nox.vim", r"\nsyn keyword \w+ (.*?)(?=\n)", everything),
        ("editors/vscode/syntaxes/nox.tmLanguage.json", r'"match": "(.*?)"\n', everything),
    ]
    faults = 0
    for path, pattern, wanted in lists:
        found = " ".join(re.findall(pattern, read(path), re.S)).replace("\\b", " ")
        missing = sorted(wanted - set(re.findall(r"\w+", found)))
        if missing:
            print("%s does not have: %s" % (path, ", ".join(missing)))
            faults += 1
    if faults == 0:
        print("Words of the language: %d in %d lists" % (len(everything), len(lists)))
    return min(faults, 1)


if __name__ == "__main__":
    sys.exit(main())
