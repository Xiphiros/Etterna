#!/usr/bin/env bash
# Builds and runs the standalone tests of the training units and of the ruleset engine.
#
# Each tests/training/test_*.cpp and each src/Etterna/RulesetEngine/tests/test_*.cpp is one program
# with its own main(). It describes its build on comment lines, with paths relative to the
# repository root:
#   // sources:  unit sources to compile and link
#   // includes: extra include directories
#   // libs:     prebuilt libraries to link, in link order
# A test exits 0 when every check passes. Most units include no engine header, so a C++20 compiler
# is all their tests need. A test that names a library is skipped when that library has not been
# built, for example on a machine without an engine build folder.
#
# Usage: tests/training/run.sh [name filter]
#   With a filter, only tests whose file name contains it are built and run.
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
filter="${1:-}"
cxx="${CXX:-g++}"
out="$(mktemp -d "${TMPDIR:-/tmp}/training-tests.XXXXXX")"
trap 'rm -rf "$out"' EXIT

# Prints the words of every "// <tag>:" line of a test, one per line.
words_of() {
	local tag="$1" file="$2" line word
	while IFS= read -r line; do
		for word in $line; do
			printf '%s\n' "$word"
		done
	done < <(sed -n "s|^// $tag:||p" "$file")
}

ran=0
failed=0
skipped=0
for test in "$root"/tests/training/test_*.cpp "$root"/src/Etterna/RulesetEngine/tests/test_*.cpp; do
	[ -e "$test" ] || continue
	name="$(basename "$test" .cpp)"
	if [ -n "$filter" ] && [[ "$name" != *"$filter"* ]]; then
		continue
	fi
	sources=()
	while IFS= read -r path; do sources+=("$root/$path"); done < <(words_of sources "$test")
	includes=()
	while IFS= read -r path; do includes+=(-I "$root/$path"); done < <(words_of includes "$test")
	libs=()
	missing=""
	while IFS= read -r path; do
		libs+=("$root/$path")
		[ -e "$root/$path" ] || missing="$path"
	done < <(words_of libs "$test")
	if [ -n "$missing" ]; then
		echo "[SKIP] $name: $missing is not built"
		skipped=$((skipped + 1))
		continue
	fi
	ran=$((ran + 1))
	if ! "$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -I "$root/src" -I "$root/tests/training" \
		"${includes[@]}" -o "$out/$name" "$test" "${sources[@]}" "${libs[@]}"; then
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

echo "training tests: $ran run, $failed failed, $skipped skipped"
[ "$ran" -gt 0 ] && [ "$failed" -eq 0 ]
