# MiniOS-Sim

A modular, tick-driven operating system simulator written in C11 (`-std=c11 -Wall -Wextra -pthread`) for **CEN 302 Operating Systems**.

Milestone 1 (`m1`) implements a deterministic process lifecycle engine and CPU scheduler supporting five scheduling policies, preemption, context-switch overhead modeling, starvation aging, state-transition tracing, and automated policy comparison. Milestone 2 (`m2`) adds deterministic LCG variant/workload generation (`variant`), sanitizer verification (`make asan`, `make tsan`), real POSIX thread synchronization (`sync`: B1–B4), and deadlock avoidance/detection/recovery (`deadlock`: C1–C2).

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
│   ├── sched/
│   │   ├── sched.h             # PCB structure, process states, and scheduler API
│   │   └── sched.c             # Discrete-tick simulation core, policies, and metrics
│   ├── sync/
│   │   ├── csem.h              # Custom counting semaphore API (csem_t)
│   │   ├── csem.c              # Counting semaphore built from mutex + condvar
│   │   ├── sync.h              # Concurrency & synchronization subcommand API
│   │   └── sync.c              # B1 race, B2 bounded buffer, B3 philosophers, B4 rw
│   └── deadlock/
│       ├── deadlock.h          # Deadlock module API
│       └── deadlock.c          # C1 Banker's algorithm & C2 detection/recovery
└── tests/
    ├── verify.sh                   # Automated CLI exit-code and regression test suite
    ├── sched-io.txt                # Multi-burst CPU/I/O transitions & IDLE gap handling
    ├── sched-rr-worked.txt         # Round-Robin FIFO queue ordering on simultaneous events
    ├── sched-srtf-preempt.txt      # Shortest Remaining Time First preemption & tie-breaking
    ├── sched-prio-aging.txt        # Preemptive Priority with aging & I/O return
    ├── sched-boundary.txt          # Boundary case: simultaneous arrival & quantum expiry
    ├── deadlock-bank-check.txt     # Banker's check case & all 4 request outcomes
    ├── deadlock-bank-unsafe.txt    # Initial UNSAFE state detection test
    ├── deadlock-detect-victim.txt  # Deadlock cycle & higher-PID tie-breaker victim recovery
    └── deadlock-detect-clean.txt   # Deadlock-free system verification (NO DEADLOCK)
```

---

## Assigned Project Variants

| Subsystem | Assigned Variant | Target Milestone |
| :--- | :--- | :--- |
| **Extra Scheduler** | Multi-Level Feedback Queue (`MLFQ`) | Final |
| **Synchronization Problem** | Readers-Writers (`rw`, writer-preference) | M2 |
| **Memory Allocator** | Next Fit (`next`) | Final |
| **Page Replacement** | Least Frequently Used (`LFU`) | Final |

---

## Build & Test Instructions

Compile the project with strict warning checks enabled:

```bash
make clean && make
```

Compile with AddressSanitizer and UndefinedBehaviorSanitizer (`-fsanitize=address,undefined -g -O1`):

```bash
make clean && make asan
```

Compile with ThreadSanitizer (`-fsanitize=thread -g -O1`) for multi-threaded concurrency verification:

```bash
make clean && make tsan
```

Run the automated CLI exit-code and regression verification suite:

```bash
make clean && make test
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

### Run Synchronization & Concurrency Modules (`sync`)
```bash
./minios sync race -t <threads> -n <increments> [--unsafe]
./minios sync pc -p <producers> -c <consumers> -b <buffer_size> -n <items> [--seed S]
./minios sync philo -n <philosophers> -m <meals> --strategy <naive|ordered|waiter> [--seed S]
./minios sync rw -r <readers> -w <writers> -n <ops> [--seed S] [--reader-pref] [--trace-order]
```

### Run Deadlock Avoidance & Detection (`deadlock`)
```bash
./minios deadlock bank <input_file>
./minios deadlock detect <input_file>
```

---

## Scheduler CLI Options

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

## Examples & Verification Cases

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

---

