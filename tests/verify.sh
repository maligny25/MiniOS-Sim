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

PC_OUT=$(./minios sync pc -p 3 -c 4 -b 5 -n 1000 2>&1)
PC_RC=$?
if [ "$PC_RC" -eq 0 ] && echo "$PC_OUT" | grep -q "Produced: 1000 (sum=500500) | Consumed: 1000 (sum=500500) | ExpectedSum: 500500"; then
    echo "PASS: sync pc bounded buffer (3P/4C, B=5, N=1000)"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync pc bounded buffer (exit=$PC_RC, out='$PC_OUT')"
    FAIL=$((FAIL + 1))
fi

# 5. Module B3 (sync philo) checks
check_exit "invalid philosopher count in sync philo (-n 1)" 1 ./minios sync philo -n 1 -m 10
check_exit "invalid meal count in sync philo (-m 0)" 1 ./minios sync philo -n 5 -m 0

PHILO_MIN_OUT=$(./minios sync philo -n 2 -m 200 2>&1)
PHILO_MIN_RC=$?
if [ "$PHILO_MIN_RC" -eq 0 ] && echo "$PHILO_MIN_OUT" | grep -q "ExpectedMeals: 400 | ActualMeals: 400 | AllPhilosComplete: yes"; then
    echo "PASS: sync philo ordered mode minimum philosophers (-n 2 x 200 meals = 400)"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync philo ordered mode minimum philosophers (exit=$PHILO_MIN_RC, out='$PHILO_MIN_OUT')"
    FAIL=$((FAIL + 1))
fi

PHILO_DL_OUT=$(./minios sync philo -n 5 -m 100 --deadlock 2>&1)
PHILO_DL_RC=$?
if [ "$PHILO_DL_RC" -eq 0 ] && echo "$PHILO_DL_OUT" | grep -q "Deadlock detected (5/5 philosophers"; then
    echo "PASS: sync philo --deadlock mode (5/5 circular wait detected)"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync philo --deadlock mode (exit=$PHILO_DL_RC, out='$PHILO_DL_OUT')"
    FAIL=$((FAIL + 1))
fi

# 6. Module B4 (sync rw) checks
check_exit "invalid reader count in sync rw (-r 0)" 1 ./minios sync rw -r 0 -w 2 -n 10
check_exit "invalid writer count in sync rw (-w 0)" 1 ./minios sync rw -r 2 -w 0 -n 10

RW_RP_OUT=$(./minios sync rw -r 4 -w 2 -n 500 2>&1)
RW_RP_RC=$?
if [ "$RW_RP_RC" -eq 0 ] && echo "$RW_RP_OUT" | grep -q "Reads: 2000/2000 | Writes: 1000/1000 | FinalValue: 1000"; then
    echo "PASS: sync rw reader-pref mode (Reads=2000, Writes=1000, FinalValue=1000)"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync rw reader-pref mode (exit=$RW_RP_RC, out='$RW_RP_OUT')"
    FAIL=$((FAIL + 1))
fi

RW_WP_OUT=$(./minios sync rw -r 4 -w 2 -n 500 --writer-pref 2>&1)
RW_WP_RC=$?
if [ "$RW_WP_RC" -eq 0 ] && echo "$RW_WP_OUT" | grep -q "Reads: 2000/2000 | Writes: 1000/1000 | FinalValue: 1000"; then
    echo "PASS: sync rw --writer-pref mode (Reads=2000, Writes=1000, FinalValue=1000)"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync rw --writer-pref mode (exit=$RW_WP_RC, out='$RW_WP_OUT')"
    FAIL=$((FAIL + 1))
fi
RW_ORD_RP=$(./minios sync rw --trace-order 2>&1)
if echo "$RW_ORD_RP" | grep -q "Policy: reader-pref | ControlledSequence: R1 -> W1 -> R2 | EntryOrder: R1 -> R2 -> W1"; then
    echo "PASS: sync rw --trace-order reader-pref allows R2 ahead of queued W1 (R1 -> R2 -> W1)"
    PASS=$((PASS + 1))
else
    echo "FAIL: sync rw --trace-order reader-pref (out='$RW_ORD_RP')"
    FAIL=$((FAIL + 1))
fi

RW_ORD_WP=$(./minios sync rw --writer-pref --trace-order 2>&1)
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
   echo "$BANK_CHECK" | grep -q "REQ T1 9 0 0 -> DENIED: exceeds need"; then
    echo "PASS: deadlock bank check case and all 4 request outcomes"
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
