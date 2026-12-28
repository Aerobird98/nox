#!/usr/bin/env python3
"""Nox end-to-end test runner.

Usage: python3 tools/test.py [path/to/nox] [tests-dir]

Each .nox file under tests-dir (except modules imported by tests, which
start with a `// Module` comment) is run and its output compared to the
expectations written in comments:
    // Expect: <stdout line>
    // Expect runtime error: <stderr text>   (exit code 70)
    // Expect syntax error: <stderr text>    (exit code 65; one for each told)
"""
import os, re, subprocess, sys, pathlib

# Seconds a script may run; slow builds (MemorySanitizer) raise it.
TIMEOUT = float(os.environ.get("NOX_TEST_TIMEOUT", "10"))
# Test files are UTF-8 whatever the platform's locale; never fail on printing.
sys.stdout.reconfigure(errors="replace")
nox = sys.argv[1] if len(sys.argv) > 1 else "./nox"
root = pathlib.Path(sys.argv[2] if len(sys.argv) > 2 else "tests")
fails = []; n = 0
for f in sorted(root.rglob("*.nox")):
    src = f.read_text(encoding="utf-8")
    # Modules that tests import start with a `// Module` line.
    if src.startswith("// Module"): continue
    exp = []; rt = None; se = []
    for m in re.finditer(r"//[ \t]*[Ee]xpect(?: (runtime|syntax) error)?:[ \t]*(.*)", src):
        kind, txt = m.group(1), m.group(2).strip()
        if kind == "runtime": rt = txt
        elif kind == "syntax": se.append(txt)
        else: exp.append(txt)
    n += 1
    try:
        p = subprocess.run([nox, str(f)], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=TIMEOUT)
    except subprocess.TimeoutExpired:
        fails.append((f, "TIMEOUT")); continue
    out = p.stdout.splitlines(); err = p.stderr
    probs = []
    if p.returncode < 0: probs.append(f"CRASH signal {-p.returncode}")
    if out != exp: probs.append(f"stdout {out} != {exp}")
    if rt and rt.rstrip('.') not in err: probs.append(f"missing runtime err {rt!r}; got {err!r}")
    if rt and p.returncode != 70: probs.append(f"exit {p.returncode}!=70")
    for s in se:
        if s.rstrip('.') not in err: probs.append(f"missing syntax err {s!r}; got {err!r}")
    if se and p.returncode != 65: probs.append(f"exit {p.returncode}!=65")
    told = len(re.findall(r"^line \d+ in ", err, re.M))
    if se and told != len(se): probs.append(f"{told} syntax errors told, {len(se)} expected: {err!r}")
    if not rt and not se and p.returncode != 0: probs.append(f"exit {p.returncode} err={err!r}")
    if probs: fails.append((f, "; ".join(probs)))
for f, why in fails: print(f"FAIL {f.relative_to(root)}: {why[:300]}")
print(f"{n-len(fails)}/{n} passed")
sys.exit(1 if fails else 0)
