"""Launch, collect and track Codex lanes through cx.sh, and watch Claude agent heartbeats.

Job states: SUBMITTED, RUNNING, STALL (log silent 20 min), GHOST (no process/log 120 s after launch),
FAILED, REFUSED (provider filter / declined), ASKED (hands a question back), DONE, READY.
"""

import argparse
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import re
import subprocess
import sys

OPS = Path(__file__).resolve().parent
sys.path.insert(0, str(OPS.parents[1] / 'scripts'))
import console_child  # noqa: E402  (windowless console children; scripts/console_child.py)
BASH = 'C:/Program Files/Git/usr/bin/bash.exe'  # drive-path: ok Git for Windows bash install location, read-only
JOBS = Path(os.environ.get(
    'CLAUDE_PLUGIN_DATA', 'C:/Users/user/.claude/plugins/data/codex-openai-codex'
)) / 'state'
JOB_ID = re.compile(r'\btask-[a-z0-9]+-[a-z0-9]+\b')
TERMINAL = {'completed', 'failed', 'cancelled', 'killed'}
# Registry row states. Legacy rows hold 'open' (= SUBMITTED) and lower-case plugin states.
ENDED = {'DONE', 'FAILED', 'REFUSED', 'ASKED', 'READY'}
BAD = {'FAILED', 'REFUSED', 'ASKED', 'GHOST', 'STALL'}
STALL_MIN = 20
GHOST_SEC = 120
STALE_HOURS = 24
HB_STALL_MIN = 20
REFUSED = re.compile(
    r"flagged for possible cybersecurity risk"
    r"|\bcan(?:'t|not) (?:implement|help with|assist|comply)\b"
    r"|\bunable to (?:comply|assist)\b|\bI (?:must |have to )?decline\b|\bdeclined (?:the|this|to)\b", re.I)
ASKED = re.compile(
    r"pending (?:\w+ )?(?:confirmation|decision|approval|direction)"
    r"|await(?:ing)? (?:your |the )?(?:confirmation|decision|direction|answer)"
    r"|(?:please|can you|could you) confirm|\bshould I\b|\bdo you want\b|\bwhich (?:would|do) you\b"
    r"|\blet me know (?:if|whether|which)\b", re.I)
PROOF_PATH = re.compile(
    r"(?<![\w/:.])(?:[A-Za-z]:[\\/]|\./)?(?:[\w.-]+[\\/])+[\w.-]+\.(?:log|txt|json|jsonl|png|csv|etl|md|mp4)\b")
PERF = re.compile(r"\b\d+(?:\.\d+)?\s*(?:ms|\u00b5s|us|fps|FPS)\b")
PERF_CLAIM = re.compile(r"MEASURED|measured|median|\bmean\b|\bp9[59]\b")
QUIET = re.compile(r"quiet[- ]host|timing-results|timing record|timing[- ]queue|mc2_\d+-[0-9a-f]{16,}|run id"
                   r"|\bcontended\b", re.I)   # owner 12-17: a number labelled CONTENDED is an honest warning, not an unverified claim
LAUNCHED = re.compile(r'^(\d\d):(\d\d)\b.*?(?:\bLANE\s+)?\b([a-z][a-z0-9]*(?:-[a-z0-9]+)*-\d+)\s+LAUNCHED\b')


def now():
    return datetime.now(timezone.utc)


def parse_time(text):
    return datetime.fromisoformat(text.replace('Z', '+00:00'))


def append(path, line):
    with path.open('ab') as stream:
        stream.write((line + '\n').encode('utf-8'))
        stream.flush()
        os.fsync(stream.fileno())


def lines(path):
    return path.read_text(encoding='utf-8-sig').splitlines() if path.exists() else []


def run_git(worktree, *args):
    return console_child.run_console(
        subprocess.run, ['git', '-C', worktree, *args], stdin=subprocess.DEVNULL, capture_output=True,
        encoding='utf-8', errors='replace', timeout=30,
        creationflags=getattr(subprocess, 'DETACHED_PROCESS', 0),
    )


