#!/usr/bin/env bash
#
# Runs every test for the virtual memory manager.
# Usage (from anywhere): bash tests/run_tests.sh
#
# 1. Builds vm and checks both reference files (values and statistics).
# 2. Runs generated address files for README Section 9 tests 1, 2, 3, and 8.
# 3. Builds and runs the C unit tests (tests/test_tlb.c, tests/test_vm.c).

set -u
cd "$(dirname "$0")/.." || exit 1

pass=0
fail=0
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

check() {   # check ACTUAL EXPECTED DESCRIPTION
    if [ "$1" = "$2" ]; then
        echo "PASS: $3"
        pass=$((pass + 1))
    else
        echo "FAIL: $3 (expected '$2', got '$1')"
        fail=$((fail + 1))
    fi
}

stat_of()     { grep "^$2:" "$1" | sed 's/^.*: //'; }    # our output: "Name: value"
ref_stat_of() { grep "^$2 =" "$1" | sed 's/^.* = //'; }  # reference:  "Name = value"
values_of()   { grep -o 'Value: -\{0,1\}[0-9]*' "$1" | awk '{print $2}'; }

# Signed byte stored at each logical address, read straight from the backing store
expected_values() {
    while read -r addr; do
        [ -n "$addr" ] && od -An -t d1 -j "$addr" -N 1 BACKING_STORE.bin | tr -d ' '
    done < "$1"
}

pages_to_addresses() { for p in "$@"; do echo $((p * 256)); done; }

echo "=== Build ==="
if gcc -Wall -Wextra -std=c11 vm.c -o vm; then
    check ok ok "vm.c compiles"
else
    check failed ok "vm.c compiles"
    exit 1
fi

echo
echo "=== Reference files ==="
for pair in "addresses.txt correct.txt" "large_address.txt large_correct.txt"; do
    set -- $pair
    input=$1
    ref=$2
    out="$TMP/out.txt"
    ./vm BACKING_STORE.bin "$input" > "$out"

    check "$(values_of "$out" | wc -l | tr -d ' ')" "$(grep -c '[0-9]' "$input")" \
          "$input: every address translated"
    if diff -q <(values_of "$out") <(grep -E '^-?[0-9]+$' "$ref") > /dev/null; then
        check same same "$input: values match $ref"
    else
        check different same "$input: values match $ref"
    fi
    for name in "Page Faults" "Page Fault Rate" "TLB Hits" "TLB Hit Rate"; do
        check "$(stat_of "$out" "$name")" "$(ref_stat_of "$ref" "$name")" "$input: $name"
    done
done

echo
echo "=== README additional tests 1, 2, 3, 8 ==="
run_case() {   # run_case NAME ADDRESS_FILE -> output in $TMP/NAME.out
    ./vm BACKING_STORE.bin "$2" > "$TMP/$1.out"
    if diff -q <(values_of "$TMP/$1.out") <(expected_values "$2") > /dev/null; then
        check same same "$1: values match the backing store"
    else
        check different same "$1: values match the backing store"
    fi
}

# Test 1: same page accessed repeatedly
for i in $(seq 0 9); do echo $((5 * 256 + i)); done > "$TMP/repeat.txt"
run_case repeat "$TMP/repeat.txt"
check "$(stat_of "$TMP/repeat.out" "Page Faults")" 1 "repeat: one page fault"
check "$(stat_of "$TMP/repeat.out" "TLB Hits")" 9 "repeat: every later access is a TLB hit"

# Test 2: more than 16 distinct pages (TLB replacement)
#   pages 0-16 fill and overflow the TLB; page 0 is then a TLB miss but
#   still resident; page 16 is still in the TLB
pages_to_addresses $(seq 0 16) 0 16 > "$TMP/tlb.txt"
run_case tlb "$TMP/tlb.txt"
check "$(stat_of "$TMP/tlb.out" "Page Faults")" 17 "tlb: page 0 replaced in TLB but not a page fault"
check "$(stat_of "$TMP/tlb.out" "TLB Hits")" 1 "tlb: page 16 still in the TLB"

# Test 3: more than 64 distinct pages (page replacement)
#   pages 0-64 force one eviction (page 0, the LRU page); page 0 then faults again
pages_to_addresses $(seq 0 64) 0 > "$TMP/evict.txt"
run_case evict "$TMP/evict.txt"
check "$(stat_of "$TMP/evict.out" "Page Faults")" 66 "evict: evicted page faults again"

# Test 8: empty address file
: > "$TMP/empty.txt"
./vm BACKING_STORE.bin "$TMP/empty.txt" > "$TMP/empty.out"
check "$?" 0 "empty: program exits normally"
check "$(stat_of "$TMP/empty.out" "Total Addresses")" 0 "empty: zero addresses"
check "$(stat_of "$TMP/empty.out" "Page Fault Rate")" "0.00%" "empty: page fault rate without dividing by zero"
check "$(stat_of "$TMP/empty.out" "TLB Hit Rate")" "0.00%" "empty: TLB hit rate without dividing by zero"

echo
echo "=== Unit tests ==="
for t in test_tlb test_vm; do
    if gcc -Wall -Wextra -std=c11 -Wno-unused-function "tests/$t.c" -o "$TMP/$t" \
       && "$TMP/$t" > "$TMP/$t.log"; then
        check ok ok "$t: all checks pass"
    else
        check failed ok "$t: all checks pass"
        grep FAIL "$TMP/$t.log" 2>/dev/null
    fi
done

echo
echo "=== $pass passed, $fail failed ==="
[ "$fail" -eq 0 ]
