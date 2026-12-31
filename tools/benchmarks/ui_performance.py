#!/usr/bin/env python3
"""Compare Sulfur's UI drawing times between two commits on one machine.

    ui_performance.py compare BASE            fail when the working tree is clearly slower than BASE
    ui_performance.py record VERSION PREVIOUS measure the working tree, about to be released as VERSION, and the
                                              PREVIOUS release on this machine's NVIDIA and Intel GPUs, and save
                                              both in benchmarks/release_frame_times.json
    ui_performance.py verify VERSION          fail unless that release has its NVIDIA and Intel frame times

Both sides run the working tree's ui_bench.c, built against each commit's library, in turns. BAZEL names the
Bazel program to use.
"""
from __future__ import annotations

import argparse
import contextlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import statistics
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
BAZEL = os.environ.get("BAZEL", "bazel")
RECORDS = ROOT / "benchmarks/release_frame_times.json"
MODES = ("--text", "--render", "--selection-render", "--layout", "--collections")
VENDORS = ("NVIDIA", "Intel")
# Below these times, timer and allocator noise decides the ratio, so a slower time counts from here.
FLOOR = {"ms": 0.5, "us": 5.0, "ns": 500.0}
PACKAGE = '''load("@rules_cc//cc:defs.bzl", "cc_binary")

cc_binary(
    name = "ui_benchmark",
    srcs = ["ui_bench.c"],
    deps = ["//:sulfur_ui"],
)
'''


def git(*arguments, cwd=ROOT):
    return subprocess.run(["git", *arguments], cwd=cwd, check=True, text=True, stdout=subprocess.PIPE).stdout.strip()


def build(tree, options):
    """Build the current benchmark against tree's library."""
    target = "benchmarks/ui_benchmark"
    package = tree / "ui_performance_build"
    if tree != ROOT:
        target = "ui_performance_build/ui_benchmark"
        package.mkdir()
        shutil.copy(ROOT / "benchmarks/ui_bench.c", package)
        (package / "BUILD.bazel").write_text(PACKAGE)
    options = ["--config=release", *options]
    if tree != ROOT:
        options.append("--symlink_prefix=/")  # No bazel-* links into Bazel's shared files.
    subprocess.run([BAZEL, "build", *options, "//" + target.replace("/ui_b", ":ui_b")], cwd=tree, check=True)
    directory = subprocess.run([BAZEL, "info", *options, "bazel-bin"], cwd=tree, check=True, text=True,
                               stdout=subprocess.PIPE).stdout.strip()
    return Path(directory) / (target + (".exe" if os.name == "nt" else ""))


@contextlib.contextmanager
def checkout(commit):
    if commit is None:
        yield ROOT
        return
    with tempfile.TemporaryDirectory(prefix="sulfur-ui-") as scratch:
        tree = Path(scratch) / "tree"
        git("worktree", "add", "--detach", str(tree), commit)
        try:
            yield tree
        finally:
            subprocess.run([BAZEL, "shutdown"], cwd=tree, check=False)
            # Git for Windows follows directory links when it removes a worktree, and deletes what they point to.
            # Python removes the links alone, which leaves git only its own record to remove.
            shutil.rmtree(tree)
            git("worktree", "remove", "--force", str(tree))


def run(binary, mode, environment=None):
    result = subprocess.run([str(binary), mode], text=True, stdout=subprocess.PIPE,
                            env={**os.environ, **(environment or {})})
    if result.returncode != 0:
        raise SystemExit(f"{binary} {mode} failed with status {result.returncode}")
    if "skipped" in result.stdout:
        raise SystemExit(f"{mode} did not draw: {result.stdout}")
    return result.stdout


def timings(output):
    """Times keyed by the line's workload and the measurement's name."""
    found = {}
    for line in output.splitlines():
        workload = re.match(r"(?:(?:list|tree) )?\w+=\d+", line)
        if workload:
            for name, unit, value in re.findall(r"(\w+_(ms|us|ns))=([\d.]+)", line):
                if name != "idle_cpu_us":  # Mostly the cost of one wakeup, which the machine decides.
                    found[f"{workload[0]} {name}"] = (float(value), unit)
    return found


def fastest(binaries, modes, rounds, best):
    """Lower each side's best times over some alternating runs."""
    for index in range(rounds):
        for side in (0, 1) if index % 2 == 0 else (1, 0):
            for mode in modes:
                for name, (value, unit) in timings(run(binaries[side], mode)).items():
                    key = (mode, name, unit)
                    best[side][key] = min(value, best[side].get(key, value))
    return best


def slower(best, limit):
    return [key for key in best[0] if key in best[1]
            and best[1][key] > limit * max(best[0][key], FLOOR[key[2]])]