def git(worktree, *args):
    result = run_git(worktree, *args)
    return result.stdout.strip() if result.returncode == 0 else ''


def classify_result(content, status='completed'):
    """DONE, REFUSED (provider filter or declined), ASKED (hands a question back) or FAILED."""
    if status != 'completed':
        return 'FAILED'
    text = content.replace('\u2019', "'").strip()
    if 'flagged for possible cybersecurity risk' in text or (
            REFUSED.search(text) and (len(text) < 2000 or REFUSED.search(text[:300]))):
        return 'REFUSED'
    last = text.splitlines()[-1].strip() if text else ''
    if ASKED.search(text[-600:]) or last.endswith('?'):
        return 'ASKED'
    return 'DONE'


def pid_alive(pid):
    if not pid:
        return False
    import ctypes
    handle = ctypes.windll.kernel32.OpenProcess(0x1000, False, int(pid))
    if handle:
        ctypes.windll.kernel32.CloseHandle(handle)
    return bool(handle)


def live_health(state, created, log, pid, at):
    """GHOST: no process or log output 120 s after launch. STALL: log unchanged 20 min."""
    logsize = Path(log).stat().st_size if log and Path(log).exists() else 0
    if (at - created).total_seconds() > GHOST_SEC and not logsize and not pid_alive(pid):
        return 'GHOST'
    if logsize and at.timestamp() - Path(log).stat().st_mtime > STALL_MIN * 60:
        return 'STALL'
    return state


def check_handback(content, tip, worktree, branch, on_branch=None, exists=None):
    """Verify what a DONE result claims. Returns the unverified claims (empty list = CHECKED)."""
    on_branch = on_branch or (lambda t: run_git(
        worktree, 'merge-base', '--is-ancestor', t, f'refs/heads/{branch}').returncode == 0)
    exists = exists or (lambda p: (Path(p) if re.match(r'[A-Za-z]:|/', p) else Path(worktree) / p).exists())
    problems = []
    if not tip:
        problems.append('no tip sha reported')
    elif not on_branch(tip):
        problems.append(f'tip {tip[:9]} not on branch {branch}')
    named = set()
    for line in content.splitlines():
        paths = [p for p in PROOF_PATH.findall(line) if '*' not in p]
        for path in paths:
            if path not in named and not exists(path):
                named.add(path)
                problems.append(f'named path missing: {path}')
        if re.search(r'\bPASS(?:ED)?\b', line) and not re.search(r'NOT RUN|\bnot pass', line, re.I) \
                and not any(exists(p) for p in paths):
            problems.append(f'PASS row without an existing log: {line.strip()[:80]}')
        if PERF.search(line) and PERF_CLAIM.search(line) and not QUIET.search(line):
            problems.append(f'perf number without quiet-host record: {line.strip()[:80]}')
    return problems


def verdict_text(problems):
    return 'CHECKED' if not problems else f'CLAIMS-UNVERIFIED({len(problems)}): ' + '; '.join(problems)


def norm(state):
    state = (state or '').upper()
    return {'OPEN': 'SUBMITTED', 'QUEUED': 'SUBMITTED'}.get(state, state)


def age_text(at, to=None):
    minutes = max(0, int(((to or now()) - at).total_seconds() / 60))
    return f'{minutes // 60}h{minutes % 60:02}m'


