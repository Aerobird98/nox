#!/usr/bin/env python3
"""Mutation testing: how much of what the tests check would they notice if
it were wrong?

Usage: python3 tools/mutate.py [-n COUNT] [-s SEED] [-o REPORT] [FILE...]

Makes COUNT mutants (200 unless given) of the C sources (src/*.c unless
files are given), one small change each: a comparison turned around
(`<` to `<=`, `==` to `!=`), `+` to `-`, `&&` to `||`, `true` to `false`,
a 0 to a 1, a `!` dropped. Each mutant is built in a copy of the
repository (build/mutation/tree) and the tests run against it: the
scripts of tests/, the API tests and the unit tests. A mutant is killed
when a test fails, crashes or runs out of time, and survives when they all
pass. A survivor is a change nothing checks: a test that is missing, or
code that does not matter.

The report (build/mutation/report.md unless given) has the score and every
survivor with its place and change. It only reports: whatever the score,
the exit status is 0 unless the tool itself fails.
"""
import os, pathlib, random, re, shutil, subprocess, sys, time

ROOT = pathlib.Path(__file__).resolve().parent.parent
WORK = ROOT / "build" / "mutation"
TREE = WORK / "tree"

# What the copy needs to build and test.
COPIED = ["src", "include", "cli", "tests", "tools", "makefile"]

# The mutations, as (pattern, replacement) on one token.
SWAPS = {
    "<": "<=", "<=": "<", ">": ">=", ">=": ">",
    "==": "!=", "!=": "==",
    "&&": "||", "||": "&&",
    "+": "-", "-": "+",
    "true": "false", "false": "true",
    "0": "1", "1": "0",
}

TOKEN = re.compile(r"""
    (?P<skip>//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*')
  | (?P<op><=|>=|==|!=|&&|\|\||\+\+|--|\+=|-=|->|<<|>>|[<>+\-!])
  | (?P<word>[A-Za-z_][A-Za-z_0-9]*|\d+\.?\d*(?:[eE][+-]?\d+)?[uUlLfF]*)
""", re.S | re.X)


def sites(text):
    """Where a mutation can go: (start, end, original, mutated)."""
    found = []
    lines = text.split("\n")
    # Preprocessor lines are left alone: a change there is a build change.
    directive = set()
    offset = 0
    for line in lines:
        if line.lstrip().startswith("#"):
            directive.add(offset)
        offset += len(line) + 1
    line_starts = []
    offset = 0
    for line in lines:
        line_starts.append(offset)
        offset += len(line) + 1

    def in_directive(pos):
        # The start of the line holding pos.
        lo, hi = 0, len(line_starts) - 1
        while lo < hi:
            mid = (lo + hi + 1) // 2
            if line_starts[mid] <= pos:
                lo = mid
            else:
                hi = mid - 1
        return line_starts[lo] in directive

    previous = None
    for m in TOKEN.finditer(text):
        if m.group("skip"):
            continue
        token = m.group("op") or m.group("word")
        start, end = m.span()
        if in_directive(start):
            previous = token
            continue
        if token == "!":
            found.append((start, end, "!", ""))
        elif token in ("+", "-"):
            # Only a binary one: after a value, not after an operator.
            if previous is not None and (re.match(r"[A-Za-z_0-9)\]]", previous[-1])):
                found.append((start, end, token, SWAPS[token]))
        elif token in SWAPS and token not in ("0", "1"):
            found.append((start, end, token, SWAPS[token]))
        elif token in ("0", "1") and previous not in ("[", "#"):
            found.append((start, end, token, SWAPS[token]))
        previous = token
    return found


def run(command, timeout, cwd=TREE, env=None):
    try:
        p = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=timeout, env=env, errors="replace")
        return p.returncode, p.stdout + p.stderr
    except subprocess.TimeoutExpired:
        return None, "timeout"


def build():
    code, _ = run(["make", "-s", "-j4", "nox", "build/api_test", "build/unit_test"], 300)
    return code == 0


