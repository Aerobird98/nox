#!/usr/bin/env python3
"""Tests the REPL of the nox command line interpreter.

Usage: python3 tools/test_repl.py ./nox

Each case pipes some input to the REPL and compares everything it printed
after the banner, prompts included, with what is expected. Standard error is
merged into the output, as on a terminal.

Where there is a pseudo-terminal (a pty, or ConPTY on Windows 10 and later),
the line editor the REPL uses on a terminal is tested too: each of those
cases types keys into a terminal and compares what its screen shows (the
text and the colors) with what is expected. tools/terminal.py drives the
terminal.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from terminal import Terminal, terminal_available  # noqa: E402

CASES = [
    # (name, input, expected output)
    ("statement", 'print("hi");\n', "×> hi\n×> \n"),
    ("expression is echoed", "1 + 2\n", "×> 3\n×> \n"),
    ("string is echoed quoted", '"a" .. "b"\n', '×> "ab"\n×> \n'),
    ("nil is not echoed", 'nil\nprint("x")\n', "×> ×> x\n×> \n"),
    ("expression statement is not echoed", "1 + 2;\n", "×> ×> \n"),
    ("globals persist", "var x = 10;\nx * 2\n", "×> ×> 20\n×> \n"),
    ("last semicolon may be left out", "var x = 1\nx = 5; x += 2\nx\n", "×> ×> ×> 7\n×> \n"),
    (
        "block continues on the next line",
        "fun f(a) {\n  return a + 1;\n}\nf(1)\n",
        "×> .. .. ×> 2\n×> \n",
    ),
    ("call continues on the next line", "print(\n1,\n2\n);\n", "×> .. .. .. 1 2\n×> \n"),
    ("string continues on the next line", 'var s = "a\nb";\n#s\n', "×> .. ×> 3\n×> \n"),
    ("comment continues on the next line", "/* open\nclose */ 7\n", "×> .. 7\n×> \n"),
    (
        "empty line gives up",
        "if true {\n\n1\n",
        "×> .. line 3: Unterminated block near end.\n×> 1\n×> \n",
    ),
    ("constant persists", "def Q = 1;\nQ\nQ = 2\n", "×> ×> 1\n×> line 1: Cannot assign to 'Q': it is a constant near 'Q'.\n×> \n"),
    ("syntax error", "1 +* 2\n3\n", "×> line 1: Expect expression near '*'.\n×> 3\n×> \n"),
    (
        "runtime error",
        "1 + nil\n2\n",
        "×> Error (type): Operands must be numbers (right operand is nil).\nline 1 in 'repl'\n×> 2\n×> \n",
    ),
    ("empty lines", "\n  \n1\n", "×> ×> ×> 1\n×> \n"),
    ("long line", "#\"" + "a" * 5000 + "\"\n", "×> 5000\n×> \n"),
    ("no trailing newline", "1 + 1", "×> 2\n×> \n"),
    ("list is echoed", '[1, "a"]\n', '×> [1, "a"]\n×> \n'),
]

UP = "\x1b[A"
DOWN = "\x1b[B"
RIGHT = "\x1b[C"
LEFT = "\x1b[D"
HOME = "\x1b[H"
END = "\x1b[F"
DELETE = "\x1b[3~"
CTRL_LEFT = "\x1b[1;5D"
ENTER = "\r"
TAB = "\t"
CTRL_A = "\x01"
CTRL_C = "\x03"
CTRL_D = "\x04"
# How the editor ends drawing a line: the cursor put in its column.
PROMPT_DRAWN = re.compile(rb"\r(\x1b\[\d+C)?$")
CTRL_E = "\x05"
CTRL_K = "\x0b"
CTRL_U = "\x15"
CTRL_W = "\x17"
BACKSPACE = "\x7f"

# The colors of the palette the editor uses.
RED, GREEN, YELLOW, MAGENTA, CYAN, GRAY = 1, 2, 3, 5, 6, 8

# Stands in [unexpected] for any colored character on the screen.
COLORED = object()


def lines(*texts):
    return list(texts)


# (name, sessions, expected, unexpected, colors). A session is a list of
# pieces typed one after the other; the editor takes a piece that arrives at
# once as pasted text, so the keys that act (Enter, Tab) are pieces of their
# own. Every session ends with Ctrl+D and sessions share a home directory.
#
# [expected] are lines the screen of the last session must show, in this
# order (others may come between them): a string is a whole line, a regular
# expression matches a whole line, and (line, {part: color}) also wants the
# first [part] of the line in that color. [unexpected] must not be anywhere
# on the screen.
TERMINAL_CASES = [
    ("insert in the middle", [["12", LEFT, "0", ENTER]], lines("×> 102", "102"), [], False),
    ("home and end", [["+ 1", HOME, "41 ", END, "0", ENTER]], lines("×> 41 + 10", "51"), [], False),
    ("ctrl+a and ctrl+e", [["+ 1", CTRL_A, "41 ", CTRL_E, "0", ENTER]], lines("×> 41 + 10", "51"), [], False),
    ("backspace and delete", [["1239", LEFT, BACKSPACE, LEFT, DELETE, ENTER]], lines("×> 19", "19"), [], False),
    (
        "delete to the start and the end",
        [["99 + 12 + 77", CTRL_LEFT, CTRL_LEFT, CTRL_U, RIGHT, RIGHT, CTRL_K, ENTER]],
        lines("×> 12", "12"),
        [],
        False,
    ),
    ("delete a word", [["1 + abc", CTRL_W, "2", ENTER]], lines("×> 1 + 2", "3"), [], False),
    ("utf-8", [['"áé"', LEFT, LEFT, BACKSPACE, ENTER]], lines('×> "é"', '"é"'), [], False),
    (
        "history",
        [["7 * 6", ENTER, "1", ENTER, UP, UP, ENTER]],
        lines("×> 7 * 6", "42", "×> 1", "1", "×> 7 * 6", "42"),
        [],
        False,
    ),
    ("history keeps the draft", [["5", ENTER, "8", UP, DOWN, ENTER]], lines("×> 5", "5", "×> 8", "8"), [], False),
    ("history is kept between sessions", [["40 + 2", ENTER], [UP, ENTER]], lines("×> 40 + 2", "42"), [], False),
    (
        "block continues, indented",
        [["fun f(a) {", ENTER, "return a + 1;", ENTER, "}", ENTER, "f(1)", ENTER]],
        lines("×> fun f(a) {", "..     return a + 1;", ".. }", "×> f(1)", "2"),
        ["Error", "line 1"],
        False,
    ),
    (
        "up moves inside the input",
        [["[1,", ENTER, "3]", UP, END, " 2,", ENTER]],
        lines("×> [1, 2,", ".. 3]", "[1, 2, 3]"),
        [],
        False,
    ),
    (
        "input of several lines comes back whole",
        [["fun g() {", ENTER, "return 9;", ENTER, "}", ENTER, "1", ENTER, UP, UP, ENTER, "g()", ENTER]],
        lines("×> fun g() {", "..     return 9;", ".. }", "×> 1", "1", "×> fun g() {", "..     return 9;", ".. }", "×> g()", "9"),
        ["Error"],
        False,
    ),
    (
        "empty line gives up",
        [["if true {", ENTER, ENTER, "3", ENTER]],
        lines("×> if true {", "..", "line 2: Unterminated block near end.", "×> 3", "3"),
        [],
        False,
    ),
    (
        "pasted lines stay together",
        [["var a = [\n  1,\n  2\n];", ENTER, "a", ENTER]],
        lines("×> var a = [", "..   1,", "..   2", ".. ];", "×> a", "[1, 2]"),
        ["Error"],
        False,
    ),
    ("ctrl+c abandons the input", [["1 +", CTRL_C, "5", ENTER]], lines("×> 1 +^C", "×> 5", "5"), [], False),
    (
        "ctrl+c stops a script",
        [["for {}", ENTER, CTRL_C, "6", ENTER]],
        lines("×> for {}", re.compile(r"(\^C)?Error \(interrupt\).*"), "×> 6", "6"),
        [],
        False,
    ),
    ("tab completes a name", [["pri", TAB, "(4);", ENTER]], lines("×> print(4);", "4"), [], False),
    (
        "tab completes a module and a member",
        [["import mat", TAB, ";", ENTER, "math.fl", TAB, "(2.5)", ENTER]],
        lines("×> import math;", "×> math.floor(2.5)", "2"),
        ["Error"],
        False,
    ),
    (
        "tab lists what fits",
        [["import math;", ENTER, "math.s", TAB, "qrt(9)", ENTER]],
        lines("×> math.s", "seed  sign  sin  sqrt", "×> math.sqrt(9)", "3"),
        [],
        False,
    ),
    (
        "tab completes a name typed before",
        [["var counter = 7;", ENTER, "cou", TAB, ENTER]],
        lines("×> var counter = 7;", "×> counter", "7"),
        [],
        False,
    ),
    ("tab indents at the start of a line", [[TAB, "8", ENTER]], lines("×>     8", "8"), [], False),
    (
        "long line wraps",
        [['#"' + "a" * 150 + '"', CTRL_A, "1 + ", ENTER]],
        lines('×> 1 + #"' + "a" * 71, "a" * 79 + '"', "151"),
        [],
        False,
    ),
    (
        "colors",
        [['var s = "a"; // c', ENTER, "s", ENTER, "[1, nil]", ENTER, "1 +* 2", ENTER]],
        lines(
            ('×> var s = "a"; // c', {"×>": CYAN, "var": MAGENTA, '"a"': GREEN, "// c": GRAY, "s =": None}),
            ('"a"', {'"a"': GREEN}),
            ("[1, nil]", {"1": YELLOW, "nil": YELLOW}),
            ("line 1: Expect expression near '*'.", {"line 1: Expect expression near '*'.": RED}),
        ),
        [],
        True,
    ),
    ("no colors", [['var s = "a";', ENTER]], lines('×> var s = "a";'), [COLORED], False),
]


def run_session(nox, pieces, home, colors):
    env = dict(os.environ, TERM="xterm", HOME=home)
    env.pop("NO_COLOR", None)
    if not colors:
        env["NO_COLOR"] = "1"

    # Windows draws its pseudo console's screen on a timer: give it longer.
    slow = 3 if os.name == "nt" else 1
    terminal = Terminal(nox, env)
    terminal.settle(0.3 * slow, first=True)
    for piece in pieces + [CTRL_D]:
        before = len(terminal.impl.output) if os.name != "nt" else 0
        terminal.write(piece)
        # Longer after the keys that run something: what comes next must
        # not arrive before the editor is back, or it would count as pasted.
        terminal.settle((0.15 if piece in (ENTER, TAB, CTRL_C) else 0.03) * slow)
        if piece == ENTER and os.name != "nt":
            # A busy machine may stay quiet that long while the line still
            # runs, and the terminal would echo the next key itself. The
            # editor is back once the last thing drawn is its cursor. That
            # has to be drawn after the key: the cursor of the line just
            # typed looks the same.
            waited = 0
            while waited < 5 and not (
                len(terminal.impl.output) > before and PROMPT_DRAWN.search(terminal.impl.output[-16:])
            ):
                terminal.settle(0.05)
                waited += 0.05
    return terminal.finish()


# What the editor writes for a key on a row in one colour: only what the key
# changes, because a screen reader speaks whatever is written. Each is a key
# and the bytes that answer it, in one session.
WRITTEN = [
    ("a typed letter", "v", b"v"),
    ("the next letter", "a", b"a"),
    ("a letter of two bytes", "\u00e9", "\u00e9".encode()),
    ("a letter taken back", BACKSPACE, b"\x1b[1D\x1b[K"),
    ("a step left", LEFT, b"\x1b[1D"),
    ("a letter put in before the end", "x", b"\x1b[Kxa\x1b[1D"),
    ("the way to the end", CTRL_E, b"\x1b[1C"),
    ("a word taken back", CTRL_W, b"\x1b[3D\x1b[K"),
]


def run_written_cases(nox):
    """What is written for each key of WRITTEN; returns how many are wrong.
    Only where the terminal passes on the program's own bytes."""
    env = dict(os.environ, TERM="xterm", NO_COLOR="1", HOME=tempfile.mkdtemp())
    terminal = Terminal(nox, env)
    terminal.settle(0.3, first=True)
    failed = 0
    for name, key, expected in WRITTEN:
        before = len(terminal.impl.output)
        terminal.write(key)
        terminal.settle(0.15)
        written = bytes(terminal.impl.output[before:])
        if written != expected:
            failed += 1
            print("FAIL repl on a terminal: %s writes %r, not %r" % (name, written, expected))
    terminal.write(CTRL_C)
    terminal.settle(0.15)
    terminal.write(CTRL_D)
    terminal.finish()
    shutil.rmtree(env["HOME"], ignore_errors=True)
    return failed


