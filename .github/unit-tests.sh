#!/usr/bin/env bash
# Builds and runs the unit tests in a configured folder, without game data; the logs lie in $RUNNER_TEMP/logs (build-check.yml).
# Usage: unit-tests.sh <folder> [data|all] [one more exclude list]
#   data = leave out only the cases that read a game install (Windows); all = every line of tests/unit/box_exclude.txt (Linux, macOS)
# A test file that does not compile is left out, so that the others still run; the result is red all the same.
set -uo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
build=$1; which=${2:-all}; more=${3:-/dev/null}
logs="$RUNNER_TEMP/logs"; mkdir -p "$logs"; log="$logs/unit-tests.txt"; : > "$log"
say(){ echo "$*"; echo "$*" >> "$GITHUB_STEP_SUMMARY"; }

left=
if ! cmake --build "$build" --target mc2_tests -- -k 0 > "$logs/build.txt" 2>&1; then
  grep -aE '(error|fatal error)( C[0-9]+)?: |FAILED: ' "$logs/build.txt" | cut -c1-400 | head -n 120
  left=$(grep -a 'FAILED: ' "$logs/build.txt" | grep -oE 'mc2_tests\.dir[/\\]test_[A-Za-z0-9_]+\.cpp' | sed 's/.*[/\\]//' | sort -u)
  [ -n "$left" ] || { tail -n 80 "$logs/build.txt"; say "### The unit tests do not build"; exit 1; }
  say "### Test files that do not compile: $(echo "$left" | paste -sd' ' -)"
  for file in $left; do echo '// left out by .github/unit-tests.sh: does not compile' > "$root/tests/unit/$file"; done
  cmake --build "$build" --target mc2_tests -- -k 0 > "$logs/build2.txt" 2>&1 || { tail -n 80 "$logs/build2.txt"; say "The rest does not link without them."; exit 1; }
fi

keep='.'; [ "$which" = data ] && keep='# reads '
exclude=$({ tr -d '\r' < "$root/tests/unit/box_exclude.txt" | grep -E "$keep"; tr -d '\r' < "$more"; } | grep -v '^#' | sed 's/ *#.*//' | grep . | paste -sd, -)
echo "cases left out: $exclude"
cd "$build" || exit 2     # some tests find the source files from the build folder
SDL_AUDIODRIVER=dummy SDL_VIDEODRIVER=dummy ./mc2_tests --no-breaks --no-colors --test-case-exclude="$exclude" > "$log" 2>&1
rc=$?
[ "$rc" = 0 ] && grep -aqE 'ERROR: AddressSanitizer|WARNING: ThreadSanitizer' "$log" && rc=66   # the address checker goes on after a finding
totals=$(grep -aE '^\[doctest\] (test cases|assertions|Status)' "$log") || { totals="stopped before the end"; tail -n 60 "$log"; }
if [ "$rc" != 0 ]; then
  echo "::group::failed checks"; grep -aE -A 12 'ERROR: |WARNING: ThreadSanitizer' "$log" | head -n 600; echo "::endgroup::"
fi
say "### Unit tests: exit code $rc"; say '```'; say "$totals"
say "$(grep -aE '^TEST CASE: |^SUMMARY: ' "$log" | sort | uniq -c | head -n 60)"; say '```'
[ -z "$left" ] && exit "$rc"; exit 1