def tests_pass():
    """True if every test passes; False at the first that does not."""
    env = dict(os.environ, NOX_TEST_TIMEOUT="3")
    code, _ = run([sys.executable, "tools/test.py", "./nox", "tests"], 240, env=env)
    if code != 0:
        return False
    code, _ = run(["./build/api_test"], 60)
    if code != 0:
        return False
    scripts = sorted(str(p.relative_to(TREE)) for p in (TREE / "tests").rglob("*.nox"))
    code, _ = run(["./build/unit_test"] + scripts, 120)
    return code == 0


def main():
    args = sys.argv[1:]
    count, seed, report = 200, 1, WORK / "report.md"
    files = []
    while args:
        a = args.pop(0)
        if a == "-n":
            count = int(args.pop(0))
        elif a == "-s":
            seed = int(args.pop(0))
        elif a == "-o":
            report = pathlib.Path(args.pop(0))
        else:
            files.append(a)
    if not files:
        files = sorted(str(p.relative_to(ROOT)) for p in (ROOT / "src").glob("*.c"))

    if TREE.exists():
        shutil.rmtree(TREE)
    TREE.mkdir(parents=True)
    for name in COPIED:
        source = ROOT / name
        if source.is_dir():
            shutil.copytree(source, TREE / name, ignore=shutil.ignore_patterns("__pycache__"))
        else:
            shutil.copy2(source, TREE / name)
    if not build():
        sys.exit("The sources do not build as they are.")
    if not tests_pass():
        sys.exit("The tests do not pass as they are: nothing to measure against.")

    # Every site of every file, then a sample of them.
    candidates = []
    texts = {}
    for f in files:
        texts[f] = (ROOT / f).read_text(encoding="utf-8")
        for site in sites(texts[f]):
            candidates.append((f, site))
    rng = random.Random(seed)
    chosen = rng.sample(candidates, min(count, len(candidates)))

    killed = survived = invalid = 0
    survivors = []
    started = time.time()
    for i, (f, (start, end, old, new)) in enumerate(chosen, 1):
        text = texts[f]
        line = text.count("\n", 0, start) + 1
        source_line = text.split("\n")[line - 1].strip()
        mutated = text[:start] + new + text[end:]
        target = TREE / f
        target.write_text(mutated, encoding="utf-8")
        os.utime(target, None)
        if not build():
            invalid += 1
            outcome = "does not build"
        elif tests_pass():
            survived += 1
            outcome = "SURVIVED"
            survivors.append((f, line, old, new, source_line))
        else:
            killed += 1
            outcome = "killed"
        target.write_text(text, encoding="utf-8")
        os.utime(target, None)
        print(f"[{i}/{len(chosen)}] {f}:{line} {old!r} -> {new!r}: {outcome}", flush=True)
    build()

    tested = killed + survived
    score = 100.0 * killed / tested if tested else 0.0
    minutes = (time.time() - started) / 60
    report.parent.mkdir(parents=True, exist_ok=True)
    with open(report, "w", encoding="utf-8") as out:
        out.write("# Mutation testing\n\n")
        out.write(f"{len(chosen)} mutants of {len(files)} files (seed {seed}, {minutes:.0f} minutes): "
                  f"{killed} killed, {survived} survived, {invalid} did not build. "
                  f"Score: **{score:.1f}%** of the mutants that built.\n\n")
        if survivors:
            out.write("## Survivors\n\nChanges no test noticed. Each needs a test, or is a change that does not matter.\n\n")
            out.write("| Place | Change | Line |\n| --- | --- | --- |\n")
            for f, line, old, new, source_line in sorted(survivors):
                shown = source_line.replace("|", "\\|")
                change = f"`{old}` → `{new}`" if new else f"`{old}` dropped"
                out.write(f"| {f}:{line} | {change} | `{shown}` |\n")
    print(f"Mutation: {killed} killed, {survived} survived, {invalid} did not build; score {score:.1f}%")
    print(f"Report: {report}")


if __name__ == "__main__":
    main()
