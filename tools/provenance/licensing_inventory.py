#!/usr/bin/env python3
"""Generate docs/LICENSING-REVIEW.md: every alariq (GPL) candidate path at HEAD and its fate (INFRA-06.1).

Owner rule: GPL removal = REWRITE ONLY (no relicensing contact). This script changes nothing but the note.
Re-run it after every rewrite merge; the note is a generated file, never hand-edited.

    py -3 -B tools/provenance/licensing_inventory.py [--checker-csv FILE] [--branch NAME=REF ...] [--out FILE]

Inputs, all read from git at HEAD (working-copy edits have no effect):
  checker   tools/provenance/gpl_lines.py (blame -M -C vs the pinned fork range): lines with a letter or digit per file
  fork      paths touched in MICROSOFT..FORK (present at HEAD or gone)
  boundary  paths whose MICROSOFT-commit text already carries port markers (the root import is not clean)
  mentions  `git grep -i` for alariq and GPL/LGPL licence wording
  branches  pending rewrite branches (`git diff --name-status HEAD...REF`, last commit per path)
"""

import argparse
import contextlib
import csv
import importlib.util
import io
from pathlib import Path
import re
import sys

_SPEC = importlib.util.spec_from_file_location('gpl_lines', Path(__file__).resolve().with_name('gpl_lines.py'))
gpl_lines = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(gpl_lines)

PORT_MARKERS = r'LINUX_BUILD|<libgen\.h>|<unistd\.h>|<SDL|<GL/|<sys/|PLATFORM_|<pthread'
ALARIQ_WORD = r'alariq'
LICENCE_WORDS = r'GNU (Lesser |Affero )?General Public|\bL?GPL(v?[23](\.0)?)?\b'
LICENCE_TEXT = re.compile(r'(^|/)(license\.txt|GPL-[23]\.0\.txt|LGPL-[0-9.]+\.txt)$', re.IGNORECASE)
FATE_ORDER = ('REWRITE', 'UNRESOLVED', 'NOTICE', 'LICENSE-TEXT', 'KEEP', 'CLEAN', 'REMOVED')


def git(*args):
    return gpl_lines.git(*args, allow_no_matches=True).decode('utf-8', 'surrogateescape')


def checker_counts(csv_path=None):
    if csv_path:
        text = Path(csv_path).read_text(encoding='utf-8')
    else:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            gpl_lines.main([])
        text = out.getvalue()
    rows = {r[0]: int(r[1]) for r in csv.reader(io.StringIO(text)) if r and r[0] not in ('file', 'TOTAL')}
    total = next((int(r[1]) for r in csv.reader(io.StringIO(text)) if r and r[0] == 'TOTAL'), sum(rows.values()))
    return rows, total


def grep_hits(ref, pattern, icase=True):
    """{path: (line, text)} first hit per path of an extended regex at ref."""
    out = git('grep', '-n', '-I', *(['-i'] if icase else []), '-E', '-e', pattern, ref, '--')
    hits = {}
    for line in out.splitlines():
        _, path, number, text = line.split(':', 3)
        hits.setdefault(path, (int(number), text.strip()[:90]))
    return hits


def branch_status(head, ref):
    status = {}
    for line in git('diff', '--name-status', '--no-renames', f'{head}...{ref}').splitlines():
        letter, path = line.split('\t', 1)
        last = git('log', '-1', '--format=%h', f'{head}..{ref}', '--', path).strip()   # branch-side commits only
        status[path] = f'PENDING {letter[0]} {last}'
    return status


def classify(head, checker, branches):
    present = set(git('ls-tree', '-r', '--name-only', head).splitlines())
    fork = set(git('log', '--format=', '--name-only', f'{gpl_lines.MICROSOFT}..{gpl_lines.FORK}').split('\n')) - {''}
    boundary = {p: hit for p, hit in grep_hits(gpl_lines.MICROSOFT, PORT_MARKERS, icase=False).items() if p in present}
    alariq = grep_hits(head, ALARIQ_WORD)
    words = {**grep_hits(head, LICENCE_WORDS), **alariq}   # an alariq hit is the evidence that matters
    rows = {}

    def row(path):
        return rows.setdefault(path, {'classes': [], 'lines': checker.get(path, 0), 'evidence': ''})

    for path, count in checker.items():
        row(path)['classes'].append('CHECKER')
        row(path)['evidence'] = f'checker {count} lines'
    for path in fork:
        r = row(path)
        r['classes'].append('FORK-TOUCHED' if path in present else 'FORK-TOUCHED-GONE')
        r['evidence'] = r['evidence'] or ('touched in fork range; no fork line left' if path in present
                                          else 'touched in fork range; absent at HEAD (deleted, or moved: '
                                               'a moved file is counted under its new path)')
    for path, (number, text) in boundary.items():
        r = row(path)
        r['classes'].append('INIT-BOUNDARY')
        if 'CHECKER' not in r['classes']:   # the marker is the evidence that keeps it UNRESOLVED
            r['evidence'] = f'root import L{number}: {text}'.replace('|', '\\|')
    for path, (number, text) in words.items():
        r = row(path)
        if path.startswith('3rdparty/'):
            r['classes'].append('THIRD-PARTY')
        elif path in alariq:
            r['classes'].append('ALARIQ-MENTION')
        else:
            r['classes'].append('LICENCE-MENTION')
        r['evidence'] = r['evidence'] or f'L{number}: {text}'.replace('|', '\\|')
    for name, status in branches.items():
        for path in status:
            if path not in rows and path not in present:
                row(path)['classes'].append('BRANCH-ONLY')

    for path, r in rows.items():
        c = r['classes']
        if LICENCE_TEXT.search(path):
            r['fate'] = 'LICENSE-TEXT'
        elif 'CHECKER' in c:
            r['fate'] = 'REWRITE'
        elif 'INIT-BOUNDARY' in c:
            r['fate'] = 'UNRESOLVED'
        elif 'ALARIQ-MENTION' in c:
            r['fate'] = 'NOTICE'       # credits stay (owner 11-15); licence statements are revisited after the rewrite
        elif path not in present:
            r['fate'] = 'REMOVED'
        elif 'FORK-TOUCHED' in c:
            r['fate'] = 'CLEAN'
        else:
            r['fate'] = 'KEEP'
        r['main'] = 'present' if path in present else 'absent'
        r['branches'] = [branches[name].get(path, '-') for name in branches]
    return rows


