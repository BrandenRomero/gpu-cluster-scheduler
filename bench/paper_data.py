"""Generate LaTeX tables and verbatim excerpts from the trial files. Drafted with OpenAI Codex."""

import csv
from itertools import product
from pathlib import Path
from statistics import median


ROOT = Path(__file__).resolve().parents[1]


def read(name):
    with (ROOT / "results" / name).open(newline="") as handle:
        return list(csv.DictReader(handle))


def emit(name, content):
    (ROOT / "docs" / name).write_text(content, encoding="utf-8", newline="\n")


def range_for(rows, key, places=0):
    values = [float(r[key]) for r in rows]
    return f"{median(values):.{places}f} [{min(values):.{places}f}, {max(values):.{places}f}]"


def cells(values):
    return " & ".join(map(str, values)) + r" \\" + "\n"


trials = read("trials.csv")
lottery = read("lottery.csv")
failures = read("failure.csv")
policies = ("FCFS", "SJF", "SRTF", "RR", "MLFQ", "Priority", "Lottery")


def trials_for(workload, policy, experiment="matrix", quantum=None):
    rows = [r for r in trials if r["experiment"] == experiment and r["workload"] == workload
            and r["policy"] == policy.lower() and (quantum is None or int(r["quantum_ms"]) == quantum)]
    assert len(rows) == 5
    return rows


body = ""
for workload, policy in product(("convoy", "mixed", "starvation"), policies):
    rows = trials_for(workload, policy)
    body += cells((workload.title(), policy, range_for(rows, "wait_mean_ms", 2),
                   range_for(rows, "turnaround_mean_ms", 2), range_for(rows, "response_mean_ms", 2),
                   range_for(rows, "switches"), range_for(rows, "elapsed_ms")))
emit("matrix.tex", body)

body = ""
for policy in policies:
    rows = trials_for("mixed", policy)
    body += cells((policy, *(range_for(rows, f"{metric}_p{p}_ms")
                             for metric in ("wait", "turnaround") for p in (50, 95, 99))))
emit("tails.tex", body)

body = ""
for workload in ("convoy", "mixed", "starvation"):
    quanta = sorted({int(r["quantum_ms"]) for r in trials if r["experiment"] == "quantum"
                     and r["workload"] == workload})
    candidate = min(quanta, key=lambda q: median(float(r["wait_mean_ms"])
                                                for r in trials_for(workload, "RR", "quantum", q)))
    for quantum in (4, candidate):
        rows = trials_for(workload, "RR", "quantum", quantum)
        body += cells((workload.title(), quantum, range_for(rows, "wait_mean_ms", 2),
                       range_for(rows, "switches")))
emit("quantum-table.tex", body)

body = ""
for count in ("1000", "100000", "1000000"):
    shares = [range_for([r for r in lottery if r["quanta"] == count and r["job"] == job],
                        "actual_percent", 2) for job in ("J1", "J2", "J3")]
    body += cells((f"{int(count):,}", *shares))
emit("lottery-table.tex", body)

body = ""
for workload in ("convoy", "mixed", "starvation"):
    rows = trials_for(workload, "FCFS")
    body += cells((workload.title(), rows[0]["completed"], range_for(rows, "elapsed_ms"),
                   range_for(rows, "wall_ms", 2)))
emit("time-table.tex", body)

for variant in ("broken", "fixed"):
    matching = [r for r in failures if r["variant"] == variant]
    for field in ("low_stdout", "summary_stdout"):
        assert len({r[field] for r in matching}) == 1
    row = matching[0]
    emit(f"{variant}-stdout.txt", row["low_stdout"] + "\n" + row["summary_stdout"] + "\n")
print(f"{sum(1 for _ in (ROOT / 'src/scheduler.c').open())} lines in scheduler.c")
