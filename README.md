# MiniOS-Sim

A modular, tick-driven operating system simulator written in C11 (`-std=c11 -Wall -Wextra -pthread`) for **CEN 302 Operating Systems**.

Milestone 1 (`m1`) implements a deterministic process lifecycle engine and CPU scheduler supporting five scheduling policies, preemption, context-switch overhead modeling, starvation aging, state-transition tracing, and automated policy comparison.

---

## Project Architecture

```text
MiniOS/
├── Makefile
├── README.md
├── src/
│   ├── main.c                  # CLI parser, flag validation, and subcommand router
│   └── sched/
│       ├── sched.h             # PCB structure, process states, and scheduler API
│       └── sched.c             # Discrete-tick simulation core, policies, and metrics
└── tests/
    ├── sched-io.txt            # Multi-burst CPU/I/O transitions & IDLE gap handling
    ├── sched-rr-worked.txt     # Round-Robin FIFO queue ordering on simultaneous events
    ├── sched-srtf-preempt.txt  # Shortest Remaining Time First preemption & tie-breaking
    └── sched-prio-aging.txt    # Preemptive Priority with aging & I/O return
```

---

## Assigned Project Variants

| Subsystem | Assigned Variant | Target Milestone |
| :--- | :--- | :--- |
| **Extra Scheduler** | Multi-Level Feedback Queue (`MLFQ`) | M2 |
| **Synchronization Problem** | Readers-Writers | M2 |
| **Memory Allocator** | Next Fit | M3 |
| **Page Replacement** | Least Frequently Used (`LFU`) | M3 |

---

## Build Instructions

Compile the project with strict warning checks enabled:

```bash
make clean && make
```

This produces the `./minios` executable with zero compiler warnings.

---

## Usage

### Run a Single Scheduling Policy
```bash
./minios sched -a <policy> [-q QUANTUM] [-c SWITCH_COST] [--aging N] [--trace] [--csv] <workload_file>
```

### Compare All Policies Side-by-Side
```bash
./minios sched --compare [-q QUANTUM] [-c SWITCH_COST] [--aging N] <workload_file>
```

### CLI Options

| Flag | Description | Default |
| :--- | :--- | :--- |
| `-a <policy>` | Scheduling algorithm: `fcfs`, `sjf`, `srtf`, `prio`, or `rr` | *Required* (unless `--compare`) |
| `-q <int>` | Time quantum for Round-Robin (`rr`) | `2` |
| `-c <int>` | Context-switch overhead in CPU ticks (`IDLE` cycles between distinct processes) | `0` |
| `--aging <int>` | Priority boost interval (decrements priority value every `N` ready ticks in `prio`) | `0` (disabled) |
| `--trace` | Print tick-by-tick state transitions (`NEW`, `READY`, `RUNNING`, `WAITING`, `TERMINATED`) | Off |
| `--csv` | Output per-process metrics in machine-readable CSV format | Off |
| `--compare` | Execute all 5 policies on the same workload and print an average metrics table | Off |

---

## Scheduling Semantics & Tie-Breaking

At each discrete tick $t$, events are processed in deterministic order:

1. **Arrivals & I/O Completions:** Processes arriving at tick $t$ (`NEW -> READY`) and finishing I/O bursts (`WAITING -> READY`) enter the ready queue first.
2. **Preemptions & Quantum Expiry:** If a running process is preempted (`srtf`, `prio`) or exhausts its time slice (`rr`), it transitions (`RUNNING -> READY`) and is appended to the tail of the ready queue after new arrivals at tick $t$.
3. **Dispatch:** If the CPU is idle and no context switch is in progress, the highest-priority candidate is selected using policy-specific tie-breakers:
   - **`fcfs` / `rr`:** FIFO queue order (`ready_enter_time`, then insertion sequence).
   - **`sjf` / `srtf`:** Shortest remaining CPU burst, then earliest `READY` timestamp, then lexicographical `PID`.
   - **`prio`:** Lowest numeric priority value (highest priority), then earliest `READY` timestamp, then lexicographical `PID`.

---

## Examples

```bash
# Round-Robin simulation with quantum 2
./minios sched -a rr -q 2 tests/sched-rr-worked.txt

# Round-Robin with a 1-tick context-switch penalty
./minios sched -a rr -q 2 -c 1 tests/sched-rr-worked.txt

# Preemptive Priority with aging every 3 ticks and full state trace
./minios sched -a prio --aging 3 --trace tests/sched-prio-aging.txt

# Export FCFS multi-burst I/O metrics to CSV
./minios sched -a fcfs --csv tests/sched-io.txt

# Benchmark all five algorithms on the same workload
./minios sched --compare tests/sched-prio-aging.txt
```

---

## Workload File Format

Lines starting with `#` and blank lines are ignored. Each process entry follows:

```text
<PID> <ARRIVAL> <PRIORITY> <CPU_BURST_1> [IO_BURST_1 CPU_BURST_2 ...]
```

* Burst sequences must contain an odd number of positive integers (starting and ending with a CPU burst).
* Lower numeric priority values represent higher scheduling priority (`0` is highest).