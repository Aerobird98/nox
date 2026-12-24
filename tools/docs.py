#!/usr/bin/env python3
"""Checks the documents of the repository against the rules of
CONTRIBUTING.md ("Documentation"): what can be counted of them, and every
link between them.

Usage: tools/docs.py [--write] [--list PAGE] [--reflow PAGE] [--root FOLDER]
  --write   writes tools/docs.txt anew from the pages as they are
  --list    prints every finding of one page with its line
  --reflow  breaks the lines of one page anew, a sentence a line; no word
            of it changes
  --root    checks another repository (its git files, its tools/docs.txt)

For each page (a tracked .md file) it counts:
  sentences   sentences of more than 25 words
  paragraphs  paragraphs of more than 5 sentences
  cells       table cells of more than 25 words
  lines       lines of prose that are not one whole sentence
  words       the words of its prose (tables and code aside)

tools/docs.txt holds what each page is allowed. A page may only get better:
the check fails when a count is over its allowance, and also when it is
under, until --write lowers the allowance. A page that is not listed must
have no finding and no more than 1500 words (the README.md of the
repository: 800). A page listed
as `free` keeps its own voice and is checked for its links alone. A page
listed as `log VERSION` is a changelog: every entry of a version newer
than VERSION is one sentence of at most 30 words.

A piece of code in backquotes counts as one word, and so does a link.

It also counts the first comment of every source file (C, C++, Nox,
Python, shell, CMake): the lines of comment the file begins with, which
are 8 at the most. A file listed as `head LINES` is allowed that many.
"""
import os
import re
import sys

from format import files

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ALLOWED = os.path.join("tools", "docs.txt")
COUNTS = ["sentences", "paragraphs", "cells", "lines", "words"]
SENTENCE_WORDS = 25
PARAGRAPH_SENTENCES = 5
CELL_WORDS = 25
ENTRY_WORDS = 30
PAGE_WORDS = 1500
README_WORDS = 800
HEAD_LINES = 8
SOURCES = {"*.c": "//", "*.h": "//", "*.cpp": "//", "*.hpp": "//", "*.nox": "//", "*.py": "#", "*.sh": "#",
           "*.cmake": "#"}

CODE = re.compile(r"`[^`]*`")
LINK = re.compile(r"!?\[([^\]]*)\]\(([^)\s]*)[^)]*\)")
REFERENCE = re.compile(r"^\s*\[[^\]]+\]:\s*(\S+)")
SENTENCE_END = re.compile(r"[.!?][\"')\]*_]*(\s+)(?=[\"'(\[*_]*[A-Z`])")
MARKER = re.compile(r"^\s*(?:[-*+]|\d+\.)\s+(?:\[[ xX]\]\s+)?")
HEADING = re.compile(r"^(#{1,6})\s+(.*?)\s*#*\s*$")
VERSION = re.compile(r"^##\s+(\d+(?:\.\d+)*)")


def pages(root):
    """The .md files of the repository at [root], as its paths."""
    return sorted(os.path.relpath(path, root).replace(os.sep, "/") for path in files(root, "*.md"))


def plain(text):
    """[text] with each piece of code and each link as one word."""
    text = CODE.sub("`c`", text)
    text = LINK.sub(lambda found: "`l`" if found.group(1) else "", text)
    return text


def cut(text):
    """[text] cut where one sentence ends and the next begins."""
    parts = []
    start = 0
    for end in SENTENCE_END.finditer(text):
        parts.append(text[start:end.start(1)])
        start = end.end(1)
    parts.append(text[start:])
    return parts


def words(text):
    """How many words [text] has: what is left of it with a letter or a
    digit in it."""
    return sum(1 for word in plain(text).split() if re.search(r"\w", word))


def sentences(text):
    """The sentences of a piece of prose."""
    return [part for part in cut(plain(text).strip()) if part.strip()]


def fenced(bare, number):
    """What closes the block that the line [bare] opens, or None: a block
    of code, or the front matter (the fields a page may begin with)."""
    if number == 1 and bare == "---":
        return bare
    opened = re.match(r"^(`{3,}|~{3,})", bare)
    return opened.group(1) if opened else None