class Lanes:
    def __init__(self, ops, jobs=JOBS, bash=BASH):
        self.ops, self.jobs, self.bash = ops, jobs, bash
        self.registry = ops / 'state' / 'lanes.jsonl'
        self.queue = ops / 'W135-queue.txt'
        self.hbdir = ops / 'state' / 'hb'
        self.ackfile = ops / 'state' / 'lanes-ack.json'
        self.rows = {}
        for line in lines(self.registry):
            row = json.loads(line)
            self.rows[row['job']] = row

    def record(self, row):
        append(self.registry, json.dumps(row, ensure_ascii=False))
        self.rows[row['job']] = row

    def cx(self, *args, timeout=30):
        return subprocess.run(
            ['bash', str(self.ops / 'cx.sh'), *args], executable=self.bash,
            stdin=subprocess.DEVNULL, capture_output=True, encoding='utf-8', errors='replace',
            timeout=timeout, creationflags=getattr(subprocess, 'DETACHED_PROCESS', 0),
        )

    def import_queue(self):
        # Active jobs can span days. Include today's finished write jobs for hand-back.
        known = {job for line in lines(self.queue) for job in JOB_ID.findall(line)
                 if job.startswith('task-mx')} - self.rows.keys()
        imported = []
        for path in self.jobs.glob('*/jobs/task-mx*.json'):
            if path.stem not in known:
                continue
            job = json.loads(path.read_text(encoding='utf-8'))
            request = job['request']
            created = datetime.fromisoformat(job['createdAt'])
            if job['status'] in TERMINAL and (
                not job.get('write') or created.astimezone().date() != now().astimezone().date()
            ):
                continue
            assignment = re.search(r'\bbranch=(\S+)', request.get('prompt', '').split('\n', 1)[0])
            branch = assignment[1] if assignment else ''
            name = re.sub(r'[^\w.-]', '-', branch.removeprefix('claude/')) or path.stem
            imported.append(dict(job=path.stem, name=name, worktree=job['workspaceRoot'],
                                 branch=branch, brief=None, source=str(path), at=job['createdAt'],
                                 model=request['model'], effort=request['effort'], state='SUBMITTED'))
        for row in sorted(imported, key=lambda row: row['at']):
            self.record(row)

    def launch(self, name, worktree, brief, model, effort, resume=False):
        branch = git(worktree, 'branch', '--show-current')
        if not branch:
            raise ValueError(f'{worktree}: expected a checked-out branch')
        if any(norm(row['state']) not in ENDED and (
            row['name'] == name or Path(row['worktree']).resolve() == Path(worktree).resolve()
        ) for row in self.rows.values()):
            raise ValueError(f'{name}: a job is already open for this lane or worktree')
        flags = ['--write', '--resume-last'] if resume else ['--write']
        result = self.cx('task', worktree, model, effort, brief, *flags, timeout=None)
        job = JOB_ID.search(result.stdout)
        # cx can acknowledge a launch before a subsequent budget watcher failure.
        if job:
            self.record(dict(job=job[0], name=name, worktree=worktree, branch=branch,
                             brief=brief, at=now().isoformat(), model=model, effort=effort,
                             state='SUBMITTED'))
        if result.stderr:
            print(result.stderr.rstrip(), file=sys.stderr)
        if result.stdout:
            print(result.stdout.rstrip())
        if not job and not result.returncode:
            print('cx: no job id in launch output', file=sys.stderr)
        return result.returncode or (0 if job else 1)

    def resume(self, name):
        row = self.latest().get(name)
        if not row or row['state'] not in {'FAILED', 'ASKED'}:
            raise ValueError(f'{name}: expected a collected FAILED or ASKED job')
        worktree = row['worktree']
        if git(worktree, 'branch', '--show-current') != row['branch']:
            raise ValueError(f'{name}: {worktree} is no longer on {row["branch"]}')
        brief = row['brief']
        if not brief:
            source = json.loads(Path(row['source']).read_text(encoding='utf-8'))
            path = self.registry.parent / f'{row["job"]}-resume.md'
            path.write_text(source['request']['prompt'], encoding='utf-8')
            brief = path.as_posix()
        return self.launch(name, worktree, brief, row['model'], row['effort'], resume=True)

    def poll(self):
        attention = False
        for row in list(self.rows.values()):
            if norm(row['state']) in ENDED:
                continue
            try:
                attention |= self.collect(row)
            except (OSError, ValueError, KeyError, subprocess.TimeoutExpired) as error:
                print(f'{row["name"]} {row["job"]}: {error}', file=sys.stderr)
                attention = True
        for row in list(self.rows.values()):
            attention |= self.reclassify(row)
        for name in self.ghosts():
            print(f'GHOST {name}: W135 LAUNCHED line with no registry row, heartbeat or job id')
            attention = True
        for beat in self.heartbeats():
            if beat['state'] == 'STALL':
                print(f'STALL {beat["name"]}: heartbeat {beat["age"]} old')
                attention = True
        return int(attention)

    def collect(self, row):
        job, worktree, name = row['job'], row['worktree'], row['name']
        status = self.cx('status', worktree, job, '--json')
        if status.returncode:
            raise ValueError((status.stderr or status.stdout).strip())
        snapshot = json.loads(status.stdout)['job']
        state = snapshot['status']
        created = parse_time(snapshot.get('createdAt') or row['at'])
        branch_ref = f'refs/heads/{row["branch"]}'
        tip = git(worktree, 'rev-parse', '--verify', branch_ref) if row['branch'] else ''
        if state not in TERMINAL:
            health = live_health('RUNNING' if state == 'running' else 'SUBMITTED', created,
                                 snapshot.get('logFile'), snapshot.get('pid'), now())
            if (health, tip) == (norm(row['state']), row.get('tip')):
                return False
            self.record(dict(row, state=health, tip=tip))
            if health in BAD:
                print(f'{health} {name} {job} tip={tip or "unknown"}')
            return health in BAD
        result = self.cx('result', worktree, job, '--json')
        if result.returncode:
            raise ValueError(f'{state}: {(result.stderr or result.stdout).strip()}')
        content = json.loads(result.stdout)['storedJob']['result']['rawOutput']
        # A reported commit still identifies the tip after the branch or slot moves.
        reported = re.search(r'\b(?:hand[ -]?back at|tip(?: sha)?|proved at|commit(?:ted)?(?: at)?)'
                             r'[: =*\x60]*([a-f0-9]{7,40})\b', content, re.I)
        if reported:
            tip = git(worktree, 'rev-parse', '--verify', reported[1] + '^{commit}') or tip
        path = self.ops / 'reviews' / 'sol' / f'{name}.md'
        path.parent.mkdir(parents=True, exist_ok=True)
        newer = self.latest()[name]
        if newer['at'] <= row['at'] or not newer.get('result'):
            pending = path.with_suffix('.md.tmp')
            pending.write_text(content, encoding='utf-8', newline='')
            pending.replace(path)
        verdict = classify_result(content, state)
        fields = dict(row, state=verdict, tip=tip, result=path.as_posix())
        if (now() - created).total_seconds() > STALE_HOURS * 3600:
            # Days-old jobs are acknowledged silently: never re-reported as fresh.
            self.record(dict(fields, acked=now().isoformat()))
            return False
        event = f'{verdict} {name} {job} tip={tip or "unknown"} result={path.as_posix()}'
        if verdict == 'DONE':
            fields['check'] = verdict_text(check_handback(content, tip, worktree, row['branch']))
            event += f' check={fields["check"]}'
        if not any(line.startswith(f'{verdict} {name} {job} ') for line in lines(self.queue)):
            append(self.queue, event)
        self.record(fields)
        print(event)
        return verdict != 'DONE'

    def reclassify(self, row):
        """One-time re-read of fresh DONE/FAILED rows collected before refusal/ask detection existed."""
        if row['state'] not in {'DONE', 'FAILED'} or row.get('v2') or self.hidden(row):
            return False
        path = Path(row.get('result') or '')
        if not path.exists() or (now() - parse_time(row['at'])).total_seconds() > STALE_HOURS * 3600:
            return False
        content = path.read_text(encoding='utf-8')
        verdict = classify_result(content) if row['state'] == 'DONE' else (
            'REFUSED' if classify_result(content) == 'REFUSED' else 'FAILED')
        fields = dict(row, state=verdict, v2=True)
        if verdict == 'DONE':
            fields['check'] = verdict_text(check_handback(content, row.get('tip'), row['worktree'], row['branch']))
        self.record(fields)
        if verdict == row['state'] and verdict != 'DONE':
            return False
        if verdict != row['state']:
            append(self.queue, f'{verdict} {row["name"]} {row["job"]} tip={row.get("tip") or "unknown"} '
                               f'result={row.get("result")} (reclassified from {row["state"]})')
        print(f'{verdict} {row["name"]} {row["job"]}' + (f' (was {row["state"]})' if verdict != row['state'] else '')
              + (f' check={fields["check"]}' if verdict == 'DONE' else ''))
        return verdict in BAD

    def latest(self):
        return {row['name']: row for row in sorted(self.rows.values(), key=lambda row: row['at'])}

    def acks(self):
        return json.loads(self.ackfile.read_text(encoding='utf-8')) if self.ackfile.exists() else {}

    def ack(self, target):
        acks = self.acks()
        keys = [row['job'] for row in self.latest().values() if row['state'] in BAD] if target == 'all' \
            else [row['job'] for row in self.rows.values() if target in {row['name'], row['job']}] or [target]
        for key in keys:
            acks[key] = now().isoformat()
        self.ackfile.write_text(json.dumps(acks, indent=1), encoding='utf-8')
        print(f'acked {len(keys)}: {" ".join(keys)}')

    def hidden(self, row, at=None):
        old = ((at or now()) - parse_time(row['at'])).total_seconds() > STALE_HOURS * 3600
        return row['state'] in BAD and (old or row['job'] in self.acks())

    def hb(self, name, note=''):
        self.hbdir.mkdir(parents=True, exist_ok=True)
        path = self.hbdir / name
        if note.strip().lower().startswith('done'):   # agents write "DONE: pushed abc" / "done; handing back", not just "done"
            path.unlink(missing_ok=True)
            return
        path.write_text(json.dumps(dict(at=now().isoformat(), note=note), ensure_ascii=False), encoding='utf-8')

    def heartbeats(self, at=None):
        at = at or now()
        beats = []
        paths = sorted(self.hbdir.glob('*')) if self.hbdir.exists() else []
        merge = self.ops / 'state' / 'merge.heartbeat'
        for path in paths + ([merge] if merge.exists() else []):
            age = at.timestamp() - path.stat().st_mtime
            try:
                note = json.loads(path.read_text(encoding='utf-8')).get('note', '')
            except ValueError:
                note = ''
            beats.append(dict(name=path.name if path != merge else 'merge', note=note,
                              state='STALL' if age > HB_STALL_MIN * 60 else 'OK',
                              age=f'{int(age // 3600)}h{int(age % 3600 // 60):02}m'))
        return beats

    def ghosts(self, at=None):
        """W135 LAUNCHED lines (last 3 h) naming a lane with no registry row, heartbeat or ack."""
        local = (at or now()).astimezone()
        names = {row['name'] for row in self.rows.values()}
        found = []
        for line in lines(self.queue)[-300:]:
            match = LAUNCHED.match(line)
            if not match:
                continue
            behind = (local.hour * 60 + local.minute - int(match[1]) * 60 - int(match[2])) % 1440
            name = match[3]
            if 10 <= behind <= 180 and name not in names and name not in found \
                    and not (self.hbdir / name).exists() and name not in self.acks():
                found.append(name)
        return found

    def status(self, brief=False):
        at = now()
        latest = self.latest()
        shown = hid = 0
        if brief:
            print(f'{"STATE":10} {"NAME":24} {"AGE":>7}  NOTE')
        else:
            print(f'{"NAME":26} {"STATE":10} {"AGE":>8}  {"WORKTREE":26} {"TIP":12} {"CHECK":18} RESULT')
        for row in sorted(self.rows.values(), key=lambda row: row['at']):
            state = norm(row['state'])
            ended = state in ENDED
            if ended and row is not latest[row['name']]:
                continue
            row = dict(row, state=state)
            if self.hidden(row, at):
                hid += 1
                continue
            age = age_text(parse_time(row['at']), at)
            check = row.get('check', '-')
            if brief:
                recent = (at - parse_time(row['at'])).total_seconds() < 12 * 3600
                if ended and state not in BAD and not recent:
                    continue
                note = check if state in {'DONE', 'READY'} else (row.get('tip') or '')[:9]
                print(f'{state:10} {row["name"][:24]:24} {age:>7}  {note[:70]}')
            else:
                print(f'{row["name"]:26} {state:10} {age:>8}  {Path(row["worktree"]).name:26} '
                      f'{(row.get("tip") or "-")[:12]:12} {check.split(":")[0]:18} {row.get("result", "-")}')
            shown += 1
        for beat in self.heartbeats(at):
            print(f'{beat["state"]:10} {"hb:" + beat["name"]:24} {beat["age"]:>7}  {beat["note"][:70]}')
        for name in self.ghosts(at):
            print(f'{"GHOST":10} {name:24} {"-":>7}  W135 LAUNCHED with no registry row or heartbeat')
        counts = {}
        for row in latest.values():
            counts[norm(row['state'])] = counts.get(norm(row['state']), 0) + 1
        if brief:
            print(f'-- {shown} shown, {hid} stale/acked hidden; ' + ', '.join(f'{k}={v}' for k, v in sorted(counts.items())))

    def mark_ready(self, name):
        row = self.latest().get(name)
        if row and row['state'] == 'DONE':
            self.record(dict(row, state='READY'))