## Synchronization Module (`sync`)

All synchronization primitives are implemented in C11 using POSIX threads (`pthread_mutex_t` and `pthread_cond_t`) without `<semaphore.h>`, and verified for zero data races under ThreadSanitizer (`make tsan`).

### B1 — Data Race Demonstration (`sync race`)

Demonstrates critical-section protection versus unsynchronized concurrent updates across `T` threads incrementing a shared counter `N` times:

```bash
./minios sync race -t 4 -n 500000
./minios sync race -t 4 -n 500000 --unsafe
```

- **Protected mode (default):** Acquires a `pthread_mutex_t` around each increment, deterministically producing `Actual == T * N`.
- **Unsafe mode (`--unsafe`):** Performs unsynchronized `counter++` read-modify-write operations without locking. Due to thread interleaving and lost updates, `Actual` is non-deterministic and typically strictly less than `T * N` on multi-core runs.

### B2 — Producer-Consumer & Custom Counting Semaphore (`sync pc`)

Implements a custom counting semaphore (`csem_t` in `src/sync/csem.c`) built from `pthread_mutex_t` and `pthread_cond_t` to coordinate `P` producers and `C` consumers over a circular bounded buffer of capacity `B` for `N` items:

```bash
./minios sync pc -p 2 -c 2 -b 4 -n 100 --seed 5
```

- Logs every `put` and `take` operation with timestamps and buffer occupancy, asserts `0 <= count <= B` on every transition, and verifies lossless, duplicate-free delivery (`Produced == N`, `Consumed == N`, `ConsumedSum == N * (N + 1) / 2`).

### B3 — Dining Philosophers (`sync philo`)

Compares deadlock-prone and deadlock-free fork acquisition strategies across `N` philosophers eating `M` meals each:

```bash
./minios sync philo -n 5 -m 100 --strategy naive
./minios sync philo -n 5 -m 100 --strategy ordered --seed 7
./minios sync philo -n 5 -m 100 --strategy waiter --seed 7
```

- **`naive`:** Acquires left fork then right fork. A watchdog detects stalled progress after 2 seconds, prints `DEADLOCK suspected` along with held/awaited forks per philosopher, and exits with status `2`.
- **`ordered`:** Breaks circular wait by acquiring forks in strictly increasing fork index order.
- **`waiter`:** Uses a counting semaphore (`csem_t` initialized to `N - 1`) to bound table concurrency, reporting per-philosopher meal counts and longest waiting time.

### B4 — Readers-Writers (`sync rw`, Assigned Variant)

Implements writer-preference Readers-Writers using `csem_t` and mutexes:

```bash
./minios sync rw -r 4 -w 2 -n 50 --seed 5
./minios sync rw --trace-order
./minios sync rw --reader-pref --trace-order
```

- Enforces mutual exclusion for writers (`active_readers == 0 && active_writers == 0` on entry) and blocks incoming readers once a writer is queued (`writer_gate_closed == 1`), reporting `MaxSimultaneousReaders`, `LongestWriterWait`, and `VERIFIED`.

---

## Deadlock Module (`deadlock`)

### C1 — Banker's Algorithm (`deadlock bank`)

Computes `Available` and `Need`, runs the safety check selecting the lowest eligible process ID at each step, and processes `REQ` entries in file order (`GRANTED`, `DENIED: exceeds need`, `WAIT: resources not available`, or `DENIED: unsafe state`):

```bash
./minios deadlock bank tests/deadlock-bank-check.txt
./minios deadlock bank tests/deadlock-bank-unsafe.txt
```

### C2 — Deadlock Detection & Recovery (`deadlock detect`)

Detects deadlocked processes from `AVAILABLE`, `ALLOCATION`, and `REQUEST` matrices. When a deadlock exists, terminates the victim holding the fewest total resource units (breaking ties by higher PID), releases its resources, and re-runs detection until `NO DEADLOCK`:

```bash
./minios deadlock detect tests/deadlock-detect-victim.txt
./minios deadlock detect tests/deadlock-detect-clean.txt
```