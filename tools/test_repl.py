#!/usr/bin/env python3
"""Tests the REPL of the nox command line interpreter.

Usage: python3 tools/test_repl.py ./nox

Each case pipes some input to the REPL and compares everything it printed
after the banner, prompts included, with what is expected. Standard error is
merged into the output, as on a terminal.
"""

import subprocess
import sys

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

    if failed:
        print("REPL tests: %d of %d failed" % (failed, len(CASES)))
        return 1

    print("REPL tests: %d passed" % len(CASES))
    return 0


if __name__ == "__main__":
    sys.exit(main())
