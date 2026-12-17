#!/usr/bin/env python3
"""Behaviour-equivalence check for regenerated resource tables (INFRA-06.2, gpl-rewrite-2b dc2969f098).

A table rewrite is equivalent when every ID name keeps its value and every string record keeps its text.
All tables of one side are pooled: a name that moved from one table file to another (resource.h -> strings.res.h)
is MOVED, not dropped, and string literals are compared as bytes after C escape decoding ("\\n" == "\\012",
raw byte 0x92 == "\\x92").
Names only in the base must be unreferenced by any source file at the tip (outside the table files and 3rdparty/).

    py -3 -B tools/provenance/res_table_diff.py <base> <tip> [--pair BASE_PATH:TIP_PATH ...]

Parses `#define NAME <int>`, enum `NAME = <int>,` and `{ NAME, "text" },` records from `git show REF:PATH`.
Rows (TSV): CHANGED, DROPPED-USED, DROPPED, MOVED, ADDED. Exit 1 on CHANGED or DROPPED-USED.
"""

import argparse
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'scripts'))
import console_child

DEFAULT_PAIRS = ('res/resource.h:res/resource.h', 'res/strings.res.h:res/strings.res.h',
                 'res/res_conv/strings.res.h:res/res_conv/strings.res.h',
                 'res/res_conv/strings.res.cpp:res/res_conv/strings.res.cpp')
DEFINE = re.compile(r'^\s*#\s*define\s+([A-Za-z_]\w*)\s+(-?(?:0x[0-9A-Fa-f]+|\d+))\b', re.MULTILINE)
ENUM = re.compile(r'^\s*([A-Za-z_]\w*)\s*=\s*(-?(?:0x[0-9A-Fa-f]+|\d+))\s*,?', re.MULTILINE)
RECORD = re.compile(r'\{\s*([A-Za-z_]\w*)\s*,\s*("(?:[^"\\]|\\.)*")\s*\}')
IDENT = re.compile(r'[A-Za-z_]\w*')
SOURCE_EXT = ('.cpp', '.h', '.hpp', '.c', '.cc', '.inl', '.rc', '.abl', '.slang', '.glsl')


def git(*args, ok=(0,), encoding='utf-8'):
    result = console_child.run_console(subprocess.run, ['git', *args], stdout=subprocess.PIPE, check=False)
    if result.returncode not in ok:
        result.check_returncode()
    return result.stdout.decode(encoding, 'surrogateescape')


ESCAPES = {'n': '\n', 't': '\t', 'r': '\r', 'a': '\a', 'b': '\b', 'f': '\f', 'v': '\v', '\\': '\\', '"': '"', "'": "'", '?': '?'}
ESCAPE = re.compile(r'\\(x[0-9A-Fa-f]+|[0-7]{1,3}|.)', re.DOTALL)


def c_text(literal):
    """The characters a C string literal ("..." with escapes) spells."""
    def one(match):
        code = match.group(1)
        if code[0] == 'x':
            return chr(int(code[1:], 16))
        if code[0] in '01234567':
            return chr(int(code, 8))
        return ESCAPES.get(code, code)
    return ESCAPE.sub(one, literal[1:-1])


def table(ref, path):
    """{(kind, name): value} for one file at ref ({} when the file is absent there). kind 'id' = int, 'text' = decoded string."""
    try:
        text = git('show', f'{ref}:{path}', encoding='latin-1')   # one char per byte: a raw 0x92 byte equals the escape \x92
    except subprocess.CalledProcessError:
        return {}
    found = {('id', name): int(value, 0) for name, value in DEFINE.findall(text)}
    found.update({('id', name): int(value, 0) for name, value in ENUM.findall(text)})
    found.update({('text', name): c_text(literal) for name, literal in RECORD.findall(text)})
    return found