def compare(arguments):
    with checkout(arguments.base) as tree:
        binaries = [build(tree, arguments.bazel_option), build(ROOT, arguments.bazel_option)]
        best = fastest(binaries, MODES, arguments.rounds, ({}, {}))
        suspects = slower(best, arguments.limit)
        if suspects:
            # Machine noise only ever adds time, so more runs clear a false alarm but not a real slowdown.
            print(f"Repeating {len(suspects)} slower measurements", flush=True)
            fastest(binaries, sorted({key[0] for key in suspects}), 2 * arguments.rounds, best)
            suspects = slower(best, arguments.limit)
    lines = ["| Benchmark | Measurement | Base | This change | Ratio |", "| --- | --- | ---: | ---: | ---: |"]
    for key in best[0]:
        if key in best[1] and (key in suspects or best[0][key] >= FLOOR[key[2]]):
            mode, name, unit = key
            note = " **slower**" if key in suspects else ""
            lines.append(f"| {mode[2:]} | {name} | {best[0][key]:.3f} {unit} | {best[1][key]:.3f} {unit} | "
                         f"{best[1][key] / max(best[0][key], 1e-9):.2f}{note} |")
    print("\n".join(lines))
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as summary:
            summary.write("## UI drawing times\n\n" + "\n".join(lines) + "\n")
    if not any(key[0] == "--text" for key in best[1]):
        raise SystemExit("The text benchmark reported no times")
    if suspects:
        raise SystemExit(f"{len(suspects)} measurements are more than {arguments.limit} times the base's time")


def gpu_environment(vendor):
    """Make the Vulkan loader offer one vendor's driver only."""
    return {"VK_LOADER_DRIVERS_SELECT": {"NVIDIA": "*nv*", "Intel": "*intel*,*igvk*"}[vendor]}


def record(arguments):
    samples = {}
    names = ("record_ms", "frame_ms")
    with checkout(arguments.commit) as release, checkout(f"v{arguments.previous}") as previous:
        binaries = [build(tree, arguments.bazel_option) for tree in (release, previous)]
        same = binaries[0].read_bytes() == binaries[1].read_bytes()
        for vendor in VENDORS:
            for index in range(arguments.rounds):
                for side in (0, 1) if index % 2 == 0 else (1, 0):
                    output = run(binaries[side], "--text", gpu_environment(vendor))
                    gpu = re.search(r"^gpu: (.*)$", output, re.MULTILINE)[1]
                    if vendor.lower() not in gpu.lower():
                        raise SystemExit(f"Expected the {vendor} GPU, but the benchmark ran on {gpu}")
                    entry = samples.setdefault(vendor, {"gpu": gpu, "runs": [[], []]})
                    entry["driver"] = re.search(r"^driver: (.*)$", output, re.MULTILINE)[1]
                    times = {name.split()[1]: value for name, (value, _) in timings(output).items()}
                    entry["runs"][side].append(times)
    gpus = {}
    for vendor, entry in samples.items():
        runs = entry["runs"]
        if same:  # Any difference between identical programs is noise, so both sides get all the runs.
            runs = [runs[0] + runs[1]] * 2
        gpus[vendor] = {"gpu": entry["gpu"], "driver": entry["driver"]}
        for side, times in zip(("release", "previous"), runs):
            values = {name: [run[name] for run in times] for name in names}
            gpus[vendor][side] = {name: round(statistics.median(values[name]), 3) for name in names}
            gpus[vendor][side]["range"] = {name: [min(values[name]), max(values[name])] for name in names}
    records = json.loads(RECORDS.read_text()) if RECORDS.exists() else {}
    records[arguments.version] = {"previous": arguments.previous, "same_program": same, "gpus": gpus}
    RECORDS.write_text(json.dumps(records, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(records[arguments.version], indent=2))


def verify(arguments):
    records = json.loads(RECORDS.read_text()) if RECORDS.exists() else {}
    gpus = records.get(arguments.version, {}).get("gpus", {})
    missing = [vendor for vendor in VENDORS
               if any(gpus.get(vendor, {}).get(side, {}).get("frame_ms", 0) <= 0 for side in ("release", "previous"))]
    if missing:
        raise SystemExit(f"{RECORDS.relative_to(ROOT)} has no {' or '.join(missing)} frame times for "
                         f"{arguments.version}. Run: {shlex.join(['python3', 'tools/benchmarks/ui_performance.py'])} "
                         f"record {arguments.version} PREVIOUS_VERSION")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(required=True)
    command = commands.add_parser("compare")
    command.add_argument("base")
    command.add_argument("--limit", type=float, default=1.3)
    command.add_argument("--rounds", type=int, default=5)
    command.set_defaults(run=compare)
    command = commands.add_parser("record")
    command.add_argument("version")
    command.add_argument("previous")
    command.add_argument("--commit", help="measure this commit as VERSION instead of the working tree")
    command.add_argument("--rounds", type=int, default=15)
    command.set_defaults(run=record)
    for command in commands.choices.values():
        command.add_argument("--bazel-option", action="append", default=[])
    command = commands.add_parser("verify")
    command.add_argument("version")
    command.set_defaults(run=verify)
    arguments = parser.parse_args()
    arguments.run(arguments)


if __name__ == "__main__":
    main()