def lane_name(name):
    if not re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9_.-]*', name) or name.endswith('.'):
        raise argparse.ArgumentTypeError('expected a lane name such as race-fix-1')
    return name


def main():
    import msvcrt

    sys.stdout.reconfigure(encoding='utf-8')
    sys.stderr.reconfigure(encoding='utf-8')
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    launch = commands.add_parser('launch')
    launch.add_argument('name', type=lane_name)
    launch.add_argument('worktree', type=Path)
    launch.add_argument('brief', type=Path)
    launch.add_argument('--model', default='gpt-6.2-sol')
    launch.add_argument('--effort', default='medium')
    commands.add_parser('poll')
    commands.add_parser('status').add_argument('--brief', action='store_true')
    commands.add_parser('resume').add_argument('name', type=lane_name)
    ready = commands.add_parser('ready')
    ready.add_argument('name', type=lane_name)
    ready.add_argument('ref')
    ready.add_argument('tip')
    ready.add_argument('notes')
    beat = commands.add_parser('hb', help='heartbeat for a Claude agent; note "done" removes it')
    beat.add_argument('name', type=lane_name)
    beat.add_argument('note', nargs='?', default='')
    commands.add_parser('ack', help='acknowledge a bad job (name, job id, or "all")').add_argument('target')
    args = parser.parse_args()

    try:
        (OPS / 'state').mkdir(exist_ok=True)
        # Closing the file releases the process lock even on exceptions.
        with (OPS / 'state' / 'lanes.lock').open('a+b') as lock:
            msvcrt.locking(lock.fileno(), msvcrt.LK_LOCK, 1)
            lanes = Lanes(OPS)
            if args.command == 'hb':
                lanes.hb(args.name, args.note)
            elif args.command == 'ack':
                lanes.ack(args.target)
            elif args.command == 'ready':
                append(OPS / 'merge-queue.txt',
                       f'{args.ref} {args.tip} {args.name} {" ".join(args.notes.splitlines())}')
                lanes.mark_ready(args.name)
            elif args.command == 'status':
                lanes.status(args.brief)
            else:
                lanes.import_queue()
                if args.command == 'launch':
                    return lanes.launch(args.name, args.worktree.resolve().as_posix(),
                                        args.brief.resolve().as_posix(), args.model, args.effort)
                if args.command == 'resume':
                    return lanes.resume(args.name)
                return lanes.poll()
    except (OSError, ValueError, KeyError, subprocess.TimeoutExpired) as error:
        print(f'lanes: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
