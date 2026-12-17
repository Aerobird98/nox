#!/usr/bin/env python3
"""Runs the benchmarks in bench/ and prints the best wall-clock time of each.

Usage: python3 tools/bench.py [--runs N] [--count] [--lua] [--wren] [--python] [--save FILE]
                              [--compare FILE [--fail PERCENT]] [names...]

Each bench/NAME.nox is run N times (default 5) with the nox binary; the best
time is reported. --lua, --wren and --python also time bench/NAME.lua,
bench/NAME.wren and bench/NAME.py (idiomatic versions of the same program) as
reference points; --lua runs `lua` (or --lua-bin) and --wren runs `wren_cli`
(or --wren-bin). --save writes the results as JSON, and --compare
shows the speedup over results saved earlier (for example on master).

--count counts the instructions each benchmark runs instead, under
valgrind's callgrind (once: the count is the same every run), which,
unlike wall time, tells a change of 1% apart. With --compare it shows the
change in percent, and --fail makes it end with 1 when a benchmark runs
more than PERCENT more instructions than before: what CI checks a pull
request with, against its base.
"""

import argparse
import json
import os
import re
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BENCH = os.path.join(ROOT, "bench")


def best_time(command, runs):
    best = None
    output = None
    for _ in range(runs):
        start = time.perf_counter()
        result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        elapsed = time.perf_counter() - start
        if result.returncode != 0:
            sys.exit("%s failed:\n%s" % (" ".join(command), result.stdout.decode("utf-8", "replace")))
        output = result.stdout
        best = elapsed if best is None else min(best, elapsed)
    return best, output


def instructions(command):
    """The instructions [command] runs (callgrind's count), and its output."""
    result = subprocess.run(["valgrind", "--tool=callgrind", "--callgrind-out-file=" + os.devnull] + command,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    found = re.search(rb"Collected : (\d+)", result.stderr)
    if result.returncode != 0 or found is None:
        sys.exit("%s failed:\n%s" % (" ".join(command), (result.stdout + result.stderr).decode("utf-8", "replace")))
    return int(found.group(1)), result.stdout


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--nox", default=os.path.join(ROOT, "nox.exe" if os.name == "nt" else "nox"))
    parser.add_argument("--python", action="store_true")
    parser.add_argument("--lua", action="store_true")
    parser.add_argument("--lua-bin", default="lua")
    parser.add_argument("--wren", action="store_true")
    parser.add_argument("--wren-bin", default="wren_cli")
    parser.add_argument("--save")
    parser.add_argument("--compare")
    parser.add_argument("--count", action="store_true")
    parser.add_argument("--fail", type=float)
    parser.add_argument("names", nargs="*")
    args = parser.parse_args()

    names = args.names or sorted(f[:-4] for f in os.listdir(BENCH) if f.endswith(".nox"))
    baseline = {}
    if args.compare:
        with open(args.compare) as f:
            baseline = json.load(f)

    results = {}
    unit = "instructions" if args.count else "nox"
    header = "%-10s %14s" % ("benchmark", unit)
    if args.compare:
        header += " %14s %8s" % ("before", "change" if args.count else "speedup")
    references = []
    if args.lua:
        references.append(("lua", ".lua", [args.lua_bin]))
    if args.wren:
        references.append(("wren", ".wren", [args.wren_bin]))
    if args.python:
        references.append(("python", ".py", [sys.executable]))
    for title, _, _ in references:
        header += " %9s" % title
    print(header)

    slower = []
    for name in names:
        script = os.path.join(BENCH, name + ".nox")
        if args.count:
            measured, output = instructions([args.nox, script])
            line = "%-10s %14d" % (name, measured)
        else:
            measured, output = best_time([args.nox, script], args.runs)
            line = "%-10s %13.3fs" % (name, measured)
        results[name] = measured
        if args.compare:
            before = baseline.get(name)
            if before is None:
                line += " %14s %8s" % ("-", "-")
            elif args.count:
                change = (measured - before) * 100.0 / before
                line += " %14d %+7.2f%%" % (before, change)
                if args.fail is not None and change > args.fail:
                    slower.append("%s %+.2f%%" % (name, change))
            else:
                line += " %13.3fs %7.2fx" % (before, before / measured)
        for title, extension, command in references:
            reference = os.path.join(BENCH, name + extension)
            if not os.path.exists(reference):
                line += " %9s" % "-"
                continue
            reference_elapsed, reference_output = best_time(command + [reference], args.runs)
            line += " %8.3fs" % reference_elapsed
            if reference_output.split() != output.split():
                line += " (%s output differs!)" % title
        print(line)

    if args.save:
        with open(args.save, "w") as f:
            json.dump(results, f, indent=2)
    if slower:
        print("Slower by more than %g%%: %s" % (args.fail, ", ".join(slower)))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
