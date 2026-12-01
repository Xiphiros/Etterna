#!/usr/bin/env bash
# Builds and runs the standalone tests of the engine-free training units.
#
# Each tests/training/test_*.cpp is one program with its own main(). It names the unit sources it
# links on lines of the form "// sources: <path> [<path> ...]", with paths relative to the
# repository root. A test exits 0 when every check passes. The units under test include no engine
# header, so a C++20 compiler is all a run needs.
#
# Usage: tests/training/run.sh [name filter]
#   With a filter, only tests whose file name contains it are built and run.
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
filter="${1:-}"
cxx="${CXX:-g++}"
out="$(mktemp -d "${TMPDIR:-/tmp}/training-tests.XXXXXX")"
trap 'rm -rf "$out"' EXIT

ran=0
failed=0
for test in "$root"/tests/training/test_*.cpp; do
	[ -e "$test" ] || continue
	name="$(basename "$test" .cpp)"
	if [ -n "$filter" ] && [[ "$name" != *"$filter"* ]]; then
		continue
	fi
	sources=()
	while IFS= read -r line; do
		for path in $line; do
			sources+=("$root/$path")
		done
	done < <(sed -n 's|^// sources:||p' "$test")
	ran=$((ran + 1))
	if ! "$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -I "$root/src" -I "$root/tests/training" \
		-o "$out/$name" "$test" "${sources[@]}"; then
		echo "[FAIL] $name: does not compile"
		failed=$((failed + 1))
		continue
	fi
	if (cd "$root" && "$out/$name"); then
		echo "[ OK ] $name"
	else
		echo "[FAIL] $name: exit $?"
		failed=$((failed + 1))
	fi
done

echo "training tests: $ran run, $failed failed"
[ "$ran" -gt 0 ] && [ "$failed" -eq 0 ]
