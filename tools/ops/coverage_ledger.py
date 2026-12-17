"""Blob-keyed sweep coverage. Reuses ember_sweeps by path; usage_watch hookup is follow-up."""
import argparse
import collections
import csv
import datetime
import importlib.util
import json
from pathlib import Path, PurePosixPath
import re
import subprocess

FIELDS = 'path blob pass date model job result'.split()
SAVE_RE = re.compile(r'\b(?:File|FitIniFile|PacketFile)\b|\b(?:read|write)(?:Packet|Long|Int|Float|String|Block)\s*\(', re.I)
HEADER = '<!-- coverage '


def helpers(path):
    spec = importlib.util.spec_from_file_location('coverage_sweeps', path)
    module = importlib.util.module_from_spec(spec)
    # Avoid writing bytecode beside the external operational module.
    exec(compile(Path(path).read_text(encoding='utf-8'), str(path), 'exec'), module.__dict__)
    return module


def safe(path):
    p = PurePosixPath(path)
    return (not p.is_absolute() and '..' not in p.parts and ':' not in path
            and '\\' not in path and not path.startswith('reviews/ember/tainted/'))


class Ledger:
    def __init__(self, repo, ops, queue, sweeps):
        self.repo, self.ops, self.queue = Path(repo), Path(ops), Path(queue)
        self.s = sweeps
        self.file = self.ops / 'coverage/ledger.csv'

    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.repo), *args])

    def tree(self, ref='origin/main'):
        out = {}
        for entry in self.git('ls-tree', '-r', '-z', ref).split(b'\0'):
            if not entry:
                continue
            meta, raw = entry.split(b'\t', 1)
            mode, kind, blob = meta.decode().split()
            path = raw.decode('utf-8')
            if kind == 'blob' and mode != '120000' and safe(path):
                out[path] = blob
        return out

    def rows(self):
        if not self.file.exists():
            return []
        with self.file.open(encoding='utf-8', newline='') as f:
            return list(csv.DictReader(f))

    def append(self, rows):
        old = self.rows()
        keys = {tuple(r[k] for k in FIELDS if k != 'date') for r in old}
        fresh = []
        for row in rows:
            key = tuple(row[k] for k in FIELDS if k != 'date')
            if key not in keys:
                keys.add(key)
                fresh.append(row)
        if fresh:
            self.file.parent.mkdir(parents=True, exist_ok=True)
            with self.file.open('a', encoding='utf-8', newline='') as f:
                writer = csv.DictWriter(f, FIELDS)
                if not old:
                    writer.writeheader()
                writer.writerows(fresh)
        return len(fresh)

    def row(self, path, blob, topic, job, result, model='ember'):
        return dict(zip(FIELDS, (path, blob, topic, datetime.datetime.now(datetime.timezone.utc).isoformat(), model, job, result)))

    def seed(self):
        ref = self.git('rev-list', '-1', '--before=2026-12-10T12:00:00-06:00', 'origin/main').decode().strip()
        if not ref:
            raise ValueError('No seed commit before cutoff')
        tree = self.tree(ref)
        rows = []
        seen = set()
        for mf in sorted((self.ops / 'reviews/full').glob('[ctxd]-[0-9][0-9][0-9].txt')):
            for line in mf.read_text(encoding='utf-8').splitlines():
                path = line.split('\t')[0]
                if path in tree and path not in seen:
                    seen.add(path)
                    rows.append(self.row(path, tree[path], 'defect-notools', mf.stem, 'SEEDED', 'haiku' if mf.name[0] == 'c' else 'ember'))
        return self.append(rows)

    def states(self, topic):
        history = collections.defaultdict(set)
        for row in self.rows():
            if row['pass'] == topic and row['result'] != 'EMPTY':
                history[row['path']].add(row['blob'])
        return {p: (b, 'covered' if b in history[p] else 'stale' if history[p] else 'never')
                for p, b in self.tree().items()
                if PurePosixPath(p).suffix.lower() in self.s.EXTS | {'.py', '.sh', '.ps1', '.cmake'} and not self.s.EXCLUDE.search(p)}

    @staticmethod
    def directory(path):
        bits = path.split('/')
        return '/'.join(bits[:2]) if bits[0] == 'GameOS' and len(bits) > 2 else bits[0] if len(bits) > 1 else '.'

    def status(self, topic):
        groups = collections.defaultdict(collections.Counter)
        for path, (_, state) in self.states(topic).items():
            groups[self.directory(path)][state] += 1
        for directory, counts in sorted(groups.items()):
            print(directory, 'files=' + str(sum(counts.values())), dict(counts))
        total = sum(groups.values(), collections.Counter())
        print('COVERAGE', topic, 'files=' + str(sum(total.values())), dict(total))

    def records(self):
        records = {}
        for directory in (self.queue, self.queue.parent / 'running', self.queue.parent / 'done', self.queue.parent / 'failed'):
            for path in sorted(directory.glob('3-cov-*.md')):
                first = path.read_text(encoding='utf-8').split('\n', 1)[0]
                if first.startswith(HEADER) and first.endswith(' -->'):
                    records[path.stem] = json.loads(first[len(HEADER):-4])
        return records

    def feed(self, topic, maximum, dry=False):
        states = self.states(topic)
        records = self.records()
        pending = {item for r in records.values() if r['pass'] == topic for item in r['files']}
        gaps = collections.Counter(self.directory(p) for p, (_, st) in states.items() if st != 'covered')
        paths = sorted((p for p, (b, st) in states.items() if st != 'covered' and p + '@' + b not in pending),
                       key=lambda p: (states[p][1] != 'never', -gaps[self.directory(p)], self.directory(p), p))
        filters = {'lp64-traps': self.s.LP64_RE, 'thread-shared-state': self.s.THREAD_RE,
                   'error-handling': self.s.ERR_RE, 'save-load': SAVE_RE}
        if topic not in {'defect-notools', 'shader-ub', *filters}:
            raise ValueError('Unknown pass: ' + topic)
        source, na = {}, []
        for p in paths:
            text = self.git('show', 'origin/main:' + p).decode('utf-8', 'replace')
            match = (p.endswith('.slang') if topic == 'shader-ub' else filters[topic].search(text) if topic in filters else True)
            if match:
                source[p] = text
            else:
                na.append(self.row(p, states[p][0], topic, '', 'n/a'))
        ordered = []
        for p in source:
            if p not in ordered:
                ordered.append(p)
            if p.endswith('.cpp'):
                for ext in ('.h', '.hpp'):
                    header = p[:-4] + ext
                    if header in source and header not in ordered:
                        ordered.append(header)
        # Adapt the existing packer, keeping every character (bulk_shards truncates lines).
        self.s.TOPICS['_coverage'] = dict(dirs=[''], exts=set(), filt=None)
        self.s.list_files = lambda *args: [(p, len(source[p])) for p in ordered]
        tree = self.tree()
        def read(*args, raw=False):
            if args[0] == 'show':
                p = args[1].split(':', 1)[1]
                data = self.git('show', 'origin/main:' + p) if p in tree else b''
            else:
                data = '\n'.join(tree).encode()
            return data if raw else data.decode('utf-8', 'replace')
        self.s.git = read
        self.s._hdr_cache.clear()
        self.s.SHARD_BYTES = 15000  # Existing packer counts characters; reserve four UTF-8 bytes each.
        shards = self.s.shards_for('origin/main', '_coverage')
        if any(sum(len(t.encode('utf-8')) for _, _, _, t in parts) > 60000
               for _, _, parts in shards):
            raise ValueError('A source line exceeds the 60 KB shard cap; no jobs queued')
        # All chunks of a file must be reserved together, even when --max cuts a batch.
        selected = shards[:maximum]
        while selected and any(p in {x[0] for _, _, parts in shards[len(selected):] for x in parts}
                               for p in {x[0] for _, _, parts in selected for x in parts}):
            selected.pop()
        next_id = max([int(n.rsplit('-', 1)[1]) for n in records] + [-1]) + 1
        jobs = [f'3-cov-{topic}-{next_id+i:04d}' for i in range(len(selected))]
        required = collections.defaultdict(list)
        for job, (_, _, parts) in zip(jobs, selected):
            for p in dict.fromkeys(x[0] for x in parts):
                required[p].append(job)
        total = 0
        for job, (_, _, parts) in zip(jobs, selected):
            meta = {'pass': topic, 'files': [p + '@' + states[p][0] for p in dict.fromkeys(x[0] for x in parts)],
                    'required': {p: required[p] for p in dict.fromkeys(x[0] for x in parts)}}
            prompt = self.s.BULK_PROMPT.replace('C++20', 'C++23').format(
                ref=self.git('rev-parse', 'origin/main').decode().strip(), shard=job,
                files=', '.join(f'{p}:{a}-{b}' for p, a, b, _ in parts),
                body='\n\n'.join(f'===== FILE {p} (lines {a}-{b}) =====\n{t}' for p, a, b, t in parts),
                ctx=self.s.context_pack('origin/main', parts))
            prompt += '\nREVIEW PASS: ' + topic + '\n'
            payload = HEADER + json.dumps(meta, sort_keys=True) + ' -->\n' + prompt
            total += len(payload.encode())
            if not dry:
                self.queue.mkdir(parents=True, exist_ok=True)
                with (self.queue / (job + '.md')).open('x', encoding='utf-8') as f:
                    f.write(payload)
        if not dry:
            self.append(na)
        print(f'shards={len(selected)} bytes={total} dry={dry}')
        return len(selected)

    def collect(self):
        records = self.records()
        answers = {}
        for job in records:
            output = self.ops / 'reviews/ember' / (job + '.md')
            if output.exists():
                answer = output.read_text(encoding='utf-8').strip()
                if answer.startswith(HEADER):
                    answer = answer.partition('\n')[2].strip()
                answers[job] = answer
        rows = []
        for job, meta in records.items():
            if job not in answers:
                continue
            for item in meta['files']:
                p, blob = item.rsplit('@', 1)
                required = meta['required'][p]
                if not all(j in answers for j in required):
                    continue
                text = '\n'.join(answers[j] for j in required)
                result = 'EMPTY' if any(not answers[j] for j in required) else f'DEFECT={len(re.findall(r"TAG:\s*DEFECT\b", text))} QUESTION={len(re.findall(r"TAG:\s*QUESTION\b", text))}'
                rows.append(self.row(p, blob, meta['pass'], ','.join(required), result))
        return self.append(rows)


def main():
    ap = argparse.ArgumentParser(__doc__)
    ap.add_argument('command', choices=['seed', 'status', 'feed', 'collect'])
    ap.add_argument('--pass', dest='topic', default='defect-notools')
    ap.add_argument('--max', type=int, default=300)
    ap.add_argument('--dry', action='store_true')
    a = ap.parse_args()
    ledger = Ledger(Path(__file__).resolve().parents[2], 'A:/Games/mc2-ops', 'F:/mc2-tmp/ember/queue', helpers('A:/Games/mc2-ops/ember_sweeps.py'))
    if a.command == 'feed':
        if a.max < 0:
            ap.error('--max must be nonnegative')
        ledger.feed(a.topic, a.max, a.dry)
    elif a.command == 'status':
        ledger.status(a.topic)
    else:
        print(getattr(ledger, a.command)())


if __name__ == '__main__':
    main()
