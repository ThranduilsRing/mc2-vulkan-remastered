#!/usr/bin/env python3
"""Clean-room tripwire for GPL rewrites: list added lines that re-type a removed alariq line.

gpl_lines.py already counts lines that SURVIVE a rewrite verbatim (blame -M -C keeps their fork commit).
It cannot see a fork line that was deleted and typed back with different indentation or spacing: blame
then calls it new. This tool compares the lines a rewrite range ADDS with the lines that were attributed
to the pinned fork at the range's base, ignoring all whitespace, and lists every non-trivial match.

    py -3 -B tools/provenance/rewrite_overlap.py <base> <tip> [--check] [--min-chars N] [-- <path>...]

Output (stdout, CSV): tip_path, tip_line, base_path, base_line, text. Summary on stderr.
--check exits 1 when any non-trivial match remains (a reviewer must justify or rewrite each row).
"""

import argparse
import csv
import importlib.util
from pathlib import Path
import re
import sys

_SPEC = importlib.util.spec_from_file_location('gpl_lines', Path(__file__).resolve().with_name('gpl_lines.py'))
gpl_lines = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(gpl_lines)

# Lines whose text is forced by the language or the API, not authored: never evidence of copying.
# Matched against the whitespace-free text.
TRIVIAL = re.compile(r'^(?:[{}()\[\];,]*|#(?:endif|else|elif|if|ifdef|ifndef|include|pragmaonce).*|#define[A-Z0-9_]+_H(?:PP)?_?'
                     r'|return(?:true|false|0|1|-1|nullptr|NULL)?;|break;|continue;|default:|else\{?|\}else\{?'
                     r'|public:|private:|protected:|do\{|\}while\(0\);|extern"C"\{)$')
HUNK = re.compile(r'^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@')
# gpl_lines.BLAME_RANGE keeps the ORIGIN line number; this keeps the line number in the blamed revision.
BLAME_FINAL = re.compile(rb'^([0-9a-f]{40}) \d+ (\d+) (\d+)$', re.MULTILINE)


def normalize(text):
    return re.sub(r'\s+', '', text)


def is_trivial(norm, min_chars):
    return len(norm) < min_chars or bool(TRIVIAL.match(norm)) or norm.startswith('//')


def git_text(*args):
    return gpl_lines.git(*args, allow_no_matches=True).decode('utf-8', 'surrogateescape')


def changed_paths(base, tip, paths):
    """(old_path_at_base or None, new_path_at_tip or None) for every text change in base..tip."""
    out = git_text('diff', '--name-status', '-M', '-z', base, tip, '--', *paths).split('\0')
    pairs, i = [], 0
    while i < len(out) and out[i]:
        status = out[i]
        if status[0] in 'RC':
            pairs.append((out[i + 1], out[i + 2]))
            i += 3
        else:
            path = out[i + 1]
            pairs.append((None if status[0] == 'A' else path, None if status[0] == 'D' else path))
            i += 2
    return pairs


def fork_lines(base, path, upstream):
    """{normalized text: (path, line)} for the lines of base:path blamed to the fork range."""
    text = git_text('show', f'{base}:{path}').split('\n')   # git's line count: not str.splitlines (\f, \x1c, ...)
    found = {}
    blame = gpl_lines.git('-c', 'blame.ignoreRevsFile=', 'blame', '--incremental', '-M', '-C', base, '--', path)
    for commit, start, length in BLAME_FINAL.findall(blame):
        if commit not in upstream:
            continue
        start, length = int(start), int(length)
        for number in range(start, start + length):
            found.setdefault(normalize(text[number - 1]), (path, number))
    return found


def added_lines(base, tip, old, new):
    """(tip_line, text) for every line base..tip adds to new (rename-aware via old)."""
    spec = [old, new] if old and old != new else [new]
    diff = git_text('diff', '-U0', '--no-color', '--no-ext-diff', '-M', base, tip, '--', *spec)
    lines, number = [], None
    for raw in diff.splitlines():
        match = HUNK.match(raw)
        if match:
            number = int(match.group(1))
        elif number is not None and raw.startswith('+') and not raw.startswith('+++'):
            lines.append((number, raw[1:]))
            number += 1
    return lines


def overlaps(base, tip, paths=(), min_chars=16):
    upstream = set(gpl_lines.git('rev-list', f'{gpl_lines.MICROSOFT}..{gpl_lines.FORK}').split())
    pairs = changed_paths(base, tip, paths)
    pool = {}   # a rewrite may move a fork line to ANOTHER touched file: pool every base side
    for old, _ in pairs:
        if old:
            for norm, origin in fork_lines(base, old, upstream).items():
                pool.setdefault(norm, origin)
    rows = []
    for old, new in pairs:
        if not new:
            continue
        for number, text in added_lines(base, tip, old, new):
            norm = normalize(text)
            if not is_trivial(norm, min_chars) and norm in pool:
                rows.append((new, number, *pool[norm], text.strip()))
    return rows


def counts(base, tip, paths=()):
    """(old, new, alariq lines at base, alariq lines at tip) per touched path: gpl_lines' own blame rule."""
    upstream = set(gpl_lines.git('rev-list', f'{gpl_lines.MICROSOFT}..{gpl_lines.FORK}').split())
    return [(old or '', new or '', gpl_lines.count_file(base, upstream, old) if old else 0,
             gpl_lines.count_file(tip, upstream, new) if new else 0) for old, new in changed_paths(base, tip, paths)]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('base')
    parser.add_argument('tip')
    parser.add_argument('paths', nargs='*')
    parser.add_argument('--check', action='store_true', help='exit 1 if any non-trivial match remains')
    parser.add_argument('--min-chars', type=int, default=16,
                        help='ignore lines shorter than this once whitespace is removed (default 16)')
    parser.add_argument('--counts', action='store_true',
                        help='instead: per touched path, alariq lines at base and at tip (what the range removes)')
    args = parser.parse_args(argv)
    base = gpl_lines.git('rev-parse', args.base).strip().decode('ascii')
    tip = gpl_lines.git('rev-parse', args.tip).strip().decode('ascii')
    if args.counts:
        table = counts(base, tip, args.paths)
        writer = csv.writer(sys.stdout, lineterminator='\n')
        writer.writerow(('base_path', 'tip_path', 'alariq_base', 'alariq_tip'))
        writer.writerows(table)
        writer.writerow(('TOTAL', '', sum(r[2] for r in table), sum(r[3] for r in table)))
        return 0
    rows = overlaps(base, tip, args.paths, args.min_chars)
    writer = csv.writer(sys.stdout, lineterminator='\n')
    writer.writerow(('tip_path', 'tip_line', 'base_path', 'base_line', 'text'))
    writer.writerows(rows)
    print(f'rewrite_overlap: {len(rows)} re-typed fork line(s) in {len({r[0] for r in rows})} file(s) '
          f'[{base[:10]}..{tip[:10]}, min-chars {args.min_chars}]', file=sys.stderr)
    return int(args.check and bool(rows))


if __name__ == '__main__':
    sys.exit(main())
