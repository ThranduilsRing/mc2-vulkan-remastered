#!/bin/sh
# Page rules of scripts/check-agents-md.sh: one row per case = name|expect|page text (\n = newline)
cd "$(dirname "$0")/.."
f=$(mktemp docs/howto/zz-test-XXXXXX.md) || exit 1; trap 'rm -f "$f"' EXIT; fails=0; cur='<!-- doc-status: current | r -->'
while IFS='|' read -r name want text; do
    [ -n "$name" ] || continue
    printf '%b\n' "$text" > "$f"
    if sh scripts/check-agents-md.sh "$f" >/dev/null 2>&1; then got=pass; else got=fail; fi
    [ "$got" = "$want" ] || { echo "FAIL $name: expected $want, got $got"; fails=$((fails + 1)); }
done <<EOF
mc2-ops|fail|see mc2-ops
mc2-opengl|fail|see mc2-opengl
mc2-main|fail|see mc2-main
allowed prefix|pass|install to C:/Games/MC2R
home folder|fail|in /home/player/x
drive private|fail|at D:/private/x
gl beside slang|fail|$cur\nUse glBegin() with foo.slang
frag beside slang|fail|$cur\nold.frag new.frag.slang
vert beside slang|fail|$cur\nold.vert new.vert.slang
valid frag.slang|pass|$cur\nnew.frag.slang
marker after line five|fail|a\nb\nc\nd\ne\n$cur\nold.frag
gl without marker|pass|glClear()
missing bare file|fail|see \`removed_source_1996.cpp\`
wrong-dir link|fail|[B](BUILD-WIN.md)
bad parent link|fail|[x](../../../../README.md)
absent path|fail|see \`docs/nope-missing-1996.md\`
correct link|pass|[B](../BUILD-WIN.md)
EOF
[ "$fails" = 0 ] && echo "test_doc_page_rules: OK"; exit "$fails"
