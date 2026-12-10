#!/usr/bin/env python3
"""Differential tests: the same scripts through Nox built in different ways.

Usage: python3 tools/differential.py LIST RUNNER... -- FILE...

Each RUNNER is fuzz/run.c built one way (see `make differential`); LIST
is a file that names the FILEs one per line (there are too many for a
command line), or "--" followed by the FILEs. Every runner runs every
script, and what each script printed, its errors and how it ended must
be the same for all of them as for the first runner.

The names errors give to values may differ (see ORIGIN), and the limits
are an exception: how much memory a script takes depends on
the build (values are 8 or 16 bytes, pointers 4 or 8), and so may the
depth at which the stack overflows. When a script hits a limit in any of
the builds, its outputs are compared only up to the first limit.
"""
import re, subprocess, sys

# Errors that depend on the build rather than on the script.
LIMITS = ("Out of memory", "Stack overflow", "Too many nested", "too large", "Step limit reached")

# What an error says a value was read from comes from looking at the
# instructions before it, which the compiler's optimizations change:
# "(local 'x' is a string)" in one build may be "(left operand is a
# string)" in another. Only the type is compared.
ORIGIN = re.compile(r"\(([^()]*) is (an? [^()]*)\)")


def normalized(lines):
    return [ORIGIN.sub(r"(... is \2)", line) if line.startswith("!error") else line for line in lines]


# Scripts per run of a runner.
BATCH = 200


def run(runner, files):
    """The output of [runner] for each file, as a dict of lists of lines."""
    results = {}
    for start in range(0, len(files), BATCH):
        batch = files[start:start + BATCH]
        p = subprocess.run([runner] + batch, capture_output=True, timeout=1800)
        if p.returncode != 0:
            sys.exit(f"{runner} failed ({p.returncode}) on {batch[0]} to {batch[-1]}:\n"
                     f"{p.stderr.decode('utf-8', 'replace')[-2000:]}")
        name, lines = None, []
        for line in p.stdout.decode("utf-8", "replace").split("\n"):
            if line.startswith("=== "):
                if name is not None:
                    results[name] = lines
                name, lines = line[4:], []
            elif name is not None:
                lines.append(line)
        if name is not None:
            results[name] = lines
    return results


def untilLimit(lines):
    """The lines before the first error of a limit, and whether there is one."""
    for i, line in enumerate(lines):
        if line.startswith("!error") and any(limit in line for limit in LIMITS):
            return lines[:i], True
    return lines, False


def main():
    args = sys.argv[1:]
    if "--" in args:
        split = args.index("--")
        runners, files = args[:split], args[split + 1:]
    else:
        with open(args[0], encoding="utf-8") as f:
            files = [line.strip() for line in f if line.strip()]
        runners = args[1:]
    if len(runners) < 2 or not files:
        sys.exit(__doc__)

    reference = run(runners[0], files)
    failures = 0
    for runner in runners[1:]:
        other = run(runner, files)
        for name in files:
            a, b = normalized(reference.get(name, [])), normalized(other.get(name, []))
            if a == b:
                continue
            a2, limitA = untilLimit(a)
            b2, limitB = untilLimit(b)
            if limitA or limitB:
                n = min(len(a2), len(b2))
                if a2[:n] == b2[:n]:
                    continue
            failures += 1
            if failures <= 10:
                print(f"DIFFERENT {name}: {runners[0]} and {runner}")
                for i in range(max(len(a), len(b))):
                    x = a[i] if i < len(a) else "<none>"
                    y = b[i] if i < len(b) else "<none>"
                    if x != y:
                        print(f"  line {i + 1}:\n    {x[:300]}\n    {y[:300]}")
                        break
    print(f"Differential: {len(files)} scripts, {len(runners)} builds, {failures} differences")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
