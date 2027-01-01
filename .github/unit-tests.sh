#!/usr/bin/env bash
# Runs the unit tests in a build folder without game data and leaves the log in $RUNNER_TEMP/logs (build-check.yml).
# Usage: unit-tests.sh <folder with mc2_tests> [data|all] [more exclude lists]
#   data = leave out only the cases that read a game install (Windows); all = every line of tests/unit/box_exclude.txt (Linux, macOS)
set -uo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
build=$1; which=${2:-all}; shift; shift || true
mkdir -p "$RUNNER_TEMP/logs"; log="$RUNNER_TEMP/logs/unit-tests.txt"
keep='.'; [ "$which" = data ] && keep='# reads '
exclude=$({ tr -d '\r' < "$root/tests/unit/box_exclude.txt" | grep -E "$keep"
            [ $# = 0 ] || tr -d '\r' < "$1"; } | grep -v '^#' | sed 's/ *#.*//' | grep . | paste -sd, -)
echo "left out: $exclude"
cd "$build" || exit 2     # some tests find the source files from the build folder
SDL_AUDIODRIVER=dummy SDL_VIDEODRIVER=dummy ./mc2_tests --no-breaks --no-colors --test-case-exclude="$exclude" > "$log" 2>&1
rc=$?
grep -aE '^\[doctest\] (test cases|assertions|Status)' "$log" || { echo "the tests stopped before the end (exit code $rc)"; tail -n 60 "$log"; }
if [ "$rc" != 0 ]; then
  echo "::group::failed cases"; grep -aE -A 12 'ERROR: |FATAL ERROR' "$log" | head -n 400; echo "::endgroup::"
fi
{ echo "### Unit tests: exit code $rc"; echo '```'; grep -aE '^\[doctest\] (test cases|assertions|Status)' "$log"
  grep -aE '^TEST CASE: ' "$log" | sort | uniq -c | head -n 60; echo '```'; } >> "$GITHUB_STEP_SUMMARY"
exit "$rc"
