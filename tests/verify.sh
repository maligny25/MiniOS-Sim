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

echo "Summary: $PASS passed,$FAIL failed"
[ "$FAIL" -eq 0 ]
