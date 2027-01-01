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
for f in AGENTS.md docs/SOURCE-MAP.md; do
    [ -f "$f" ] || fail "$f missing"
    if grep -qE '[A-Z]:/' "$f"; then fail "$f holds a drive path"; fi
    case "$f" in docs/*) d=docs/ ;; *) d= ;; esac
    # every backticked token or link target that looks like a repo path must be tracked
    paths=$({ grep -o '`[^`]*`' "$f" | tr -d '`'
              grep -o '](\([^)]*\))' "$f" | sed 's/^](//; s/)$//'; } |
            grep -E '^[A-Za-z0-9_./#-]+$' | grep -E '/|\.(md|py|sh|txt|json|yaml|cpp|h|slang|bat)($|#)' |
            sed 's/#.*//' | sort -u || true)
    for p in $paths; do
        case "$p" in http*|/*) continue ;; esac
        p=${p#../}
        ok=
        for c in "$p" "$d$p"; do
            c=${c%/}
            if echo "$ls" | grep -qxF -- "$c" || echo "$ls" | grep -qF -- "$c/" || echo "$ls" | grep -q -- "/$c$"; then ok=1; break; fi
        done
        [ -n "$ok" ] || fail "$f names a path not in git ls-files: $p"
    done
done

lines=$(grep -c "" AGENTS.md)
[ "$lines" -le 120 ] || fail "AGENTS.md is $lines lines (>120): adapt, don't clone CLAUDE.md"

echo "[check-agents-md] OK ($lines lines, all paths tracked)"
