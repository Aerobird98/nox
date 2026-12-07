#!/usr/bin/env python3
"""Runs the benchmarks in bench/ and prints the best wall-clock time of each.

Usage: python3 tools/bench.py [--runs N] [--python] [--save FILE] [--compare FILE] [names...]

Each bench/NAME.nox is run N times (default 5) with the nox binary; the best
time is reported. --python also times bench/NAME.py, if there is one, as a
familiar reference point. --save writes the results as JSON, and --compare
shows the speedup over results saved earlier (for example on master).
"""

import argparse
import json
import os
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


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--nox", default=os.path.join(ROOT, "nox.exe" if os.name == "nt" else "nox"))
    parser.add_argument("--python", action="store_true")
    parser.add_argument("--save")
    parser.add_argument("--compare")
    parser.add_argument("names", nargs="*")
    args = parser.parse_args()

    names = args.names or sorted(f[:-4] for f in os.listdir(BENCH) if f.endswith(".nox"))
    baseline = {}
    if args.compare:
        with open(args.compare) as f:
            baseline = json.load(f)

    results = {}
    header = "%-10s %9s" % ("benchmark", "nox")
    if args.compare:
        header += " %9s %8s" % ("before", "speedup")
    if args.python:
        header += " %9s" % "python"
    print(header)

    for name in names:
        script = os.path.join(BENCH, name + ".nox")
        elapsed, output = best_time([args.nox, script], args.runs)
        results[name] = elapsed
        line = "%-10s %8.3fs" % (name, elapsed)
        if args.compare:
            if name in baseline:
                line += " %8.3fs %7.2fx" % (baseline[name], baseline[name] / elapsed)
            else:
                line += " %9s %8s" % ("-", "-")
        if args.python:
            reference = os.path.join(BENCH, name + ".py")
            if os.path.exists(reference):
                python_elapsed, python_output = best_time([sys.executable, reference], args.runs)
                line += " %8.3fs" % python_elapsed
                if python_output.split() != output.split():
                    line += "  (output differs!)"
        print(line)

    if args.save:
        with open(args.save, "w") as f:
            json.dump(results, f, indent=2)


if __name__ == "__main__":
    main()
