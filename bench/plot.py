"""Create the paper's vector figures from the checked-in trials. Drafted with OpenAI Codex."""

import csv
from pathlib import Path
from statistics import median

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import FancyBboxPatch


ROOT = Path(__file__).resolve().parents[1]
with (ROOT / "results/trials.csv").open(newline="") as handle:
    rows = list(csv.DictReader(handle))
plt.rcParams.update({"font.size": 8.5, "axes.spines.top": False, "axes.spines.right": False,
                     "figure.constrained_layout.use": True, "pdf.fonttype": 42})


def save(figure, name):
    figure.savefig(ROOT / f"docs/{name}.pdf")
    plt.close(figure)


figure, ax = plt.subplots(figsize=(3.45, 2.15))
ax.set(xlim=(0, 10), ylim=(0, 7))
ax.axis("off")
positions = [(0.25, 5.3, "Workload loader"), (5.35, 5.3, "Job state"),
             (0.25, 2.9, "Event loop"), (5.35, 2.9, "Policy dispatch"),
             (0.25, 0.5, "Metrics / Gantt"), (5.35, 0.5, "GPU slot state")]
for x, y, label in positions:
    ax.add_patch(FancyBboxPatch((x, y), 4.35, 1.12, boxstyle="round,pad=0.10",
                               facecolor="#edf4f6", edgecolor="#33536b", linewidth=.9))
    ax.text(x + 2.175, y + .56, label, ha="center", va="center")
for start, end in [
    ((4.7, 5.86), (5.23, 5.86)), ((7.52, 5.2), (7.52, 4.14)),
    ((4.7, 3.46), (5.23, 3.46)), ((7.52, 2.78), (7.52, 1.73)),
    ((2.42, 2.78), (2.42, 1.73)), ((5.23, 1.07), (4.7, 1.07)),
    ((2.42, 5.2), (2.42, 4.14)),
]:
    ax.annotate("", end, start, arrowprops={"arrowstyle": "->", "color": "#33536b", "lw": .9})
save(figure, "architecture")

figure, ax = plt.subplots(figsize=(3.45, 2.42))
selected = [r for r in rows if r["experiment"] == "matrix" and r["workload"] == "mixed"]
policies = ["fcfs", "sjf", "srtf", "rr", "mlfq", "priority", "lottery"]
colors = ["#3e7899", "#c37830", "#30363d"]
for index, period in enumerate((50, 95, 99)):
    group = [[int(r[f"response_p{period}_ms"]) for r in selected if r["policy"] == p] for p in policies]
    center = [median(values) for values in group]
    spread = [[m - min(values) for m, values in zip(center, group)],
              [max(values) - m for m, values in zip(center, group)]]
    ax.errorbar([i + (index - 1) * .19 for i in range(len(policies))],
                center, yerr=spread, fmt=("o", "s", "^")[index], color=colors[index],
                label=f"p{period}", markersize=3.7, capsize=2, lw=1)
ax.set_xticks(range(len(policies)), ["FCFS", "SJF", "SRTF", "RR", "MLFQ", "Pri.", "Lot."], rotation=25)
ax.set(ylabel="First response (simulated ms)", ylim=(-2, 52))
ax.grid(axis="y", alpha=.25)
ax.legend(ncols=3, frameon=False, loc="upper left")
save(figure, "response")

figure, axes = plt.subplots(2, 1, figsize=(3.45, 2.65), sharex=True)
selected = [r for r in rows if r["experiment"] == "quantum" and r["workload"] == "mixed"]
quanta = sorted({int(r["quantum_ms"]) for r in selected})
for ax, metric, label in zip(axes, ("wait_mean_ms", "switches"), ("Mean wait (ms)", "Switches (count)")):
    group = [[float(r[metric]) for r in selected if int(r["quantum_ms"]) == q] for q in quanta]
    ax.plot(quanta, [median(g) for g in group], "o-", color="#24596f", ms=2.6, lw=1.1)
    ax.fill_between(quanta, [min(g) for g in group], [max(g) for g in group], color="#d6e5ea")
    ax.axvline(4, linestyle="--", color="#91541c", lw=.8)
    ax.set_ylabel(label)
    ax.grid(axis="y", alpha=.25)
axes[-1].set_xlabel("Round-robin quantum (simulated ms)")
save(figure, "quantum")