def blocks(lines):
    """Cuts a page into what the rules count: ("prose", line, lines) for a
    paragraph or one item of a list, ("row", line, cells) for a row of a
    table, ("heading", line, text). Code blocks, quotations, comments, the
    front matter and the targets of reference links are left out."""
    found = []
    fence = None
    comment = False
    prose = None

    def close():
        nonlocal prose
        if prose:
            found.append(("prose", prose[0], prose[1]))
        prose = None

    for number, line in enumerate(lines, 1):
        bare = line.strip()
        if fence:
            if bare.startswith(fence):
                fence = None
            continue
        if comment:
            comment = "-->" not in bare
            continue
        opened = fenced(bare, number)
        if opened:
            close()
            fence = opened
            continue
        if bare.startswith("<!--"):
            close()
            comment = "-->" not in bare
            continue
        if bare.startswith(">"):
            # A quotation is someone else's words: it stays as it is.
            close()
            continue
        if not bare or REFERENCE.match(bare) or re.match(r"^</?\w+[^>]*>$", bare):
            close()
            continue
        heading = HEADING.match(bare)
        if heading:
            close()
            found.append(("heading", number, heading.group(2)))
            continue
        if bare.startswith("|"):
            close()
            cells = [cell.strip() for cell in bare.strip("|").split("|")]
            if not all(re.match(r"^:?-+:?$", cell) for cell in cells):
                found.append(("row", number, cells))
            continue
        marker = MARKER.match(bare)
        if marker:
            close()
            bare = bare[marker.end():]
        if prose is None:
            prose = (number, [])
        prose[1].append(bare)
    close()
    return found


def findings(lines):
    """What the rules find in a page: a list of (count, line, text)."""
    found = []
    for kind, number, content in blocks(lines):
        if kind == "row":
            for cell in content:
                if words(cell) > CELL_WORDS:
                    found.append(("cells", number, "a cell of %d words" % words(cell)))
        elif kind == "prose":
            whole = sentences(" ".join(content))
            for sentence in whole:
                if words(sentence) > SENTENCE_WORDS:
                    # The line it starts on, where the lines can tell.
                    starts = [at for at, line in enumerate(content) if plain(line).strip().startswith(sentence[:20])]
                    found.append(("sentences", number + (starts[0] if starts else 0), "a sentence of %d words" %
                                  words(sentence)))
            if len(whole) > PARAGRAPH_SENTENCES:
                found.append(("paragraphs", number, "a paragraph of %d sentences" % len(whole)))
            for at, line in enumerate(content):
                alone = sentences(line)
                if len(alone) != 1 or alone[0].strip() not in [one.strip() for one in whole]:
                    found.append(("lines", number + at, "not one whole sentence: %s..." % line[:40]))
    return found


def counted(lines):
    """The counts of a page, by their names."""
    counts = dict.fromkeys(COUNTS, 0)
    for count, _, _ in findings(lines):
        counts[count] += 1
    for kind, _, content in blocks(lines):
        if kind == "prose":
            counts["words"] += words(" ".join(content))
    return counts


def entries(lines, since):
    """What is wrong with the entries of a changelog newer than the version
    [since]: a list of (line, text)."""
    found = []
    newer = True
    for kind, number, content in blocks(lines):
        if kind == "heading":
            version = VERSION.match("## " + content)
            if version and version.group(1) == since:
                newer = False
        elif kind == "prose" and newer and lines[number - 1].lstrip().startswith("-"):
            text = " ".join(content)
            if len(sentences(text)) != 1:
                found.append((number, "an entry of %d sentences" % len(sentences(text))))
            elif words(text) > ENTRY_WORDS:
                found.append((number, "an entry of %d words" % words(text)))
    return found


def reflow(lines):
    """The lines of a page with every paragraph and every item of a list
    broken anew, a sentence a line. A paragraph with a line break of its
    own (two spaces or a backslash at the end of a line) stays as it is."""
    out = []
    run = []
    fence = None
    comment = False

    def close():
        if not run:
            return
        if any(line.endswith("  ") or line.endswith("\\") for line in run[:-1]):
            out.extend(run)
        else:
            first = re.match(r"^(\s*(?:>\s*)*)((?:[-*+]|\d+\.)\s+(?:\[[ xX]\]\s+)?)?", run[0])
            lead = first.group(1) + (first.group(2) or "")
            rest = first.group(1) + " " * len(first.group(2) or "")
            text = " ".join([run[0][len(lead):].strip()] + [re.sub(r"^\s*(?:>\s*)*", "", line).strip()
                                                            for line in run[1:]])
            kept = []

            def keep(found):
                kept.append(found.group(0))
                return "`\0%d\0`" % (len(kept) - 1)

            hidden = LINK.sub(keep, CODE.sub(keep, text))
            for at, sentence in enumerate(cut(hidden)):
                while "\0" in sentence:
                    sentence = re.sub("`\0(\\d+)\0`", lambda found: kept[int(found.group(1))], sentence)
                out.append((lead if at == 0 else rest) + sentence.strip())
        del run[:]

    for number, line in enumerate(lines, 1):
        bare = line.strip()
        if fence:
            out.append(line)
            if bare.startswith(fence):
                fence = None
            continue
        if comment:
            out.append(line)
            comment = "-->" not in bare
            continue
        opened = fenced(bare, number)
        quoted = bare.lstrip("> ").strip()
        if opened or bare.startswith("<!--"):
            close()
            out.append(line)
            fence = opened
            comment = not opened and "-->" not in bare
        elif (bare.startswith(">") or not quoted or REFERENCE.match(bare) or re.match(r"^</?\w+[^>]*>$", bare) or HEADING.match(quoted)
              or quoted.startswith("|")):
            close()
            out.append(line)
        else:
            if MARKER.match(quoted):
                close()
            run.append(line)
    close()
    return out