def pooled(ref, paths):
    """{(kind, name): {value: [paths]}} over every table file of one side."""
    pool = {}
    for path in paths:
        for key, value in table(ref, path).items():
            pool.setdefault(key, {}).setdefault(value, []).append(path)
    return pool


def users_at(tip, names, table_paths):
    """{name: [paths]} for the names a source file at the tip still spells as an identifier (outside the table files and 3rdparty/).
    One `git cat-file --batch` pass: a `git grep -w -F -f` with thousands of names takes minutes on Windows."""
    if not names:
        return {}
    blobs = []
    for line in git('ls-tree', '-r', tip).splitlines():
        meta, path = line.split('\t', 1)
        if meta.split()[1] == 'blob' and path.endswith(SOURCE_EXT) and not path.startswith('3rdparty/') and path not in table_paths:
            blobs.append((meta.split()[2], path))
    proc = console_child.run_console(subprocess.run, ['git', 'cat-file', '--batch'], input=''.join(f'{oid}\n' for oid, _ in blobs).encode(),
                                     stdout=subprocess.PIPE, check=True)
    data, at, users = proc.stdout, 0, {}
    for _, path in blobs:
        header_end = data.index(b'\n', at)
        size = int(data[at:header_end].split()[2])
        body = data[header_end + 1:header_end + 1 + size]
        at = header_end + 1 + size + 1
        for name in set(IDENT.findall(body.decode('utf-8', 'surrogateescape'))) & names:
            users.setdefault(name, []).append(path)
    return users


def compare(base, tip, pairs):
    """[(kind, name, base_value, tip_value_or_where)] for every difference; kind CHANGED, DROPPED-USED, DROPPED, MOVED, ADDED.
    One row per (id|text, name): the base side pools the pairs' base paths, the tip side their tip paths."""
    base_paths = list(dict.fromkeys(p.split(':', 1)[0] for p in pairs))
    tip_paths = list(dict.fromkeys(p.split(':', 1)[1] for p in pairs))
    old, new = pooled(base, base_paths), pooled(tip, tip_paths)
    rows, dropped = [], set()
    for key in sorted(old.keys() | new.keys()):
        kind, name = key
        label = name if kind == 'id' else f'{name} (text)'
        if key in old and key in new:
            if set(old[key]) != set(new[key]):
                rows.append(('CHANGED', label, ' | '.join(map(repr, old[key])), ' | '.join(map(repr, new[key]))))
            elif {f for fs in old[key].values() for f in fs} != {f for fs in new[key].values() for f in fs}:
                rows.append(('MOVED', label, ' '.join(sorted({f for fs in old[key].values() for f in fs})),
                             ' '.join(sorted({f for fs in new[key].values() for f in fs}))))
        elif key in old:
            rows.append(('DROPPED', label, ' | '.join(map(repr, old[key])), ''))
            dropped.add(name)
        else:
            rows.append(('ADDED', label, '', ' | '.join(map(repr, new[key]))))
    users = users_at(tip, dropped, set(tip_paths))
    return [('DROPPED-USED', label, value, ' '.join(users[label.split()[0]][:5])) if kind == 'DROPPED' and label.split()[0] in users
            else (kind, label, value, extra) for kind, label, value, extra in rows]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('base')
    parser.add_argument('tip')
    parser.add_argument('--pair', action='append', help='BASE_PATH:TIP_PATH (default: the four res/ tables)')
    args = parser.parse_args(argv)
    rows = compare(args.base, args.tip, args.pair or DEFAULT_PAIRS)
    for row in rows:
        print('\t'.join(str(cell) for cell in row))
    kinds = {k: sum(1 for r in rows if r[0] == k) for k in ('CHANGED', 'DROPPED-USED', 'DROPPED', 'MOVED', 'ADDED')}
    print('res_table_diff: ' + ', '.join(f'{k} {n}' for k, n in kinds.items()), file=sys.stderr)
    return int(bool(kinds['CHANGED'] or kinds['DROPPED-USED']))


if __name__ == '__main__':
    sys.exit(main())