def check_screen(screen, expected, unexpected):
    """Returns what is wrong with the screen, or None."""
    rows = screen.rows()
    position = 0
    for item in expected:
        text, parts = item if isinstance(item, tuple) else (item, {})
        for index in range(position, len(rows)):
            row = rows[index][0]
            if text.fullmatch(row) if isinstance(text, re.Pattern) else row == text:
                break
        else:
            return "missing line %r" % (text.pattern if isinstance(text, re.Pattern) else text)
        position = index + 1
        row, row_colors = rows[index]
        for part, color in parts.items():
            start = row.find(part)
            shown = set(row_colors[start + i] for i in range(len(part)) if part[i] != " ")
            if start < 0 or shown != {color}:
                return "in line %r, %r is in color %r, not %r" % (row, part, sorted(shown, key=str), color)

    whole = "\n".join(row for row, _ in rows)
    for item in unexpected:
        if item is COLORED:
            if any(color is not None for _, row_colors in rows for color in row_colors):
                return "has colors"
        elif item in whole:
            return "has %r" % item
    return None


def run_terminal_cases(nox):
    failed = 0
    for name, sessions, expected, unexpected, colors in TERMINAL_CASES:
        home = tempfile.mkdtemp()
        try:
            for pieces in sessions:
                status, screen, output = run_session(nox, pieces, home, colors)
        finally:
            shutil.rmtree(home, ignore_errors=True)

        problem = check_screen(screen, expected, unexpected)
        if problem is None and status != 0:
            problem = "exit status %d" % status

        if problem is not None:
            failed += 1
            print("FAIL repl on a terminal: %s" % name)
            print("  %s" % problem)
            print("  screen:")
            for row, _ in screen.rows():
                print("    |%s" % row)
            print("  output: %r" % output[-3000:])

    return failed


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2

    failed = 0
    for name, source, expected in CASES:
        result = subprocess.run(
            [sys.argv[1]],
            input=source.encode(),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=30,
        )
        output = result.stdout.decode().replace("\r\n", "\n")
        # Drop the banner line.
        output = output.split("\n", 1)[1] if "\n" in output else ""
        if output != expected or result.returncode != 0:
            failed += 1
            print("FAIL repl: %s" % name)
            print("  expected: %r" % expected)
            print("  actual:   %r (exit code %d)" % (output, result.returncode))

    count = len(CASES)
    if terminal_available():
        failed += run_terminal_cases(os.path.abspath(sys.argv[1]))
        count += len(TERMINAL_CASES)
        if os.name != "nt":
            failed += run_written_cases(os.path.abspath(sys.argv[1]))
            count += len(WRITTEN)

    if failed:
        print("REPL tests: %d of %d failed" % (failed, count))
        return 1

    print("REPL tests: %d passed" % count)
    return 0


if __name__ == "__main__":
    sys.exit(main())