def slug(heading):
    """The anchor GitHub gives a heading."""
    text = LINK.sub(lambda found: found.group(1), heading)
    text = re.sub(r"[`*_]", "", text).strip().lower()
    text = re.sub(r"[^\w\- ]", "", text)
    return text.replace(" ", "-")


def anchors(lines):
    """Every anchor of a page: a heading that comes again gets a number."""
    seen = {}
    found = set()
    for kind, _, content in blocks(lines):
        if kind == "heading":
            name = slug(content)
            again = seen.get(name, 0)
            seen[name] = again + 1
            found.add(name if again == 0 else "%s-%d" % (name, again))
    return found


def targets(lines):
    """Every link of a page that stays in the repository: (line, target)."""
    found = []
    fence = None
    for number, line in enumerate(lines, 1):
        bare = line.strip()
        if fence:
            if bare.startswith(fence):
                fence = None
            continue
        opened = fenced(bare, number)
        if opened:
            fence = opened
            continue
        line = CODE.sub("", line)
        reference = REFERENCE.match(line)
        links = [reference.group(1)] if reference else [found.group(2) for found in LINK.finditer(line)]
        for target in links:
            if target and not re.match(r"^[a-z][a-z0-9+.-]*:", target):
                found.append((number, target))
    return found


def broken(root, page, lines, read):
    """The links of a page that lead nowhere: a list of (line, text)."""
    found = []
    for number, target in targets(lines):
        path, _, anchor = target.partition("#")
        there = os.path.normpath(os.path.join(os.path.dirname(page), path)) if path else page
        if not os.path.exists(os.path.join(root, there)):
            found.append((number, "no such file: %s" % target))
        elif anchor and there.endswith(".md") and anchor not in anchors(read(there)):
            found.append((number, "no such heading: %s" % target))
    return found


def sources(root):
    """The source files of the repository at [root]: path -> the mark its
    comments begin with."""
    found = {}
    for pattern, mark in SOURCES.items():
        for path in files(root, pattern):
            found[os.path.relpath(path, root).replace(os.sep, "/")] = mark
    return found


def head(lines, mark):
    """How many lines of comment a file begins with: its first comment, a
    `#!` line aside. A comment between `/*` and `*/` counts too, but for
    a last line that only closes it."""
    at = 1 if lines and lines[0].startswith("#!") else 0
    if mark == "//" and at < len(lines) and lines[at].startswith("/*"):
        count = 0
        for line in lines[at:]:
            if line.strip() != "*/":
                count += 1
            if "*/" in line:
                break
        return count
    count = 0
    while at + count < len(lines) and lines[at + count].startswith(mark):
        if mark == "#" and re.match(r"#\s*(pragma|include|if|define|undef)", lines[at + count]):
            break
        count += 1
    return count


def allowances(root):
    """What tools/docs.txt allows each page: `free`, ("log", version), or
    its counts by their names."""
    allowed = {}
    path = os.path.join(root, ALLOWED)
    if not os.path.exists(path):
        return allowed
    with open(path, encoding="utf-8") as file:
        for line in file:
            parts = line.split("#")[0].split()
            if not parts:
                continue
            if parts[1] == "free":
                allowed[parts[0]] = "free"
            elif parts[1] == "head":
                allowed[parts[0]] = ("head", int(parts[2]))
            elif parts[1] == "log":
                allowed[parts[0]] = ("log", parts[2])
            else:
                allowed[parts[0]] = dict(zip(COUNTS, [int(part) for part in parts[1:]]))
    return allowed


