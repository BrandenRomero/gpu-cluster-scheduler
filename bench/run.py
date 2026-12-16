"""Run scheduler experiments and retain measurements. Drafted with OpenAI Codex."""

import argparse
from collections import Counter
import csv
from itertools import product
import json
import math
from pathlib import Path
import platform
import re
import shlex
import subprocess
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]
WORKLOADS = ("convoy", "mixed", "starvation")
POLICIES = ("fcfs", "sjf", "srtf", "rr", "mlfq", "priority", "lottery")
SUMMARY = ("wait_mean_ms", "turnaround_mean_ms", "response_mean_ms", "switches",
           "completed", "elapsed_ms", "jobs_per_sim_s")
LATENCIES = ("wait", "response", "turnaround")


def run(binary, *args):
    start = time.perf_counter_ns()
    output = subprocess.check_output([str(ROOT / binary), *map(str, args)], text=True)
    return output, (time.perf_counter_ns() - start) / 1e6


def records(name):
    lines = (ROOT / "workloads" / f"{name}.txt").read_text().splitlines()
    return [line.split() for line in lines if line and not line.startswith("#")]


def scale(name, root):
    rows = [f"{label}_{n:02d} {' '.join(values)}"
            for label, *values in records(name) for n in range(1, 41)]
    path = root / f"{name}.txt"
    path.write_text("\n".join(rows) + "\n", encoding="ascii")
    return path


def percentiles(values):
    ordered = sorted(values)
    return [ordered[math.ceil(len(ordered) * p / 100) - 1] for p in (50, 95, 99)]


def trial(experiment, name, path, policy, quantum, attempt):
    seed = 41 + attempt
    params = ["--quantum", quantum] if policy == "rr" else []
    stdout, wall = run("scheduler", path, policy, "--gpus", 40, "--seed", seed,
                       "--job-rows", *params)
    *jobs, summary = list(csv.reader(stdout.splitlines()))
    assert all(j[0] == "job" and len(j) == 5 and int(j[-1]) >= 0 for j in jobs)
    assert len(jobs) == int(summary[7])
    row = dict(experiment=experiment, workload=name, policy=policy, gpus=40,
               quantum_ms=quantum, trial=attempt, seed=seed, wall_ms=f"{wall:.3f}")
    row.update(zip(SUMMARY, summary[3:]))
    distributions = []
    for col, name in enumerate(LATENCIES, 2):
        values = [int(j[col]) for j in jobs]
        row.update(zip((f"{name}_p{p}_ms" for p in (50, 95, 99)), percentiles(values)))
        distributions.extend((name, delay, count) for delay, count in sorted(Counter(values).items()))
    return row, distributions


def write_csv(path, rows):
    with path.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)


def benchmarks(output):
    result, histograms, lottery, failures = [], [], [], []
    with tempfile.TemporaryDirectory() as scratch:
        workloads = {name: scale(name, Path(scratch)) for name in WORKLOADS}
        cases = [("matrix", name, policy, 4 if policy == "rr" else 0)
                 for name, policy in product(WORKLOADS, POLICIES)]
        cases += [("quantum", name, "rr", q) for name in WORKLOADS
                  for q in range(1, max(int(row[2]) for row in records(name)) + 1)]
        for attempt in range(1, 6):
            for experiment, name, policy, quantum in cases:
                row, distributions = trial(experiment, name, workloads[name], policy, quantum, attempt)
                result.append(row)
                if experiment == "matrix":
                    for metric, delay, count in distributions:
                        histograms.append(dict(workload=name, policy=policy, trial=attempt,
                                               metric=metric, delay_ms=delay, count=count))
            for variant, policy in (("broken", "mlfq"), ("fixed", "mlfq"), ("strict", "priority")):
                executable = "scheduler-broken" if variant == "broken" else "scheduler"
                trace, _ = run(executable, ROOT / "workloads/starvation.txt", policy,
                               "--gpus", 1, "--limit", 200)
                job = next(line for line in trace.splitlines() if line.startswith("Low "))
                final = next(line for line in trace.splitlines() if line.startswith("Finished "))
                cpu, wait, response, completion = map(int, job.split()[1:])
                failures.append(dict(variant=variant, trial=attempt, cpu_ms=cpu,
                                     wait_ms=wait, response_ms=response, turnaround_ms=completion,
                                     low_stdout=job, summary_stdout=final))
                if attempt == 1:
                    (output / f"{variant}.txt").write_text(trace, encoding="ascii")
            stdout, _ = run("scheduler", "lottery-check", 41 + attempt)
            lottery.extend(dict(trial=attempt, seed=41 + attempt, **row)
                           for row in csv.DictReader(stdout.splitlines()))
    for filename, rows in (("trials.csv", result), ("latency_histograms.csv", histograms),
                           ("lottery.csv", lottery), ("failure.csv", failures)):
        write_csv(output / filename, rows)


def machine(compiler):
    cpu = re.search(r"^model name\s*:\s*(.+)$", Path("/proc/cpuinfo").read_text(), re.M)[1]
    ram = re.search(r"^MemTotal:\s+(\d+)", Path("/proc/meminfo").read_text(), re.M)[1]
    return dict(cpu=cpu, guest_logical_cpus=len(re.findall(r"^processor\s*:", Path("/proc/cpuinfo").read_text(), re.M)),
                guest_memory_kib=int(ram), os=platform.freedesktop_os_release()["PRETTY_NAME"],
                kernel=platform.release(), architecture=platform.machine(), python=platform.python_version(),
                compiler=subprocess.check_output([*shlex.split(compiler), "--version"], text=True).splitlines()[0])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=ROOT / "results")
    parser.add_argument("--compiler", default="cc")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "machine.json").write_text(json.dumps(machine(args.compiler), indent=2) + "\n")
    benchmarks(args.out)