def render(head, rows, total, branch_refs):
    fates = {f: sum(1 for r in rows.values() if r['fate'] == f) for f in FATE_ORDER}
    classes = {}
    for r in rows.values():
        for c in r['classes']:
            classes[c] = classes.get(c, 0) + 1
    checker_files = sum(1 for r in rows.values() if 'CHECKER' in r['classes'])
    out = [
        '# Licensing review: alariq (GPL) file inventory (INFRA-06.1)', '',
        'Generated by `tools/provenance/licensing_inventory.py`; do not hand-edit. Owner rule: GPL removal = '
        'REWRITE ONLY; no contact with alariq about relicensing. Every rewrite, notice edit and relicensing '
        'step is INFRA-06.2 (or later) work.', '',
        '## Pins', '',
        f'- HEAD: `{head}`.',
        f'- Checker (`tools/provenance/gpl_lines.py`): FORK `{gpl_lines.FORK}` (last alariq commit), MICROSOFT '
        f'`{gpl_lines.MICROSOFT}` (root import).',
    ]
    out += [f'- Pending branch {name}: `{ref}` (not merged; read with git show only).' for name, ref in branch_refs.items()]
    out += ['', '## Totals', '',
            f'- Checker: {checker_files} files, {total} attributed lines. `gpl_lines.py --check` exits '
            f'{int(total != 0)}.',
            f'- Candidate paths: {len(rows)}. Classes (a path can carry several): '
            + ', '.join(f'{c} {n}' for c, n in sorted(classes.items())) + '.',
            '- Fates: ' + ', '.join(f'{f} {n}' for f, n in fates.items() if n) + '.', '',
            '## Fates', '',
            '- REWRITE: the checker still attributes lines to the fork; rewrite them (never copy; '
            'the INFRA-06.2 clean-room tripwire checks each rewrite).',
            '- UNRESOLVED: the root import already carries port markers (it is the fork author\'s commit), so lines '
            'blamed to it are not proven Microsoft text: diff against the Microsoft shared-source release, or rewrite.',
            '- NOTICE: names alariq (credits stay; licence wording is revisited once REWRITE reaches 0).',
            '- LICENSE-TEXT: a licence text file. KEEP: third-party or non-licence wording. '
            'CLEAN: the fork touched it and no fork line is left. REMOVED: absent at HEAD.', '',
            '## Inventory', '',
            '| path | classes | lines | HEAD | ' + ' | '.join(branch_refs) + ' | fate | evidence |',
            '|---|---|---|---|' + '---|' * len(branch_refs) + '---|---|']
    for path in sorted(rows):
        r = rows[path]
        out.append(f'| {path} | {" ".join(r["classes"])} | {r["lines"] or "-"} | {r["main"]} | '
                   + ' | '.join(r['branches']) + (' | ' if branch_refs else '') + f'{r["fate"]} | {r["evidence"]} |')
    return '\n'.join(out) + '\n'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--checker-csv', help='reuse a gpl_lines.py CSV taken at this same HEAD')
    parser.add_argument('--branch', action='append', default=[], metavar='NAME=REF')
    parser.add_argument('--out', help='write here (default stdout)')
    args = parser.parse_args(argv)
    head = git('rev-parse', 'HEAD').strip()
    branch_refs = {name: git('rev-parse', ref).strip() for name, ref in (b.split('=', 1) for b in args.branch)}
    branches = {name: branch_status(head, ref) for name, ref in branch_refs.items()}
    checker, total = checker_counts(args.checker_csv)
    text = render(head, classify(head, checker, branches), total, branch_refs)
    if args.out:
        Path(args.out).write_text(text, encoding='utf-8', newline='\n')
    else:
        sys.stdout.write(text)
    return 0


if __name__ == '__main__':
    sys.exit(main())
