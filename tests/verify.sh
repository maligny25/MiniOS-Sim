#!/usr/bin/env bash
set -u

PASS=0
FAIL=0

check_exit() {
    local desc="$1"
    local expected_rc="$2"
    shift 2
    "$@" >/dev/null 2>&1
    local rc=$?
    if [ "$rc" -eq "$expected_rc" ]; then
        echo "PASS: $desc (exit=$rc)"
        PASS=$((PASS + 1))
    else
        echo "FAIL: $desc (expected exit=$expected_rc, got=$rc)"
        FAIL=$((FAIL + 1))
    fi
}

check_output() {
    local desc="$1"
    local expected="$2"
    shift 2
    local out
    out=$("$@" 2>&1)
    local rc=$?
    if [ "$rc" -eq 0 ] && [ "$out" = "$expected" ]; then
        echo "PASS: $desc"
        PASS=$((PASS + 1))
    else
        echo "FAIL: $desc (exit=$rc, out='$out')"
        FAIL=$((FAIL + 1))
    fi
}

# 1. Invalid inputs (must exit with status 1)
check_exit "no arguments" 1 ./minios
check_exit "unknown subcommand" 1 ./minios unknown arg
check_exit "missing policy flag" 1 ./minios sched tests/sched-io.txt
check_exit "invalid quantum (-q 0)" 1 ./minios sched -a rr -q 0 tests/sched-io.txt
check_exit "nonexistent input file" 1 ./minios sched -a fcfs tests/does-not-exist.txt
check_exit "invalid student id in variant" 1 ./minios variant abc

# 2. Valid CLI & deterministic checks (must exit with status 0)
EXPECTED_CSV=$'pid,arrival,completion,turnaround,waiting,response\nP1,0,5,5,0,0\nP2,1,3,2,1,1'
check_output "valid sched fcfs --csv (tests/sched-io.txt)" "$EXPECTED_CSV" ./minios sched -a fcfs --csv tests/sched-io.txt

EXPECTED_EDGE=$'pid,arrival,completion,turnaround,waiting,response\nP1,0,5,5,1,0\nP2,2,3,1,0,0'
check_output "boundary case: arrival at quantum expiry (tests/sched-boundary.txt)" "$EXPECTED_EDGE" ./minios sched -a rr -q 2 --csv tests/sched-boundary.txt

check_output "valid variant check case" "v = 27 -> hrrn, rw, buddy, lfu" ./minios variant 220201047

# 3. Module B1 (sync race) checks
check_exit "invalid sync subcommand" 1 ./minios sync unknown
check_exit "invalid thread count in sync race (-t 0)" 1 ./minios sync race -t 0 -n 100
check_exit "invalid thread count in sync race (-t 65)" 1 ./minios sync race -t 65 -n 100

RACE_OUT=$(./minios sync race -t 4 -n 50000 2>&1)
RACE_RC=$?
if [ "$RACE_RC" -eq 0 ] && echo "$RACE_OUT" | grep -q "Expected: 200000 | Actual: 200000"; then
    echo "PASS: sync race mutex mode (4 threads x 50000 = 200000)"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync race mutex mode (exit=$RACE_RC, out='$RACE_OUT')"
    FAIL=$((FAIL + 1))
fi

# 4. Module B2 (sync pc & csem_t) checks
check_exit "invalid producer count in sync pc (-p 0)" 1 ./minios sync pc -p 0 -c 2 -b 4 -n 100
check_exit "invalid buffer size in sync pc (-b 0)" 1 ./minios sync pc -p 2 -c 2 -b 0 -n 100

PC_OUT=$(./minios sync pc -p 2 -c 2 -b 1 -n 50 --seed 42 2>&1)
PC_RC=$?
if [ "$PC_RC" -eq 0 ] && echo "$PC_OUT" | grep -q "Produced: 50 (sum=1275) | Consumed: 50 (sum=1275) | ExpectedSum: 1275"; then
    echo "PASS: sync pc bounded buffer size 1 with --seed (2P/2C, B=1, N=50)"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync pc bounded buffer (exit=$PC_RC, out='$PC_OUT')"
    FAIL=$((FAIL + 1))
fi

# 5. Module B3 (sync philo) checks
check_exit "invalid philosopher count in sync philo (-n 1)" 1 ./minios sync philo -n 1 -m 10
check_exit "invalid meal count in sync philo (-m 0)" 1 ./minios sync philo -n 5 -m 0

PHILO_ORD_OUT=$(./minios sync philo -n 2 -m 50 --strategy ordered --seed 7 2>&1)
PHILO_ORD_RC=$?
if [ "$PHILO_ORD_RC" -eq 0 ] && echo "$PHILO_ORD_OUT" | grep -q "ExpectedMeals: 100 | ActualMeals: 100 | AllPhilosComplete: yes"; then
    echo "PASS: sync philo ordered strategy (-n 2 x 50 meals = 100)"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync philo ordered strategy (exit=$PHILO_ORD_RC, out='$PHILO_ORD_OUT')"
    FAIL=$((FAIL + 1))
fi

PHILO_WAIT_OUT=$(./minios sync philo -n 4 -m 30 --strategy waiter --seed 7 2>&1)
PHILO_WAIT_RC=$?
if [ "$PHILO_WAIT_RC" -eq 0 ] && echo "$PHILO_WAIT_OUT" | grep -q "ExpectedMeals: 120 | ActualMeals: 120 | AllPhilosComplete: yes"; then
    echo "PASS: sync philo waiter strategy (-n 4 x 30 meals = 120)"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync philo waiter strategy (exit=$PHILO_WAIT_RC, out='$PHILO_WAIT_OUT')"
    FAIL=$((FAIL + 1))
fi

