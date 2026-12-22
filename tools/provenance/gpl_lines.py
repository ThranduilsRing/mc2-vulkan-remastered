#!/usr/bin/env python3
"""Count tracked text lines attributed to the pinned alariq fork by Git blame.

A line without a single letter or digit (blank, a lone bracket, a bare comment mark) has no content and is not counted (owner 2026-12-22). Every
other line counts, #else, #endif and #include among them."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
from functools import cache, partial
from pathlib import Path
import re
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'scripts'))
import console_child


FORK = '96968d583b50c260f953226e94310ada78d4c550'
MICROSOFT = '305ad8746bf8edeecda7d2a47c24fb0cba19a2d2'
# An exact re-add after deletion breaks ordinary Git blame ancestry.
RESTORE = b'cd228e62e5c88b92cda2b88d13d0b2c9a0787eb6'
BEFORE_DELETE = '63bb083242a42fc39c1efeee23f93d779a77fd24'
CONTENT = re.compile(rb'[0-9A-Za-z\x80-\xff]')
BLAME_RANGE = re.compile(rb'^([0-9a-f]{40}) (\d+) (\d+) (\d+)\n'
                         rb'.*?^filename ([^\n]+)$', re.MULTILINE | re.DOTALL)


def git(*args, allow_no_matches=False):
    result = console_child.run_console(subprocess.run, ['git', *args], stdout=subprocess.PIPE, check=False)
    if result.returncode and not (allow_no_matches and result.returncode == 1):
        result.check_returncode()
    return result.stdout


@cache
def restored_blame(path):
    old_blob, restored_blob = git('rev-parse', f'{BEFORE_DELETE}:{path}',
                                  f'{RESTORE.decode("ascii")}:{path}').split()
    if old_blob != restored_blob:
        raise ValueError(f'restored blob differs from its pre-deletion source: {path}')
    return blame_ranges(BEFORE_DELETE, path)


def blame_ranges(tip, path):
    blame = git('-c', 'blame.ignoreRevsFile=', 'blame', '--incremental',
                '-M', '-C', tip, '--', path)
    return [(commit, int(start), int(length), name, int(final))
            for commit, start, final, length, name in BLAME_RANGE.findall(blame)]


def count_file(tip, upstream, path):
    attributed = []   # (first line, line after the last) in `tip`
    for commit, start, length, name, final in blame_ranges(tip, path):
        if commit in upstream:
            attributed.append((final, final + length))
        elif commit == RESTORE:
            for old_commit, old_start, old_length, _, old_final in restored_blame(name.decode('ascii')):
                if old_commit in upstream:
                    first, end = max(start, old_final), min(start + length, old_final + old_length)
                    if first < end:
                        attributed.append((final + first - start, final + end - start))
    if not attributed:
        return 0
    lines = git('show', f'{tip}:{path}').split(b'\n')
    if max(end for _, end in attributed) - 1 > len(lines):
        raise ValueError(f'blame names a line past the end of {path}')
    return sum(1 for first, end in attributed for line in lines[first - 1:end - 1] if CONTENT.search(line))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true',
                        help='exit 1 if any upstream lines remain')
    args = parser.parse_args(argv)
    tip = git('rev-parse', 'HEAD').strip().decode('ascii')
    git('merge-base', '--is-ancestor', FORK, tip)
    upstream = set(git('rev-list', f'{MICROSOFT}..{FORK}').split())
    # Search the pinned tree, so working-copy edits and untracked files have no effect.
    prefix = tip.encode('ascii') + b':'
    matches = git('grep', '-I', '-l', '-z', '-e', '^', tip, '--',
                  allow_no_matches=True)
    paths = [entry.removeprefix(prefix).decode('utf-8', 'surrogateescape')
             for entry in matches.split(b'\0') if entry]
    writer = csv.writer(sys.stdout, lineterminator='\n')
    writer.writerow(('file', 'alariq_lines'))
    total = 0
    with ThreadPoolExecutor(max_workers=8) as pool:
        counts = pool.map(partial(count_file, tip, upstream), paths)
        for path, count in zip(paths, counts):
            if count:
                writer.writerow((path, count))
                total += count
    writer.writerow(('TOTAL', total))
    return int(args.check and total != 0)


if __name__ == '__main__':
    sys.exit(main())
