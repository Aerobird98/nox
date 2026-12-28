#!/usr/bin/env python3
"""Tests the nox command itself: its options, the arguments it hands to a
script and the code it ends with.

Usage: tools/test_cli.py path/to/nox
"""
import json
import os
import re
import subprocess
import sys
import tempfile


def main():
    nox = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "./nox")
    folder = tempfile.mkdtemp()
    script = os.path.join(folder, "args.nox")
    with open(script, "w", encoding="utf-8") as file:
        file.write('import os;\nprint(os.args);\nif #os.args > 0 { return num(os.args[0]); }\n')
    checked = os.path.join(folder, "checked.nox")
    with open(checked, "w", encoding="utf-8") as file:
        file.write('import args;\nfun f() { var spare = 1; return 2; }\nprint(f(), nobody);\n')
    clean = os.path.join(folder, "clean.nox")
    with open(clean, "w", encoding="utf-8") as file:
        file.write('import math;\nprint(math.floor(2.5));\nreturn 9;\n')
    messy = os.path.join(folder, "messy.nox")
    with open(messy, "w", encoding="utf-8") as file:
        file.write('fun f(x){\nreturn x+1;\n}\n\n\n')
    broken = os.path.join(folder, "broken.nox")
    with open(broken, "w", encoding="utf-8") as file:
        file.write('print("unterminated);\n')
    tested = os.path.join(folder, "game_test.nox")
    with open(tested, "w", encoding="utf-8") as file:
        file.write('import clean;\nfun testFloor() { assert(clean == 9); }\nfun helper(x) { assert(x > 1, "too small"); }\n'
                   'fun testSmall() {\n  print("small");\n  helper(0);\n}\nfun notATest() { error("ran"); }\n')
    dashed = os.path.join(folder, "-dash.nox")
    with open(dashed, "w", encoding="utf-8") as file:
        file.write('print("dashed");\n')

    version = subprocess.run([nox, "--version"], capture_output=True, text=True).stdout.strip()

    # (what it checks, arguments, expected code, expected stdout or None, text stderr must hold)
    cases = [
        ("version", ["-v"], 0, version, ""),
        ("version names the program", ["--version"], 0, None, ""),
        ("help", ["-h"], 0, None, ""),
        ("help, long", ["--help"], 0, None, ""),
        ("eval", ["-e", "print(1 + 2);"], 0, "3", ""),
        ("eval, long", ["--eval", "print(1 + 2);"], 0, "3", ""),
        ("eval gets arguments", ["-e", "import os; print(os.args);", "a", "b c", "-v"], 0, '["a", "b c", "-v"]', ""),
        ("eval returns the code", ["-e", "return 3;"], 3, "", ""),
        ("eval imports from the current folder", ["-e", "import math; print(math.floor(2.5));"], 0, "2", ""),
        ("eval without code", ["-e"], 64, "", "needs the code"),
        ("eval syntax error", ["-e", "print(1 +"], 65, "", "Expect expression"),
        ("eval runtime error", ["-e", 'error("no");'], 70, "", "no"),
        # Refused in time: the C stack may be no more than 1 MB (Windows).
        ("blocks nested too deep", ["-e", "{" * 300 + "}" * 300], 65, "", "Too much nesting"),
        ("functions nested too deep", ["-e", "var f = " + "fun () { return " * 300 + "1" + "; }" * 300 + ";"], 65, "", "Too much nesting"),
        ("defers nested too deep", ["-e", "{" + "defer {" * 300 + "}" * 301], 65, "", "Too much nesting"),
        ("unknown option", ["--frobnicate"], 64, "", "unknown option '--frobnicate'"),
        ("script without arguments", [script], 0, "[]", ""),
        ("script with arguments", [script, "7", "--eval", "x y"], 7, '["7", "--eval", "x y"]', ""),
        ("number out of range is 1", [script, "300"], 1, '["300"]', ""),
        ("fraction is cut", [script, "2.9"], 2, '["2.9"]', ""),
        ("no number is 0", ["-e", 'return "text";'], 0, "", ""),
        ("read gives whole lines", ["-e", "print(#read(), #read(), read(), #read());"], 0, "3001 1 last 0", ""),
        ("nothing returned is 0", ["-e", "var a = 1;"], 0, "", ""),
        ("check runs nothing", ["-c", clean], 0, "", ""),
        ("check, long", ["--check", clean], 0, "", ""),
        ("check finds mistakes", ["-c", checked], 65, "", "line 2 in 'checked': 'spare' is never used."),
        ("check finds an undefined name", ["-c", checked], 65, "", "Undefined variable 'nobody'"),
        ("check without script", ["-c"], 64, "", "needs the script"),
        ("profile runs the script", ["-p", clean], 9, "2", "top level of clean"),
        ("profile, long, with arguments", ["--profile", script, "4"], 4, '["4"]', "args:2"),
        ("profile after an error", ["-p", checked], 70, None, "self %"),
        ("profile without script", ["--profile"], 64, "", "needs the script"),
        ("coverage runs the script", ["-C", clean], 9, "2", "of     3 lines  "),
        ("coverage, long", ["--coverage", clean], 9, "2", "lcov.info"),
        ("report runs the script", ["--report", clean], 9, "2", ""),
        ("report, short, writes the error down", ["-r", checked], 70, None, "written to nox-report.json"),
        ("report without script", ["-r"], 64, "", "needs the script"),
        ("reduce writes the smallest failing script", ["-R", checked], 0, "", "written to"),
        ("reduce, long, of a script that does not fail", ["--reduce", clean], 1, "", "does not fail"),
        ("debug stops at the first line", ["-d", clean], 70, None, "Interrupted"),
        ("debug, long", ["--debug", clean], 70, None, "Interrupted"),
        ("format rewrites the files", ["-f", messy, clean], 0, "", ""),
        ("format, long, stops at what it cannot read", ["--format", broken], 65, "", "broken.nox: line 2: Unterminated string."),
        ("format without script", ["-f"], 64, "", "needs the script"),
        ("script named with a dash", ["--", dashed], 0, "dashed", ""),
        ("two dashes without script", ["--"], 64, "", "-- needs the script"),
        ("missing script", [os.path.join(folder, "none.nox")], 74, "", "Could not open"),
    ]

    failed = 0
    for name, arguments, code, stdout, stderr in cases:
        given = "w\nn\n\nq\n" if name.startswith("debug") else "x" * 3000 + "\n\nlast" if name.startswith("read") else None
        run = subprocess.run([nox] + arguments, capture_output=True, text=True, encoding="utf-8", errors="replace", input=given, stdin=None if given else subprocess.DEVNULL, timeout=20,
                             cwd=folder if name.startswith(("coverage", "profile", "report")) else None)  # It writes lcov.info, nox-profile.json, nox-report.json there.
        problems = []
        if run.returncode != code:
            problems.append("code %d, expected %d" % (run.returncode, code))
        if stdout is not None and run.stdout.strip() != stdout:
            problems.append("stdout %r, expected %r" % (run.stdout.strip(), stdout))
        if stderr not in run.stderr:
            problems.append("stderr %r lacks %r" % (run.stderr, stderr))
        if name == "version names the program" and not run.stdout.startswith("nox "):
            problems.append("stdout %r does not start with 'nox '" % run.stdout)
        if name.startswith("debug") and "> #0 top level of clean, line 1" not in run.stdout:
            problems.append("stdout %r lacks the stack" % run.stdout)
        if name.startswith("help"):
            # docs/cli.md is the home of the options: its table and the help
            # name the same ones.
            page = open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "docs", "cli.md"),
                        encoding="utf-8").read()
            rows = " ".join(line.split("|")[1] for line in page.split("\n") if line.startswith("| `-"))
            option = r"(?<![\w-])--?[A-Za-z]+\b"
            told, listed = set(re.findall(option, run.stdout)), set(re.findall(option, rows))
            if not told or told != listed:
                problems.append("help and docs/cli.md differ on %s" % ", ".join(sorted(told ^ listed)))
            wide = [line for line in run.stdout.split("\n")[1:] if len(line) > 80]
            if wide:
                problems.append("wider than a terminal: %r" % wide)
        if name == "profile runs the script":
            # The time of each line, for an editor: the file's lines that ran.
            profile = json.load(open(os.path.join(folder, "nox-profile.json"), encoding="utf-8"))
            lines = profile["files"].get(os.path.abspath(clean)) or next(iter(profile["files"].values()), [])
            if profile["seconds"] <= 0 or [line[:2] for line in lines] != [[1, 1], [2, 1], [3, 1]]:
                problems.append("nox-profile.json is %r" % profile)
        reported = os.path.join(folder, "nox-report.json")
        if name == "report runs the script" and os.path.exists(reported):
            problems.append("nox-report.json written without an error")
        if name.startswith("report, short"):
            report = json.load(open(reported, encoding="utf-8"))
            if report["kind"] != "name" or report["frames"][0]["line"] != 3:
                problems.append("nox-report.json is %r" % report)
            os.remove(reported)
        if name.startswith("reduce writes"):
            reduced = os.path.join(folder, "checked.reduced.nox")
            text = open(reduced, encoding="utf-8").read()
            if text != "nobody;\n":
                problems.append("checked.reduced.nox is %r" % text)
            os.remove(reduced)
        if name == "format rewrites the files":
            formatted = open(messy, encoding="utf-8").read()
            if formatted != "fun f(x) {\n  return x + 1;\n}\n":
                problems.append("formatted %r" % formatted)
            if open(clean, encoding="utf-8").read() != 'import math;\nprint(math.floor(2.5));\nreturn 9;\n':
                problems.append("a formatted file was changed")
        if problems:
            failed += 1
            print("FAIL command: %s: %s" % (name, "; ".join(problems)))

    # A crash (here a signal from outside) names the line of the script.
    if os.name == "posix":
        crashing = os.path.join(folder, "crashing.nox")
        with open(crashing, "w", encoding="utf-8") as file:
            file.write('import os;\nfun f() {\n  os.execute("kill -SEGV $PPID");\n}\nf();\n')
        run = subprocess.run([nox, crashing], capture_output=True, text=True, timeout=20)
        expected = "nox: crashed while running:\nf (crashing:3), line 3\ntop level of crashing, line 5\n"
        if run.returncode != -11 or expected not in run.stderr:
            failed += 1
            print("FAIL command: a crash names the line: code %d, stderr %r" % (run.returncode, run.stderr))
        os.remove(crashing)

    os.remove(os.path.join(folder, "lcov.info"))
    os.remove(os.path.join(folder, "nox-profile.json"))
    os.remove(script)
    os.remove(dashed)
    os.remove(tested)
    os.remove(messy)
    os.remove(broken)
    os.remove(checked)
    os.remove(clean)
    os.rmdir(folder)
    if failed:
        print("Command tests: %d of %d failed" % (failed, len(cases)))
        return 1
    print("Command tests: %d passed" % len(cases))
    return 0


if __name__ == "__main__":
    sys.exit(main())