PHILO_DL_OUT=$(./minios sync philo -n 5 -m 100 --strategy naive 2>&1)
PHILO_DL_RC=$?
if [ "$PHILO_DL_RC" -eq 2 ] && echo "$PHILO_DL_OUT" | grep -q "DEADLOCK suspected"; then
    echo "PASS: sync philo --strategy naive watchdog deadlock detection (exit=2)"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync philo --strategy naive (exit=$PHILO_DL_RC, out='$PHILO_DL_OUT')"
    FAIL=$((FAIL + 1))
fi

# 6. Module B4 (sync rw) checks
check_exit "invalid reader count in sync rw (-r 0)" 1 ./minios sync rw -r 0 -w 2 -n 10
check_exit "invalid writer count in sync rw (-w 0)" 1 ./minios sync rw -r 2 -w 0 -n 10

RW_WP_OUT=$(./minios sync rw -r 4 -w 2 -n 50 --seed 11 2>&1)
RW_WP_RC=$?
if [ "$RW_WP_RC" -eq 0 ] && echo "$RW_WP_OUT" | grep -q "Reads: 200/200 | Writes: 100/100 | FinalValue: 100" && echo "$RW_WP_OUT" | grep -q "^VERIFIED$"; then
    echo "PASS: sync rw writer-pref default with --seed and VERIFIED"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync rw writer-pref mode (exit=$RW_WP_RC, out='$RW_WP_OUT')"
    FAIL=$((FAIL + 1))
fi

RW_ORD_RP=$(./minios sync rw --reader-pref --trace-order 2>&1)
if echo "$RW_ORD_RP" | grep -q "Policy: reader-pref | ControlledSequence: R1 -> W1 -> R2 | EntryOrder: R1 -> R2 -> W1"; then
    echo "PASS: sync rw --trace-order reader-pref allows R2 ahead of queued W1 (R1 -> R2 -> W1)"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync rw --trace-order reader-pref (out='$RW_ORD_RP')"
    FAIL=$((FAIL + 1))
fi

RW_ORD_WP=$(./minios sync rw --trace-order 2>&1)
if echo "$RW_ORD_WP" | grep -q "Policy: writer-pref | ControlledSequence: R1 -> W1 -> R2 | EntryOrder: R1 -> W1 -> R2"; then
    echo "PASS: sync rw --trace-order writer-pref blocks R2 behind queued W1 (R1 -> W1 -> R2)"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync rw --trace-order writer-pref (out='$RW_ORD_WP')"
    FAIL=$((FAIL + 1))
fi

# 7. Module C1 (deadlock bank) & Module C2 (deadlock detect) checks
check_exit "missing file argument in deadlock bank" 1 ./minios deadlock bank
check_exit "nonexistent file in deadlock detect" 1 ./minios deadlock detect tests/no-such-file.txt

BANK_CHECK=$(./minios deadlock bank tests/deadlock-bank-check.txt 2>&1)
if echo "$BANK_CHECK" | grep -q "Safe sequence: T1 T3 T0 T2 T4" && \
   echo "$BANK_CHECK" | grep -q "REQ T1 1 0 2 -> GRANTED" && \
   echo "$BANK_CHECK" | grep -q "REQ T4 3 3 0 -> WAIT: resources not available" && \
   echo "$BANK_CHECK" | grep -q "REQ T0 0 2 0 -> DENIED: unsafe state" && \
   echo "$BANK_CHECK" | grep -q "REQ T1 9 0 0 -> DENIED: exceeds need" && \
   echo "$BANK_CHECK" | grep -q "REQ T3 0 1 0 -> GRANTED" && \
   echo "$BANK_CHECK" | grep -q "Safe sequence after requests: T1 T3 T0 T2 T4"; then
    echo "PASS: deadlock bank check case, post-denial request, and consistent safe sequence"
    PASS=$((PASS + 1))
else
    echo "FAIL: deadlock bank check case (out='$BANK_CHECK')"
    FAIL=$((FAIL + 1))
fi

BANK_UNSAFE=$(./minios deadlock bank tests/deadlock-bank-unsafe.txt 2>&1)
if echo "$BANK_UNSAFE" | grep -q "^UNSAFE$"; then
    echo "PASS: deadlock bank initial UNSAFE detection"
    PASS=$((PASS + 1))
else
    echo "FAIL: deadlock bank initial UNSAFE detection (out='$BANK_UNSAFE')"
    FAIL=$((FAIL + 1))
fi

DETECT_VICTIM=$(./minios deadlock detect tests/deadlock-detect-victim.txt 2>&1)
if echo "$DETECT_VICTIM" | grep -q "Step 1 - Deadlocked: T1 T2" && \
   echo "$DETECT_VICTIM" | grep -q "Step 1 - Victim: T2 (held 1 units) -> released: 0 1" && \
   echo "$DETECT_VICTIM" | grep -q "^NO DEADLOCK$"; then
    echo "PASS: deadlock detect cycle and tie-breaker victim recovery"
    PASS=$((PASS + 1))
else
    echo "FAIL: deadlock detect cycle and victim recovery (out='$DETECT_VICTIM')"
    FAIL=$((FAIL + 1))
fi

DETECT_CLEAN=$(./minios deadlock detect tests/deadlock-detect-clean.txt 2>&1)
if [ "$DETECT_CLEAN" = "NO DEADLOCK" ]; then
    echo "PASS: deadlock detect clean state (NO DEADLOCK)"
    PASS=$((PASS + 1))
else
    echo "FAIL: deadlock detect clean state (out='$DETECT_CLEAN')"
    FAIL=$((FAIL + 1))
fi

echo "Summary: $PASS passed,$FAIL failed"
[ "$FAIL" -eq 0 ]
