#!/bin/sh
# Runs one part of a Qt test program, so that ctest can run the parts side by
# side: every COUNT-th test function, starting with number INDEX (from 0). All
# parts together run every function exactly once.
#
# Usage: run_part.sh <test program> <index> <count>
set -eu
program=$1 index=$2 count=$3
all=$("$program" -functions | sed -n 's/^\([A-Za-z_][A-Za-z0-9_]*\)()$/\1/p')
part=$(printf '%s\n' "$all" | awk -v i="$index" -v n="$count" 'NR % n == i')
[ -n "$part" ] || { echo "no test functions in part $index of $count of $program" >&2; exit 1; }
# shellcheck disable=SC2086  # one argument per function name
exec "$program" $part