def norm(page):
    """The counts a page is to come to."""
    counts = dict.fromkeys(COUNTS, 0)
    counts["words"] = README_WORDS if page == "README.md" else PAGE_WORDS
    return counts


def write(root, allowed, measured, heads):
    """Writes tools/docs.txt from the counts measured, keeping the pages
    that are free and the changelogs as they are listed. [heads] are the
    first comments that are too long: path -> lines."""
    width = max(len(page) for page in list(measured) + list(heads)) + 2
    with open(os.path.join(root, ALLOWED), "w", encoding="utf-8", newline="\n") as file:
        file.write("# What tools/docs.py allows each page, and each first comment of a source\n")
        file.write("# file (`head`), that is not yet as CONTRIBUTING.md asks. Written by\n")
        file.write("# `python3 tools/docs.py --write`; a count only goes down.\n")
        file.write("# %s%s\n" % ("page".ljust(width - 2), "".join(name.rjust(11) for name in COUNTS)))
        for page in sorted(measured):
            kept = allowed.get(page)
            if kept == "free":
                file.write("%sfree\n" % page.ljust(width))
            elif isinstance(kept, tuple):
                file.write("%slog %s\n" % (page.ljust(width), kept[1]))
            else:
                counts = dict(measured[page])
                counts["words"] = max(counts["words"], norm(page)["words"])
                if counts != norm(page):
                    file.write("%s%s\n" % (page.ljust(width), "".join(str(counts[name]).rjust(11) for name in COUNTS)))
        for path in sorted(heads):
            file.write("%shead %d\n" % (path.ljust(width), heads[path]))


def main():
    arguments = sys.argv[1:]
    root = ROOT
    if "--root" in arguments:
        at = arguments.index("--root")
        root = os.path.abspath(arguments[at + 1])
        del arguments[at:at + 2]
    cache = {}

    def read(page):
        if page not in cache:
            with open(os.path.join(root, page), encoding="utf-8") as file:
                cache[page] = file.read().split("\n")
        return cache[page]

    if "--list" in arguments:
        page = arguments[arguments.index("--list") + 1]
        for count, number, text in sorted(findings(read(page)), key=lambda finding: finding[1]):
            print("%s:%d: %s" % (page, number, text))
        return 0

    if "--reflow" in arguments:
        page = arguments[arguments.index("--reflow") + 1]
        broken_anew = "\n".join(reflow(read(page)))
        with open(os.path.join(root, page), "w", encoding="utf-8", newline="\n") as file:
            file.write(broken_anew)
        return 0

    allowed = allowances(root)
    measured = {}
    failed = []
    for page in pages(root):
        lines = read(page)
        for number, text in broken(root, page, lines, read):
            failed.append("%s:%d: %s" % (page, number, text))
        kept = allowed.get(page)
        if kept == "free":
            measured[page] = None
            continue
        if isinstance(kept, tuple):
            measured[page] = None
            for number, text in entries(lines, kept[1]):
                failed.append("%s:%d: %s (one sentence of at most %d words)" % (page, number, text, ENTRY_WORDS))
            continue
        counts = counted(lines)
        measured[page] = counts
        limits = kept or norm(page)
        for name in COUNTS:
            if counts[name] > limits[name]:
                failed.append("%s: %d %s, %d allowed (python3 tools/docs.py --list %s)" %
                              (page, counts[name], name, limits[name], page))
            elif name != "words" and counts[name] < limits[name] and "--write" not in arguments:
                failed.append("%s: %d %s, better than the %d allowed: run python3 tools/docs.py --write" %
                              (page, counts[name], name, limits[name]))

    heads = {}
    for path, mark in sorted(sources(root).items()):
        count = head(read(path), mark)
        kept = allowed.get(path)
        limit = kept[1] if isinstance(kept, tuple) and kept[0] == "head" else HEAD_LINES
        if count > HEAD_LINES:
            heads[path] = count
        if count > limit:
            failed.append("%s: a first comment of %d lines, %d allowed" % (path, count, limit))
        elif limit > HEAD_LINES and count < limit and "--write" not in arguments:
            failed.append("%s: a first comment of %d lines, better than the %d allowed: run python3 tools/docs.py --write" %
                          (path, count, limit))

    if "--write" in arguments:
        write(root, allowed, measured, heads)
        failed = [line for line in failed if "no such" in line or "one sentence of" in line]
    for line in failed:
        print(line)
    if failed:
        return 1
    print("docs: %d pages are as allowed" % len(measured))
    return 0


if __name__ == "__main__":
    sys.exit(main())
