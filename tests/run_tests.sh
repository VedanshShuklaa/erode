#!/bin/bash
# Usage: tests/run_tests.sh [path to erode], builds must be done first
# pass/ holds programs that run and print their "# expect:" lines
# fail/ holds programs that must be rejected with their "# error:" line

tests=$(cd "$(dirname "$0")" && pwd)
erode=$(realpath "${1:-$tests/../build/erode}")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work" || exit 1

# The sanitizer catches leaks, double frees and use after free in the output
clang -c -g -fsanitize=address "$tests/../runtime/runtime.c" -o runtime.o || exit 1

passed=0
failed=0

report() {
    if [ "$1" = ok ]; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        echo "FAILED $2"
        echo "$3"
    fi
}

for file in "$tests"/pass/*.er; do
    rm -f output.ll program
    expected=$(sed -n 's/^# expect: //p' "$file")
    actual=$("$erode" "$file" output 2>&1 &&
        clang -w -fsanitize=address output.ll runtime.o -o program -pthread 2>&1 &&
        timeout 20 ./program 2>&1)
    status=$?
    if [ $status -eq 0 ] && [ "$actual" = "$expected" ]; then
        report ok
    else
        report bad "$file" "$actual"
    fi
done

for file in "$tests"/fail/*.er; do
    expected=$(sed -n 's/^# error: //p' "$file")
    actual=$("$erode" "$file" test-borrow 2>&1)
    status=$?
    if [ $status -eq 1 ] && [[ "$actual" == *"$expected"* ]]; then
        report ok
    else
        report bad "$file" "$actual"
    fi
done

echo "$passed passed, $failed failed"
[ $failed -eq 0 ]
