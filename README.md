# MiniOS-Sim

A modular, tick-driven operating system simulator written in C11 (`-std=c11 -Wall -Wextra -pthread`) for **CEN 302 Operating Systems**.

Milestone 1 (`m1`) implements a deterministic process lifecycle engine and CPU scheduler supporting five scheduling policies, preemption, context-switch overhead modeling, starvation aging, state-transition tracing, and automated policy comparison. Milestone 2 (`m2`, in progress) adds deterministic LCG variant/workload generation (`variant`), ThreadSanitizer verification (`make tsan`), POSIX thread synchronization (`sync`), and deadlock handling (`deadlock`).

---

## Project Architecture

```text
MiniOS/
├── Makefile
├── README.md
├── src/
│   ├── main.c                  # CLI parser, flag validation, and subcommand router
│   ├── variant.h               # Deterministic LCG PRNG and variant generator API
│   ├── variant.c               # Variant mapping (mod 36), --workload, and --refs
│   └── sched/
│       ├── sched.h             # PCB structure, process states, and scheduler API
│       └── sched.c             # Discrete-tick simulation core, policies, and metrics
└── tests/
    ├── verify.sh               # Automated CLI exit-code and regression test suite
    ├── sched-io.txt            # Multi-burst CPU/I/O transitions & IDLE gap handling
    ├── sched-rr-worked.txt     # Round-Robin FIFO queue ordering on simultaneous events
    ├── sched-srtf-preempt.txt  # Shortest Remaining Time First preemption & tie-breaking
    ├── sched-prio-aging.txt    # Preemptive Priority with aging & I/O return
    └── sched-boundary.txt      # Boundary case: simultaneous arrival & quantum expiry
```

---

## Assigned Project Variants

| Subsystem | Assigned Variant | Target Milestone |
| :--- | :--- | :--- |
| **Extra Scheduler** | Multi-Level Feedback Queue (`MLFQ`) | Final |
| **Synchronization Problem** | Readers-Writers (`rw`) | M2 |
| **Memory Allocator** | Next Fit (`next`) | Final |
| **Page Replacement** | Least Frequently Used (`LFU`) | Final |

---

## Build & Test Instructions

Compile the project with strict warning checks enabled:

```bash
make clean && make
```

Compile with ThreadSanitizer (`-fsanitize=thread -g -O1`) for multi-threaded concurrency verification:

```bash
make tsan
```

Run the automated CLI exit-code and regression verification suite:

```bash
make test
```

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

### Generate Deterministic Variants & Workloads
```bash
./minios variant <student_id> [--workload | --refs]
```

### Scheduler CLI Options

| Flag | Description | Default |
| :--- | :--- | :--- |
| `-a <policy>` | Scheduling algorithm: `fcfs`, `sjf`, `srtf`, `prio`, or `rr` | *Required* (unless `--compare`) |
| `-q <int>` | Time quantum for Round-Robin (`rr`) | `4` |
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
   - **`fcfs` / `rr`:** FIFO queue order (`ready_enter_time`, then insertion sequence `ready_seq`).
   - **`sjf` / `srtf`:** Shortest remaining CPU burst, then earliest `READY` timestamp, then lexicographical `PID`.
   - **`prio`:** Lowest numeric priority value (highest priority), then earliest `READY` timestamp, then lexicographical `PID`.

---

## Examples & Boundary Case Verification

### Standard Scheduler Examples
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

### Boundary Case: Simultaneous Arrival & Quantum Expiry (`tests/sched-boundary.txt`)
Tests Round-Robin (`q=2`) when `P2` arrives at `t=2` at the exact tick `P1`'s time slice expires (`P1` arrives at `0` with burst `4`; `P2` arrives at `2` with burst `1`):

```bash
./minios sched -a rr -q 2 --csv tests/sched-boundary.txt
```

Expected CSV output (`P2` enters the ready queue before `P1` is re-queued):
```text
pid,arrival,completion,turnaround,waiting,response
P1,0,5,5,1,0
P2,2,3,1,0,0
```

### Deterministic Variant Check Case
```bash
./minios variant 220201047
```

Expected output:
```text
v = 27 -> hrrn, rw, buddy, lfu
```

---

## Workload File Format

Lines starting with `#` and blank lines are ignored. Each process entry follows:

```text
<PID> <ARRIVAL> <PRIORITY> <CPU_BURST_1> [IO_BURST_1 CPU_BURST_2 ...]
```

- Burst sequences must contain an odd number of positive integers (starting and ending with a CPU burst).
- Lower numeric priority values represent higher scheduling priority (`0` is highest).

## Synchronization Module (`sync`)

All synchronization primitives are implemented in C11 using POSIX threads (`pthread_mutex_t` and `pthread_cond_t`) without `<semaphore.h>`, and verified for zero data races under ThreadSanitizer (`make tsan`).

### B1 — Data Race Demonstration (`sync race`)

Demonstrates critical-section protection versus unsynchronized concurrent updates across `T` threads incrementing a shared counter `N` times:

```bash
./minios sync race -t 4 -n 500000
./minios sync race -t 4 -n 500000 --unsafe
```

* **Protected mode (default):** Acquires a `pthread_mutex_t` around each increment, deterministically producing `Actual == T * N`.
* **Unsafe mode (`--unsafe`):** Performs unsynchronized `counter++` read-modify-write operations without locking. Due to thread interleaving and lost updates, `Actual` is non-deterministic and typically strictly less than `T * N` on multi-core runs (while completing faster due to the absence of lock contention). Because `--unsafe` is intentionally non-deterministic, `tests/verify.sh` asserts exact totals only in protected mode.

### B2 — Producer-Consumer & Custom Counting Semaphore (`sync pc`)

Implements a custom counting semaphore (`csem_t` in `src/sync/csem.c`) built from `pthread_mutex_t` and `pthread_cond_t` to coordinate `P` producers and `C` consumers over a circular bounded buffer of capacity `B` for `N` items:

```bash
./minios sync pc -p 3 -c 4 -b 5 -n 10000
```

* Verifies lossless, duplicate-free transfer by checking `Produced == N`, `Consumed == N`, and `ConsumedSum == N * (N + 1) / 2`.
