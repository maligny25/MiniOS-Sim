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

echo "Summary: $PASS passed,$FAIL failed"
[ "$FAIL" -eq 0 ]
