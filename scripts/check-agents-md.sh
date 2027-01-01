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


# Page rules (release cut and D1 check only, never lanes or merges), over the pages a newcomer is sent to
# (or the pages named as arguments):
#   1. a repository path named on the page exists (git ls-files); allowed misses: scripts/doc-paths-allow.txt
#   2. no drive path, no user folder, no name of our private folders
#   3. a page with "doc-status: current" names no glXxx( call and no .frag/.vert file without .slang
allow=scripts/doc-paths-allow.txt
[ -f "$allow" ] || fail "$allow missing"
pages="${*:-AGENTS.md README.md docs/SOURCE-MAP.md $(ls docs/*.md docs/howto/*.md docs/modding/*.md Gates/README.md tools/*/README.md 2>/dev/null)}"
pages=$(echo $pages | tr ' ' '\n' | sort -u)
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
printf '%s\n' "$ls" > "$tmp/ls"
# one awk pass over allow list, tracked files, then all pages
bad=$(echo "$pages" | xargs awk '
    function norm(p,   n, a, i, k, o, r) {
        n = split(p, a, "/"); k = 0
        for (i = 1; i <= n; i++) {
            if (a[i] == "" || a[i] == ".") continue
            if (a[i] == "..") { if (k == 0) return "!"; k-- } else o[++k] = a[i] }
        r = ""; for (i = 1; i <= k; i++) r = r (i > 1 ? "/" : "") o[i]
        return r }
    BEGIN { bs =sprintf("%c", 92); drv = "(^|[^A-Za-z0-9])[A-Za-z]:(/|" bs bs ")"; usr = "[Cc]:(/|" bs bs ")Users" }
    FILENAME == ARGV[1] { if ($0 !~ /^(#|[ \t]*$)/) { if ($0 !~ /^[^ \t]+[ \t]+[^ \t]/) print "allow list: entry without a reason: " $0; else { split($0, w, /[ \t]+/); ok[w[1]] = 1; if (w[1] ~ /:/) ok2[w[1]] = 1 } } next }
    FILENAME == ARGV[2] {
        m = split($0, c, "/")
        for (s = 1; s <= m; s++) { p = ""; for (e = s; e <= m; e++) { p = (e == s ? c[e] : p "/" c[e]); known[p] = 1 } }
        all[++nf] = $0; exact[$0] = 1
        for (s = 1; s < m; s++) { p = (s == 1 ? c[1] : p "/" c[s]); dirs[p] = 1 }
        next }
    FNR == 1 { dir = FILENAME; if (!sub(/[^\/]*$/, "", dir)) dir = ""; sub(/\/$/, "", dir) }
    /doc-status: current/ { st[FILENAME] = 1 }
    {
        line = $0
        for (a in ok2) { while ((i = index(line, a)) > 0) line = substr(line, 1, i - 1) substr(line, i + length(a)) }
        if (line ~ drv || line ~ usr || line ~ "mc2-(ops|orch|maintools|tmp|seed|live|srcdata|opengl|main)|/Users/|/home/[a-z]+/") r2[FILENAME] = 1
        # rule 3: every gl call and every .frag/.vert name is judged alone, not by its neighbours
        rest = $0
        while (match(rest, /gl[A-Z][A-Za-z0-9]*\(/)) { h3[FILENAME] = 1; rest = substr(rest, RSTART + RLENGTH) }
        rest = $0
        while (match(rest, /\.(frag|vert)/)) { rest = substr(rest, RSTART + RLENGTH); if (substr(rest, 1, 6) != ".slang" && substr(rest, 1, 1) !~ /[A-Za-z0-9]/) h3[FILENAME] = 1 }
        # rule 1: link targets (resolved from the page folder) and backticked path-like tokens
        rest = $0
        while (match(rest, /\]\([^)]*\)|`[^`]*`/)) {
            t = substr(rest, RSTART, RLENGTH); rest = substr(rest, RSTART + RLENGTH); link = 0
            if (t ~ /^\]/) { t = substr(t, 3, length(t) - 3); sub(/#.*/, "", t); if (t ~ /^(https?:|mailto:)/ || t == "" || t ~ /^\//) continue; link = 1 }
            else { t = substr(t, 2, length(t) - 2); if (t !~ /^[A-Za-z0-9_.*?-][A-Za-z0-9_.\/*?-]*$/) continue
                if (t !~ /\//) { if (t ~ /\.(cpp|h|hpp|c|py|sh|md|slang|yaml|yml|cmake)$/ && !(t in known) && !(t in ok)) r1[FILENAME] = r1[FILENAME] " " t; continue } }
            if (link && t !~ /[*?]/) {
                r = norm((dir == "" ? "" : dir "/") t)
                if (r == "!" || !(r == "" || (r in exact) || (r in dirs))) { if (!(t in ok)) r1[FILENAME] = r1[FILENAME] " " t }
                continue }
            while (t ~ /^\.\.?\//) sub(/^\.\.?\//, "", t)
            sub(/\/$/, "", t)
            if (t == "" || t ~ /^\// || t ~ /^[0-9.\/-]+$/ || (t in ok)) continue
            if (t ~ /[*?]/) { re = t; gsub(/[][^$+(){}|.]/, bs bs "&", re); gsub(/\*/, "[^/]*", re); gsub(/[?]/, "[^/]", re)
                re = "(^|/)" re "(/|$)"; hit = 0
                for (i = 1; i <= nf; i++) if (all[i] ~ re) { hit = 1; break }
                if (!hit) r1[FILENAME] = r1[FILENAME] " " t
                continue }
            if (!(t in known)) r1[FILENAME] = r1[FILENAME] " " t
        }
    }
    END {
        for (f in r1) print "rule 1: " f " names paths not in git ls-files and not in '"$allow"':" r1[f]
        for (f in r2) print "rule 2: " f " holds a drive path, user folder or private folder name"
        for (f in h3) if (f in st) print "rule 3: " f " (doc-status: current) names a gl call or a .frag/.vert file without .slang"
    }' "$allow" "$tmp/ls")
[ -z "$bad" ] || { echo "[check-agents-md] FAIL (page rules):" >&2; echo "$bad" >&2; exit 1; }

echo "[check-agents-md] OK ($lines lines, all paths tracked, page rules hold on $(echo "$pages" | wc -w) pages)"
