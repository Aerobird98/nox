#!/usr/bin/env python3
"""Tests the REPL of the nox command line interpreter.

Usage: python3 tools/test_repl.py ./nox

Each case pipes some input to the REPL and compares everything it printed
after the banner, prompts included, with what is expected. Standard error is
merged into the output, as on a terminal.

Where there are pseudo-terminals (not on Windows), the line editor the REPL
uses on a terminal is tested too: each of those cases types keys into a
terminal and looks for what must, and must not, show up on it.
"""

import os
import re
import select
import shutil
import subprocess
import sys
import tempfile
import time

try:
    import fcntl
    import pty
    import struct
    import termios
except ImportError:
    pty = None

CASES = [
    # (name, input, expected output)
    ("statement", 'print("hi");\n', "x> hi\nx> \n"),
    ("expression is echoed", "1 + 2\n", "x> 3\nx> \n"),
    ("string is echoed quoted", '"a" .. "b"\n', 'x> "ab"\nx> \n'),
    ("nil is not echoed", 'nil\nprint("x")\n', "x> x> x\nx> \n"),
    ("expression statement is not echoed", "1 + 2;\n", "x> x> \n"),
    ("globals persist", "var x = 10;\nx * 2\n", "x> x> 20\nx> \n"),
    ("assignment is echoed", "var x = 1;\nx = 5\n", "x> x> 5\nx> \n"),
    (
        "block continues on the next line",
        "fun f(a) {\n  return a + 1;\n}\nf(1)\n",
        "x> .. .. x> 2\nx> \n",
    ),
    ("call continues on the next line", "print(\n1,\n2\n);\n", "x> .. .. .. 1 2\nx> \n"),
    ("string continues on the next line", 'var s = "a\nb";\n#s\n', "x> .. x> 3\nx> \n"),
    ("comment continues on the next line", "/* open\nclose */ 7\n", "x> .. 7\nx> \n"),
    (
        "empty line gives up",
        "if true {\n\n1\n",
        "x> .. line 3: Unterminated block near end.\nx> 1\nx> \n",
    ),
    ("constant persists", "def Q = 1;\nQ\nQ = 2\n", "x> x> 1\nx> line 1: Cannot assign to constant 'Q' near 'Q'.\nx> \n"),
    ("syntax error", "1 +* 2\n3\n", "x> line 1: Expect expression near '*'.\nx> 3\nx> \n"),
    (
        "runtime error",
        "1 + nil\n2\n",
        "x> Error (type): Operands must be numbers (right operand is nil).\nline 1 in 'repl'\nx> 2\nx> \n",
    ),
    ("empty lines", "\n  \n1\n", "x> x> x> 1\nx> \n"),
    ("long line", "#\"" + "a" * 5000 + "\"\n", "x> 5000\nx> \n"),
    ("no trailing newline", "1 + 1", "x> 2\nx> \n"),
    ("list is echoed", '[1, "a"]\n', 'x> [1, "a"]\nx> \n'),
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
CTRL_E = "\x05"
CTRL_K = "\x0b"
CTRL_U = "\x15"
CTRL_W = "\x17"
BACKSPACE = "\x7f"

# A line of output on a terminal: on a row of its own.
def line(text):
    return "\r\n" + text + "\r\n"


# (name, sessions, expected, unexpected, colors). A session is a list of
# pieces typed one after the other; the editor takes a piece that arrives at
# once as pasted text, so the keys that act (Enter, Tab) are pieces of their
# own. Every session ends with Ctrl+D and sessions share a home directory.
# [expected] must all be in the output of the last session, in this order.
TERMINAL_CASES = [
    ("insert in the middle", [["12", LEFT, "0", ENTER]], [line("102")], [], False),
    ("home and end", [["+ 1", HOME, "41 ", END, "0", ENTER]], [line("51")], [], False),
    ("ctrl+a and ctrl+e", [["+ 1", CTRL_A, "41 ", CTRL_E, "0", ENTER]], [line("51")], [], False),
    ("backspace and delete", [["1239", LEFT, BACKSPACE, LEFT, DELETE, ENTER]], [line("19")], [], False),
    ("delete to the start and the end", [["99 + 12 + 77", CTRL_LEFT, CTRL_LEFT, CTRL_U, RIGHT, RIGHT, CTRL_K, ENTER]], [line("12")], [], False),
    ("delete a word", [["1 + abc", CTRL_W, "2", ENTER]], [line("3")], [], False),
    ("utf-8", [['"\u00e1\u00e9"', LEFT, LEFT, BACKSPACE, ENTER]], [line('"\u00e9"')], [], False),
    ("history", [["7 * 6", ENTER, "1", ENTER, UP, UP, ENTER]], [line("42"), line("1"), line("42")], [], False),
    ("history keeps the draft", [["5", ENTER, "8", UP, DOWN, ENTER]], [line("5"), line("8")], [], False),
    (
        "history is kept between sessions",
        [["40 + 2", ENTER], [UP, ENTER]],
        [line("42")],
        [],
        False,
    ),
    (
        "block continues, indented",
        [["fun f(a) {", ENTER, "return a + 1;", ENTER, "}", ENTER, "f(1)", ENTER]],
        ["..     return a + 1;", "\r\n.. }", line("2")],
        ["Error", "line 1"],
        False,
    ),
    (
        "up moves inside the input",
        [["[1,", ENTER, "3]", UP, END, " 2,", ENTER]],
        [line("[1, 2, 3]")],
        [],
        False,
    ),
    (
        "input of several lines comes back whole",
        [["fun g() {", ENTER, "return 9;", ENTER, "}", ENTER, "1", ENTER, UP, UP, ENTER, "g()", ENTER]],
        [line("1"), "..     return 9;", line("9")],
        ["Error"],
        False,
    ),
    ("empty line gives up", [["if true {", ENTER, ENTER, "3", ENTER]], ["line 2: Unterminated block near end.", line("3")], [], False),
    ("pasted lines stay together", [["var a = [\n  1,\n  2\n];", ENTER, "a", ENTER]], [line("[1, 2]")], ["Error"], False),
    ("ctrl+c abandons the input", [["1 +", CTRL_C, "5", ENTER]], ["^C", line("5")], [], False),
    ("ctrl+c stops a script", [["for {}", ENTER, CTRL_C, "6", ENTER]], ["(interrupt)", line("6")], [], False),
    ("tab completes a name", [["pri", TAB, "(4);", ENTER]], [line("4")], [], False),
    ("tab completes a module and a member", [["import mat", TAB, ";", ENTER, "math.fl", TAB, "(2.5)", ENTER]], [line("2")], ["Error"], False),
    ("tab lists what fits", [["import math;", ENTER, "math.s", TAB, "qrt(9)", ENTER]], [line("seed  sign  sin  sqrt"), line("3")], [], False),
    ("tab completes a name typed before", [["var counter = 7;", ENTER, "cou", TAB, ENTER]], [line("7")], [], False),
    ("tab indents at the start of a line", [[TAB, "8", ENTER]], ["x>     8", line("8")], [], False),
    ("long line wraps", [['#"' + "a" * 150 + '"', CTRL_A, "1 + ", ENTER]], [line("151")], [], False),
    (
        "colors",
        [['var s = "a"; // c', ENTER, "s", ENTER, "1 +* 2", ENTER]],
        ["\x1b[0;36mx> ", "\x1b[0;35mvar", '\x1b[0;32m"a"', "\x1b[0;90m// c", '\x1b[0;32m"a"\x1b[0m', "\x1b[0;31mline 1"],
        [],
        True,
    ),
    ("no colors", [['var s = "a";', ENTER]], ['x> var s = "a";'], ["\x1b[0;3"], False),
]


# What the editor writes last when it has drawn the input: the cursor's column.
DRAWN = re.compile(rb"\r(\x1b\[\d+C)?$")


# Reads what the terminal shows until the editor has drawn its input and
# nothing more has come for [quiet] seconds, or nothing comes for a second
# (a script that keeps running draws no prompt).
def read_drawn(fd, quiet):
    output = b""
    while True:
        drawn = DRAWN.search(output) is not None
        ready, _, _ = select.select([fd], [], [], quiet if drawn else (1.0 if output else 20.0))
        if not ready:
            break
        try:
            data = os.read(fd, 65536)
        except OSError:
            break
        if not data:
            break
        output += data
    return output


def run_session(nox, pieces, home, colors):
    env = dict(os.environ, TERM="xterm", HOME=home)
    env.pop("NO_COLOR", None)
    if not colors:
        env["NO_COLOR"] = "1"

    pid, fd = pty.fork()
    if pid == 0:
        try:
            os.execve(nox, [nox], env)
        finally:
            os._exit(127)

    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 80, 0, 0))
    output = read_drawn(fd, 0.1)
    for piece in pieces + [CTRL_D]:
        os.write(fd, piece.encode())
        # Longer after the keys that run something: what comes next must
        # not arrive before the editor is back, or it would count as pasted.
        output += read_drawn(fd, 0.1 if piece in (ENTER, TAB, CTRL_C) else 0.02)

    # The end of the output, then the exit code.
    while True:
        try:
            data = os.read(fd, 65536)
        except OSError:
            break
        if not data:
            break
        output += data
    os.close(fd)
    _, status = os.waitpid(pid, 0)
    return output.decode(errors="replace"), status


def run_terminal_cases(nox):
    failed = 0
    for name, sessions, expected, unexpected, colors in TERMINAL_CASES:
        home = tempfile.mkdtemp()
        try:
            for pieces in sessions:
                output, status = run_session(nox, pieces, home, colors)
        finally:
            shutil.rmtree(home, ignore_errors=True)

        problem = None
        position = 0
        for text in expected:
            found = output.find(text, position)
            if found < 0:
                problem = "missing %r" % text
                break
            position = found + len(text)
        for text in unexpected:
            if problem is None and text in output:
                problem = "has %r" % text
        if problem is None and status != 0:
            problem = "exit status %d" % status

        if problem is not None:
            failed += 1
            print("FAIL repl on a terminal: %s" % name)
            print("  %s" % problem)
            print("  output: %r" % output)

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
    if pty is not None:
        failed += run_terminal_cases(os.path.abspath(sys.argv[1]))
        count += len(TERMINAL_CASES)

    if failed:
        print("REPL tests: %d of %d failed" % (failed, count))
        return 1

    print("REPL tests: %d passed" % count)
    return 0


if __name__ == "__main__":
    sys.exit(main())
