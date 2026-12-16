# GPU Cluster Job Scheduler

## What the project is

A C11 discrete-event simulator for a shared queue of jobs on interchangeable GPU slots. It implements FCFS, SJF, SRTF, round robin, multilevel feedback queues (MLFQ), strict priority, and lottery scheduling. The broken target omits MLFQ priority boosts so short arrivals can starve a long job. This project grew out of Branden Romero’s earlier CPU scheduling work. OpenAI Codex assisted with the C implementation, tests, benchmark harness, figures, and manuscript. The lottery's pseudorandom generator follows the SplitMix design of Steele, Lea, and Flood. [SPLITMIX paper](https://doi.org/10.1145/2660193.2660195)

## Prerequisites and versions

Linux with a C11 compiler and GNU Make. The reported runs used Alpine Linux 3.23, GCC 15.2.0, and GNU Make 4.4.1. Repeating the experiment requires Python 3.12 or later. Generating vector figures requires Matplotlib 3.8 or later. Rebuilding the paper also requires a LaTeX distribution with IEEEtran and `latexmk`, or Tectonic.

## Build

```sh
make
make check
```

`make check` runs the five-job hand-check traces, I/O and exclusive-dispatch checks, the broken/fixed starvation demonstration, and a lottery check. Both targets compile with `-std=c11 -Wall -Wextra -pthread`.

## Run

```sh
./scheduler workloads/hand.txt srtf --gpus 1
./scheduler workloads/mixed.txt rr --gpus 40 --quantum 2
./scheduler-broken workloads/starvation.txt mlfq --gpus 1 --limit 200
./scheduler workloads/starvation.txt mlfq --gpus 1 --limit 200
```

Rows contain `name arrival cpu io priority [tickets]`. Times are simulated milliseconds. Positive I/O separates two equal CPU bursts, smaller priority numbers run first, and tickets default to one. The default is 40 slots. Use `--csv` for one summary row or `--job-rows` for job-level waiting, response and turnaround followed by the summary.

## Reproduce the paper’s results

```sh
make measure
make figures
cd docs
latexmk -pdf paper.tex
```

`make measure` first runs the correctness suite, then executes each condition five times. Every policy uses the same scaled work queues and lottery seeds are 42–46. It writes trial summaries, exact integer latency histograms for the policy matrix, seed-specific lottery draws, machine metadata, and raw starvation excerpts and traces to `results/`. Wall times include the child process and output capture and vary with host load. Use `python3 bench/run.py --out /tmp/gpu-scheduler-rerun` to retain the checked-in measurements while running a new comparison. `make figures` regenerates the vector plots, tables, and verbatim excerpts from the checked-in results. The host was a local Ryzen 7 7435HS with 8 cores and 16 GiB RAM. The Alpine guest used 2 vCPUs and 1.5 GiB of configured memory.
