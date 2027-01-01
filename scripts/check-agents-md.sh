#!/bin/sh
# check-agents-md.sh — AGENTS.md (non-Claude agent adapter) freshness gate.
#
# AGENTS.md is a thin adapter over CLAUDE.md, not a clone. This gate catches the
# drift modes that actually bite:
#   1. AGENTS.md missing where CLAUDE.md exists (Codex gets nothing).
#   2. AGENTS.md stops pointing at CLAUDE.md.
#   3. A path in AGENTS.md or docs/SOURCE-MAP.md (backticks or link) is not in
#      git ls-files, or either page holds a drive path.
#   4. File bloat (>120 lines = someone started cloning instead of adapting).
set -e
cd "$(dirname "$0")/.."

fail() { echo "[check-agents-md] FAIL: $1" >&2; exit 1; }

[ -f AGENTS.md ] || fail "AGENTS.md missing beside CLAUDE.md"
grep -q "CLAUDE.md" AGENTS.md || fail "AGENTS.md no longer points at CLAUDE.md"

ls=$(git ls-files)
# backticked texts that look like a path and are none: commands, calls, system headers. A new one is added here by hand.
not_paths='<windows.h>
Fatal(...)
STOP(...)
bash scripts/ci_linux.sh
mc2.exe >stderr.log 2>&1'
for f in AGENTS.md docs/SOURCE-MAP.md; do
    [ -f "$f" ] || fail "$f missing"
    if grep -qE '[A-Z]:/' "$f"; then fail "$f holds a drive path"; fi
    # every link target (whatever it looks like) and every backticked path-like token must be tracked:
    # (only the exact texts in not_paths are left out)
    # whole path components only, a folder matches as a prefix, * is a glob, ../ and ./ are dropped
    { grep -o '](\([^)]*\))' "$f" | sed 's/^](//; s/)$//; s/#.*//' | grep -vE '^(https?:|mailto:|$)' || true
      grep -o '`[^`]*`' "$f" | tr -d '`' | grep -E '[/.*?]' |
          grep -vxF "$not_paths" || true; } | sort -u > "$f.paths.tmp"
    missing=$(echo "$ls" | awk -v pf="$f.paths.tmp" '
        { files[NR] = $0 }
        END {
            while ((getline p < pf) > 0) {
                while (p ~ /^\.\.?\//) sub(/^\.\.?\//, "", p)
                sub(/\/$/, "", p)
                if (p == "" || p ~ /^\//) continue
                re = p; gsub(/[][\\.^$+(){}|]/, "\\\\&", re); gsub(/\*/, "[^/]*", re); gsub(/[?]/, "[^/]", re)
                re = "(^|/)" re "(/|$)"; hit = 0
                for (i = 1; i <= NR; i++) if (files[i] ~ re) { hit = 1; break }
                if (!hit) print p
            }
        }')
    rm -f "$f.paths.tmp"
    [ -z "$missing" ] || fail "$f names paths not in git ls-files: $(echo $missing)"
done

lines=$(grep -c "" AGENTS.md)
[ "$lines" -le 120 ] || fail "AGENTS.md is $lines lines (>120): adapt, don't clone CLAUDE.md"

echo "[check-agents-md] OK ($lines lines, all paths tracked)"
