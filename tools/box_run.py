#!/usr/bin/env python3
"""Run game rows for the CURRENT worktree HEAD on the rented Linux box (RTX 4060; GPUs discovered at submission).

    py -3 tools/box_run.py --gpu auto -- smoke-lite
    py -3 tools/box_run.py --gpu auto -- scripted-moves  # issue #10; both AI rules
    py -3 tools/box_run.py --gpu 0 -- smoke-lite capture:mc2_01:mc2_01_saved_205644 determinism:mc2_10
    py -3 tools/box_run.py --seed          # once: build the golden install on the box (needs the Windows golden)
    py -3 tools/box_run.py --resume RUN_ID
    py -3 tools/box_run.py --detach -- <rows>   # anything over ~5 min: prints RUN_ID at once; then --wait RUN_ID (there is no pueue queue on the box: --queue and --status ID are gone)
Exit 6 = box unreachable (no silent PC fallback; --allow-local opts in), 7 = SSH link lost while polling (run lives on: --resume RUN_ID).

Steps (each timed, summary printed at the end): lock a GPU, git-bundle HEAD to the box mirror, clang build in
/workspace/lanes/box-lane-NN/src (worktree slot, reused across branches), install = hardlink copy of the golden install
(big immutable data linked, the rest copied) + deploy_payload, run the rows, copy reports back to
E:/mc2-live/proofs/box/<worktree>/<sha8>/<run>/ (MC2_BOX_PROOFS), print the DEPLOY_FINGERPRINT line, release the lock.

Rows: ab:<before-ref>[=<bookmark1>,<bookmark2>][@WxH] (A/B against HEAD, default day mc2_01 + night mc2_10; bookmarks may be files; diff images under ab/compare; plus the gpu-passes ratio table) | gpu-passes (per-pass GPU table, mc2_01/mc2_10/mc2_24; refuses a dirty worktree) | smoke-lite | smoke-tier1 | valsum (Khronos sync + best-practices summary, 4 x 300 s) | syncval[:aa_off|aa_fxaa|aa_cmaa|cold_bake|imgui|resize|nowater|gpuav|canary] | capture:<mission>:<bookmark-stem-or-file>[@WxH] (a bookmark FILE path on this PC is shipped with the row) | seq:<mission>:<bookmark-stem-or-file>[:<frames>[:<drot>[,<dx>,<dy>]]][@WxH] (live-sim frame SEQUENCE with a camera pan: seq_NNNN.png (MC2_SEQ_ARCHIVE_JPG=1 re-encodes to q92 JPG after the verdict) + seq_summary.txt per-frame diff) | toy:<day|dusk|night>[:<camera>] (standalone toy scene picture, seconds) | scene:<patch|nightlamp|shoreline|detail>[:<camera>[:<day|dusk|night>[:<args, + for spaces>]]] (toy look scene) | toyfx:<fx|all>[:<presets>[:<WxH,..>[:<strip frames>]]] (toy FX look sheets: beams through the game's own draw; contact.png + motion strip) | screen:<id>[@N] (logistics, campaign_missions, mechbay: front-end screenshot) | determinism:<mission>[:audit] | saveload[:<mission>] | unit | unit-san (doctests under ASan+UBSan, CPU-only) | build | lint | cpu:<command> | sh:<command> (no GPU lock) | gpu:<command> (takes the lock)
nvprof:<mission>[:<bookmark>] collects a fixed-pose Nsight Systems trace and per-pass GPU table.
(sh runs in the lane src dir with $INSTALL, $OUT, $GPU_ENV set). Merge gates share the discovered GPUs.
Legacy capture rows are forced onto GPU 0 by `--gpu auto`.
Windows-only behaviour (window focus, firewall, owner-test) is not covered: those rows stay on the Windows PC.
"""
import argparse, base64, hashlib, io, json, os, random, re, shlex, shutil, subprocess, sys, tarfile, tempfile, time, uuid
from contextlib import nullcontext
from functools import lru_cache
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
import console_child  # noqa: E402
import build_tokens  # noqa: E402
import integration_ref  # noqa: E402

BOX_FILE = os.environ.get("MC2_BOX_FILE", "A:/Games/mc2-ops/BOX")   # the one address file: host=, port=, key= lines


def load_box_config(path=None):
    """{host, port, key} from the BOX file (missing or unreadable file: {}); the callers fall back to the constants below"""
    cfg = {}
    try:
        for ln in Path(path or BOX_FILE).read_text().splitlines():
            k, sep, v = ln.partition("=")
            if sep and not ln.lstrip().startswith("#") and v.strip():
                cfg[k.strip()] = v.strip()
    except OSError:
        pass
    return cfg


_CFG = load_box_config()
RETIRED_EXIT = 5   # box_run exit code for "the box is retired": never green, never retried, callers run the row on the PC


def box_retired(path=None):
    """True when the BOX file carries `retired=1` (the BOX file's `retired=1` is the only retirement mechanism). MC2_BOX_RETIRED=0/1 overrides the file. Re-read on every
    call, so editing the file takes effect without a restart."""
    forced = os.environ.get("MC2_BOX_RETIRED")
    if forced in ("0", "1"):
        return forced == "1"
    return load_box_config(path).get("retired", "").lower() in ("1", "true", "yes")


RETIRED_MESSAGE = ("[box_run] RETIRED: the BOX file carries retired=1 (A:/Games/mc2-ops/BOX), so box_run contacted nothing. Proof rows (`box_run.py -- <rows>`) run on the PC 2070 through tools/pc_run.py by themselves; "
                   "this command has no PC form. By hand: contracts via scripts/check-contracts.sh, unit via tools/build_contract_harnesses.py --only, lint via "
                   "tools/lane_merge.py --lint HEAD --base origin/main, captures via scripts/run_smoke.py / ab.py --gpu 2070")
# precedence: environment, then the BOX file, then these constants (the current box)
KEY = os.environ.get("MC2_BOX_KEY") or _CFG.get("key", "C:/SPB_Data/.ssh/mc2farm_ed25519")
HOST = os.environ.get("MC2_BOX_HOST") or _CFG.get("host", "root@14.227.95.149")
PORT = os.environ.get("MC2_BOX_PORT") or _CFG.get("port", "30598")
MIRROR = "/workspace/toolchains/mirror.git"
GOLDEN_WIN = "A:/Games/mc2-opengl/mc2-win64-v0.4c"
# The install the determinism/saveload baselines were pinned on (read only here). The box golden's simulation-input archives and loose
# files must equal it, or every determinism:* and saveload:* row is REFUSED by the data-fingerprint precheck (v0.4c carries an older
# tgl.fst and extra loose files).
FINGERPRINT_REF = "F:/mc2-installs/merge-gate"
_SSH_OPTS = ["-i", KEY, "-p", PORT, "-o", "LogLevel=ERROR", "-o", "ServerAliveInterval=30", "-o", "BatchMode=yes", "-o", "ConnectTimeout=15", "-o", "StrictHostKeyChecking=accept-new", HOST]
SSH = ["ssh", "-n", *_SSH_OPTS]        # -n: ssh must not swallow our stdin (every call that does not pipe a script in)
SSH_STDIN = ["ssh", *_SSH_OPTS]        # the two calls that pipe the remote script in
# verdicts beyond PASS/FAIL; every one of them is NOT green (exit code != 0), and none is ever retried by this tool
RC_LOCK_TIMEOUT = 76    # waited 30 min for a GPU lock (was 75, the same code as other failures)
RC_BOX_INFRA = 77       # the box refused to start: /workspace has less than the free-disk floor (MC2_BOX_MIN_FREE_GB, default 15)
RC_STALLED = 79         # a build/unit row held the box build ticket with no log progress for 10 min (own child ended, ticket released)
RC_STALE_CLIENT = 9      # this box_run is older than the release deployed on the box: refused (a lane whose branch predates the box tooling must run main's copy)
RC_NO_BASELINE = 78    # determinism/saveload row refused: no Linux baseline file recorded
NEWEST_BOX_CLANG_FIX = "ee183497d"   # last nifty commit that kept the Linux clang build green (BRIDGE diag tag); older tips cannot build on the box
SCP = ["scp", "-B", "-i", KEY, "-P", PORT, "-o", "ConnectTimeout=15", "-o", "ServerAliveInterval=30", "-o", "StrictHostKeyChecking=accept-new"]
SSH_POOL = Path(build_tokens.OPS if os.name == "nt" else "/tmp") / "box_ssh"
SSH_REPO = Path(__file__).resolve().parents[1]
# `--gate` with no rows: the headless determinism rows the PC gate runs plus the two saveload pins (tests/*/linux baselines)
NO_GPU_ROWS = ("build", "unit", "unit-san", "lint", "scripted-moves")   # rows that never touch a GPU: no GPU lock, queue group "build"
# plus what needs no Windows: the doctests, the Linux-capable contract rows (scripts/box_contracts.sh) and smoke-lite
GATE_ROWS = ([f"determinism:mc2_{n}" for n in ("01", "03", "10", "10-stock", "16", "24")] + ["saveload:mc2_01", "saveload:mc2_10"]
             + ["unit", "sh:bash scripts/box_contracts.sh", "smoke-lite"])

# a retry must never reuse a row's --out dir (sim_determinism refuses an existing one and the row would be VOID): one fresh dir per attempt
FRESH_FN = 'fresh() { local d=$1 n=0; while [ -e "$d.a$n" ]; do n=$((n+1)); done; printf %s "$d.a$n"; }'


class _HashCache:
    """sha256 memo keyed by (inode, size, mtime_ns): golden files are hardlinked into every lane install, so one hash serves
    every lane and every run until the bytes' mtime changes. A missing or unreadable cache file only costs the hashing."""

    def __init__(self, path):
        self.path, self.dirty, self.live = path, False, {}
        try:
            self.old = json.loads(Path(path).read_text())
        except (OSError, ValueError):
            self.old = {}

    def sha256(self, path):
        import deploy_payload as deploy
        st = os.stat(path)
        key = f"{st.st_ino}:{st.st_size}:{st.st_mtime_ns}"
        digest = self.old.get(key)
        if digest is None:
            digest = deploy.sha256_file(path)
            self.dirty = True
        self.live[key] = digest
        return digest

    def save(self):
        if not self.dirty and len(self.live) == len(self.old):
            return
        try:   # atomic: concurrent lanes each write a complete file; the last one wins and the rest re-hash next time
            tmp = f"{self.path}.{os.getpid()}.tmp"
            Path(tmp).write_text(json.dumps(self.live))
            os.replace(tmp, self.path)
        except OSError:
            pass


def write_payload_manifest(install, commit):
    """Hash the installed Linux payload, using the production deploy CSV writer."""
    import re
    import deploy_payload as deploy
    from exe_fingerprint import extract

    install = Path(install)
    fingerprint = extract(install / "mc2")
    sha = fingerprint.get("sha") if fingerprint.get("present") else None
    if not re.fullmatch(r"[0-9a-f]{40}", commit) or not sha or not commit.startswith(sha):
        raise ValueError("Linux payload executable commit mismatches requested commit")
    paths = {install / "mc2"}
    paths.update(p for tree in ("data", "shaders") for p in (install / tree).rglob("*") if p.is_file())
    paths.update(install.glob("*.fst"))
    if (install / "crashpad_handler").is_file():
        paths.add(install / "crashpad_handler")
    cache = _HashCache(os.environ.get("MC2_BOX_HASH_CACHE", "/workspace/cache-pool/payload-hash.json"))
    hashes = {}
    for path in sorted(paths):
        stat = path.stat()
        # dest_mtime_ns stamp (4th field): the pre-launch and coherence checks then trust the row instead of re-hashing ~11 GB per run
        digest, size, stamp = deploy.hash_with_stamp(path, cache.sha256)
        hashes[path.relative_to(install).as_posix()] = (digest, size, stat.st_mtime_ns, stamp)
    cache.save()
    if not any(p.startswith("shaders/vulkan/") and p.endswith(".spv") for p in hashes):
        raise ValueError("Linux payload has no compiled shaders")
    deploy.check_hardlink_isolation([(None, deploy.MANIFEST_NAME, "manifest")], str(install))
    deploy.write_manifest(str(install), hashes, commit)

    import deploy_coherence_gate  # HARD STOP before any game row runs on this payload; MC2_ALLOW_INCOHERENT_DEPLOY=1 overrides (logged)
    deploy_coherence_gate.enforce(install, "box_run payload", "mc2")

# Box-wide build semaphore (owner P0 2026-11-10: 10 lanes ran `ninja -j16` at once on a ~17-CPU quota). A FIFO of ticket files in
# $BQ named <ns-timestamp>.<lane>.<pid>; the first N live tickets build, the rest wait and print their position every 60 s.
# BUILDS builds at a time (cores.env BUILDS, default 1; MC2_BOX_BUILDS overrides) on the dedicated BUILD_CPUS of locks/cores.env, -j = how many cores that list holds, capped at the cgroup quota. Dead tickets (pid gone) are pruned by whoever looks.
GAME_CHECK = r'''
# A free-text row invoking the game (directly or through --exe) must produce a fresh engine log.
game_not_run() {
  [ "$2" = 0 ] || return 1
  local exe='["'\'']?(\./|\$I/|\$\{I\}/)mc2["'\'']?'
  local launch="(^|[;&|()]|[[:space:]]do|[[:space:]]then|[[:space:]]--exe)[[:space:]]*$exe([[:space:];&|()<>]|$)"
  [[ "$1" =~ $launch ]] || return 1
  [ -z "$(find "$3" -type f -newer "$4" -exec grep -la 'VK_ENGINE_CONTEXT' {} + 2>/dev/null)" ]
}
'''

GPU_LOCK_LIB = r'''
# ---- GPU lock library (owner 2026-12-08): a GPU lock covers exactly ONE game launch --------------------------------------------
# take_lock before the launch, drop_lock the moment it ends, take_lock again for the next one. Builds, unit rows, compares, table maths and
# waiting hold nothing. gl_run caps one hold (MC2_BOX_HOLD_CAP_S, default 900 s): at the cap the game is killed and GPU_HOLD_CAP is logged.
# Slots: K flock files gpu<g>.s<k> (a counting semaphore); an exclusive launch (EXCL=1: gate and perf rows) holds the legacy file gpu<g> plus every slot.
# Fairness: flock is not FIFO, so a waiter writes a ticket in locks/queue (name = nanosecond clock, content = kind and candidate GPUs, mtime = last poll)
# and never takes a GPU that an OLDER live ticket may still take. A lane that releases and re-queues therefore goes behind everyone already waiting,
# and a waiter cannot be starved by a lane that keeps re-taking. An exclusive ticket blocks younger ones only after it has waited GL_EXCL_PATIENCE_S.
# MERGE PRIORITY (box-lease-1): the gate GPU (cores.env GATE_GPU, GPU 3) belongs to merge rows (box_run --gate, MC2_BOX_GATE/MC2_BOX_MERGE/MC2_IN_GATE=1).
# A merge row waits as kind G: it ignores the lane tickets queued before it, every lane row yields to a live G ticket (older or younger) on that GPU,
# and `--gpu auto` never hands a lane row the gate GPU. A game that is already running is never killed: the merge row starts when it ends.
# PER-GPU HOST LEASE: scripts/smoke_lib/host_lease.py (run_smoke / run_visual_capture) was ONE host-wide file plus a scan for "foreign engines" (any mc2 not
# under the Windows lane roots), so one lane's game on any GPU blocked every other lane's launch and ate its 600 s row timeout (rc=124). Every launch now
# points MC2_HOST_LEASE_PATH at its own GPU's file under locks/hostlease/gpu<N>: games on different GPUs never meet, same-GPU games still serialise.
GL_LOCKS=${GL_LOCKS:-/workspace/locks}
GL_CAP=${MC2_BOX_HOLD_CAP_S:-900}
GL_EXCL_PATIENCE_S=${MC2_BOX_EXCL_PATIENCE_S:-60}
GL_POLL=${MC2_BOX_LOCK_POLL:-1}
GL_ISGATE=""; QTK=""; GL_LABEL=""; GL_CAPPED=""; GL_T0=0; GL_E0=0; EXCL=${EXCL:-}; GL_ROWCAP=${GL_ROWCAP:-}; GL_BLK=" "
lk_try() {   # lk_try <fd> <file>: open the file on that fd and take it exclusively without waiting; the fd stays open only on success
  eval "exec $1>>\"$2\""; flock -n "$1" || { eval "exec $1>&-"; return 1; }
}
lk_free() { local f; for f in "$@"; do eval "exec $f>&-"; done; }
release_slots() { lk_free 9 11 12 13 14 15; }
# CPU-ROW TOKENS (box-reset-1): headless engine rows, lint, cpu: and sh: rows run on BUILD_CPUS and used to count against nothing. CPU_ROW_TOKENS (cores.env) 1-CPU
# tokens, a counting flock (cpurow.<k> on fd 16, like the GPU slots), cap how many run at once so builds + games + these rows fit the cgroup quota.
# Unset/0 = no limit (an old cores.env). After MC2_BOX_CPUROW_WAIT_S (3600) the row runs anyway: a stuck token must never wedge a lane.
cr_acquire() {
  local n=${MC2_BOX_CPU_ROW_TOKENS:-${CPU_ROW_TOKENS:-0}} k t0=$SECONDS last=0 lim=${MC2_BOX_CPUROW_WAIT_S:-3600}
  CRK=""; [ "$n" -ge 1 ] 2>/dev/null || return 0
  while :; do
    for k in $(seq 0 $((n - 1))); do lk_try 16 "$GL_LOCKS/cpurow.$k" && { CRK=$k; return 0; }; done
    [ $((SECONDS - t0)) -ge "$lim" ] && { echo "[box_run] CPU_ROW_WAIT: no CPU-row token after ${lim}s; running anyway"; return 0; }
    [ $((SECONDS - last)) -ge 60 ] && { echo "[box_run] waiting for a CPU-row token ($n in use box-wide), $((SECONDS - t0)) s"; last=$SECONDS; }
    sleep "${MC2_BOX_CPUROW_POLL:-2}"
  done
}
cr_release() { lk_free 16; CRK=""; }
gl_setup() {   # once: which GPUs exist, the slot count, whether this invocation is exclusive
  [ -n "${GL_SETUP_DONE:-}" ] && return 0
  CAP0=${5:-0}
  AVAILABLE=$(nvidia-smi -L | sed -n 's/^GPU \([0-9][0-9]*\):.*/\1/p' | tr '\n' ' ')
  [ -n "$AVAILABLE" ] || { echo "[box_run] no GPUs discovered"; exit 77; }
  KS=${MC2_BOX_GPU_SLOTS:-${GPU_SLOTS:-3}}   # game slots per GPU (cores.env GPU_SLOTS; env MC2_BOX_GPU_SLOTS overrides)
  case $KS in ''|*[!0-9]*|0) KS=1;; esac
  [ "$KS" -gt 5 ] && KS=5   # exclusive launches keep slots on fds 11-15
  GG=${GATE_GPU:-}   # the gate GPU (cores.env); empty when it does not exist or is the only GPU (then there is nothing to reserve)
  case " $AVAILABLE " in *" $GG "*) [ "$(echo $AVAILABLE | wc -w)" -gt 1 ] || GG="";; *) GG="";; esac
  GL_SETUP_DONE=1
}
gl_nogate() { local o r=""; for o in $1; do [ "$o" = "${GG:--}" ] || r="$r $o"; done; echo $r; }   # the candidates without the gate GPU
gl_who() {   # who holds the candidate GPUs: lane, row and start time of every owner file, plus the tickets queued ahead of this lane
  local c f row pid lane sha at n=0 q kind cs
  for c in $cand; do for f in "$GL_LOCKS"/gpu$c.owner "$GL_LOCKS"/gpu$c.s*.owner; do
    [ -f "$f" ] || continue; read -r pid lane sha at < "$f"; row=$(cat "${f%.owner}.row" 2>/dev/null)
    echo "[box_run]   gpu$c holder: lane=${lane:-?} row=${row:-?} started=${at:-?} pid=${pid:-?} (${f##*/})"
  done; done
  for q in $(ls "$GL_LOCKS/queue" 2>/dev/null | sort); do
    [ "$q" = "${QTK##*/}" ] && break
    read -r kind cs < "$GL_LOCKS/queue/$q" 2>/dev/null || continue; n=$((n+1)); echo "[box_run]   queued ahead: kind=$kind gpus=$cs lane=${q#*-}"
  done
}
gl_blocked() {   # GL_BLK = the GPUs a live waiter that outranks this lane may still take (this lane yields them); also drops dead tickets
  GL_BLK=" "; local f mt kind cands age now older=1 mine=${QTK##*/}
  now=$(date +%s)
  for f in $(ls "$GL_LOCKS/queue" 2>/dev/null | sort); do
    [ -n "$mine" ] && [ "$f" = "$mine" ] && { older=""; continue; }   # names sort by time: everything after my own ticket is younger
    mt=$(stat -c %Y "$GL_LOCKS/queue/$f" 2>/dev/null) || continue
    [ $((now - mt)) -gt 20 ] && { rm -f "$GL_LOCKS/queue/$f"; continue; }   # a waiter touches its ticket every poll: a quiet one is dead
    read -r kind cands < "$GL_LOCKS/queue/$f" 2>/dev/null || continue
    if [ "$kind" = G ]; then
      [ -n "${GL_ISGATE:-}" ] && [ -z "$older" ] && continue   # a merge row yields only to merge rows queued before it
    else
      [ -n "${GL_ISGATE:-}" ] && continue                      # a merge row never waits behind a lane row's ticket (it preempts the queue order)
      [ -z "$older" ] && continue                          # a lane row yields to older lane tickets and to every merge ticket (the G branch above)
      if [ "$kind" = X ]; then age=$((now - ${f%%-*} / 1000000000)); [ "$age" -lt "$GL_EXCL_PATIENCE_S" ] && continue; fi
    fi
    GL_BLK="$GL_BLK$cands "
  done
}
try_slot() {   # first free (gpu, slot) among the candidates this lane may take now: fd 9 keeps the winner's flock; an exclusive launch holds gpu<c> on fd 9 and every slot on fds 11.., all or nothing
  local c k ok
  if [ -n "$EXCL" ]; then
    for c in $cand; do
      case "$GL_BLK" in *" $c "*) continue;; esac   # an older waiter goes first on this GPU
      lk_try 9 "$GL_LOCKS/gpu$c" || continue
      ok=1; for k in $(seq 0 $((KS-1))); do lk_try $((11+k)) "$GL_LOCKS/gpu$c.s$k" || { ok=""; break; }; done
      [ -n "$ok" ] && { GOT=$c; SLOT=all; SB=gpu$c; return 0; }
      release_slots
    done
    return 1
  fi
  for k in $(seq 0 $((KS-1))); do   # SLOT-MAJOR: slot 0 of every candidate GPU before slot 1 of any, so games spread over the GPUs instead of packing GPU 0 (candidates keep their order within a slot)
    for c in $cand; do
      case "$GL_BLK" in *" $c "*) continue;; esac
      lk_try 9 "$GL_LOCKS/gpu$c.s$k" && { GOT=$c; SLOT=$k; SB=gpu$c.s$k; return 0; }
    done
  done; return 1
}
take_lock() {   # the GPU lock for ONE game launch (no-op when this shell already holds one). Re-taking prefers the GPU used last (A/B arms), MC2_GPU_STRICT insists on it.
  gl_setup
  [ -n "$GOT" ] && return 0
  if [ "$GPU" != auto ]; then
    case " $AVAILABLE " in *" $GPU "*) ;; *) echo "[box_run] GPU $GPU does not exist ($AVAILABLE)"; exit 77;; esac
  fi
  LW0=$SECONDS   # the 30 min wait is measured from here
  local o kind=S
  GL_ISGATE=""; { [ "${MC2_BOX_GATE:-}" = 1 ] || [ "${MC2_BOX_MERGE:-}" = 1 ] || [ "${MC2_IN_GATE:-}" = 1 ]; } && GL_ISGATE=1
  if [ "$GPU" = auto ]; then
    if [ -n "${GL_ISGATE:-}" ] && [ -n "$GG" ]; then cand=$GG                 # merge rows run on the gate GPU
    else cand=$AVAILABLE; [ -n "${GL_ISGATE:-}" ] || cand=$(gl_nogate "$AVAILABLE")   # lane rows never auto-pick the gate GPU
    fi
    if [ "$CAP0" = 1 ]; then
      case " $AVAILABLE " in *" 0 "*) cand=0;; *) echo "[box_run] capture GPU 0 does not exist"; exit 77;; esac
    fi
  elif [ "${MC2_GPU_STRICT:-0}" = 1 ]; then cand=$GPU
  else cand=$GPU; for o in $AVAILABLE; do [ "$o" = "$GPU" ] && continue; [ "$CAP0" = 1 ] && [ "$o" != 0 ] && continue; [ -z "${GL_ISGATE:-}" ] && [ "$o" = "${GG:--}" ] && continue; cand="$cand $o"; done; fi
  [ -n "$EXCL" ] && kind=X; [ -n "${GL_ISGATE:-}" ] && kind=G
  QTK=""; gl_blocked; try_slot
  if [ -z "$GOT" ]; then
    local g=${cand%% *}; WANTF=$GL_LOCKS/gpu$g.want
    echo "[box_run] all of ($cand) busy; waiting on GPU $g (up to 30 min)${GL_ISGATE:+ as a MERGE row (priority over lane rows)}"
    mkdir -p "$GL_LOCKS/queue"; QTK=$GL_LOCKS/queue/$(date +%s%N)-$BR-$$; echo "$kind $cand" > "$QTK"
    gl_who; WHO0=$SECONDS
    while [ -z "$GOT" ]; do   # retry every candidate each second behind the older tickets
      touch "$WANTF" "$LWANT" "$QTK"
      [ $((SECONDS - WHO0)) -ge "${MC2_BOX_WHO_EVERY:-60}" ] && { echo "[box_run] still waiting ($((SECONDS - LW0)) s of 1800) for GPU ($cand); holders:"; gl_who; WHO0=$SECONDS; }
      gl_blocked; try_slot && break
      [ $((SECONDS - LW0)) -gt 1800 ] && { echo "[box_run] LOCK_TIMEOUT: gave up waiting for a GPU"; printf "gpu-lock\t76\n" >> "$OUT/rows.tsv"; exit 76; }
      timeout "$GL_POLL" tail -f /dev/null
    done
    rm -f "$QTK"; QTK=""
  fi
  [ -n "$WANTF" ] && rm -f "$WANTF" "$LWANT"; WANTF=""
  [ "$GPU" != auto ] && [ "$GPU" != "$GOT" ] && [ "${MC2_GPU_STRICT:-0}" = 1 ] && { echo "[box_run] GPU_MISMATCH: asked for GPU $GPU, locked $GOT"; exit 77; }
  GPU=$GOT; GL_T0=$SECONDS; GL_E0=$(date +%s); GL_CAPPED=""
  echo "$$ $BR $SHA $(date -Is)" > "$GL_LOCKS/$SB.owner"
  echo "[box_run] gpu=$GPU slot=$SLOT locked lock_wait_secs=$((SECONDS - LW0)) cap_secs=$GL_CAP${GL_LABEL:+ launch=$GL_LABEL}"
  local N=$GPU bus uuid cv CPUS r c SLOTN
  bus=$(nvidia-smi --query-gpu=pci.bus_id --format=csv,noheader -i "$N"); bus=${bus: -12}
  uuid=$(nvidia-smi --query-gpu=uuid --format=csv,noheader -i "$N")
  [[ $uuid =~ ^GPU-[0-9a-fA-F-]{36}$ ]] || { echo "[box_run] cannot resolve UUID for GPU $N"; exit 77; }
  export DRI_PRIME="pci-$(echo "$bus" | tr ':.' '__')" MESA_VK_DEVICE_SELECT_FORCE_DEFAULT_DEVICE=1
  export MC2_HOST_LEASE_PATH="${MC2_BOX_LEASE_DIR:-$GL_LOCKS/hostlease}/gpu$N/host_game_lease.json" MC2_HOST_GAME_SLOTS=$((KS > 3 ? 3 : KS))   # this GPU's own host lease (see the header): never shared with another GPU
  mkdir -p "${MC2_HOST_LEASE_PATH%/*}"
  export MC2_VK_DEVICE="NVIDIA@${uuid#GPU-}" SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy OMP_NUM_THREADS=1 MC2_LOG=1 TMPDIR=$L/tmp
  mkdir -p $TMPDIR; cv=GPU${N}_CPUS; CPUS=${!cv:-}
  [ -n "$CPUS" ] || { echo "[box_run] BOX_INFRA: cores.env has no $cv: the core map names every GPU explicitly (there is no default)"; exit 77; }
  CORES=(); for r in ${CPUS//,/ }; do for c in $(seq "${r%-*}" "${r#*-}"); do CORES+=("$c"); done; done
  SIB=${GAME_SIBLING_OFFSET:-0}   # slot k of GPU n = the k-th PHYSICAL core of GPU<n>_CPUS: its thread c AND the SMT sibling c+GAME_SIBLING_OFFSET (PC parity: one whole core per game)
  if [ "$SLOT" = all ]; then   # an exclusive (gate/perf) run holds every slot: it gets the whole set, siblings included
    CORE=""; for c in "${CORES[@]}"; do CORE="$CORE,$c"; [ "$SIB" -gt 0 ] && CORE="$CORE,$((c + SIB))"; done; CORE=${CORE#,}
  else
    c=${CORES[$(( ${SLOT:-0} % ${#CORES[@]} ))]}; CORE=$c; [ "$SIB" -gt 0 ] && CORE="$c,$((c + SIB))"
  fi
  export MC2_SLOT=${SLOT/all/0}   # tells host_lease.apply_affinity the slot's cores are already pinned (taskset above): it must not re-pin a box engine with the PC's masks
}
drop_lock() {   # give the GPU back the moment the launch ends; the next launch queues again
  [ -n "$GOT" ] || return 0
  local held=$((SECONDS - GL_T0))
  echo "[box_run] gpu=$GOT slot=${SLOT:-?} released hold_secs=$held${GL_LABEL:+ launch=$GL_LABEL}"
  printf '%s\t%s\t%s\t%s\t%s\t%s\n' "${GL_LABEL:--}" "$GOT" "${SLOT:-?}" "$GL_E0" "$(date +%s)" "$held" >> "${GL_HOLDLOG:-$OUT/gpu_holds.tsv}"   # label, gpu, slot, taken (epoch), released (epoch), hold seconds
  [ -n "$GL_CAPPED" ] && echo "[box_run] GPU_HOLD_CAP: launch '${GL_LABEL:-?}' was KILLED at the ${GL_ROWCAP:-$GL_CAP}s hold cap on GPU $GOT (lane $BR); a hold covers one game run, so this is a hung run or a launch that must be split (MC2_BOX_HOLD_CAP_S raises the cap)"
  GL_CAPPED=""
  rm -f "$GL_LOCKS/$SB.owner" "$GL_LOCKS/$SB.row"
  release_slots; GOT=""; SB=""; SLOT=""
}
gl_lease_free() { [ -f scripts/smoke_lib/host_lease.py ] || return 0; python3 scripts/smoke_lib/host_lease.py free >/dev/null 2>&1; rc=$?; [ $rc -ne 1 ]; }   # only exit 1 (every slot held) is busy: unreadable lease state counts as free, never wedge a row on a broken check
gl_lease_gate() {   # HOST LEASE BEFORE GPU: the harness inside a game launch queues on the per-GPU host lease; waiting there holds the GPU for nothing (a gpu: row sat 750 s, then hit GPU_HOLD_CAP). Here the GPU is released while the lease is busy, then re-queued.
  local t0=$SECONDS lim=${MC2_BOX_LEASE_PRE_S:-1200} dropped="" rc
  while :; do
    while ! gl_lease_free; do
      if [ -n "$GOT" ]; then drop_lock; dropped=1; echo "[box_run] HOST_LEASE_FIRST: host lease busy, GPU released while waiting"; fi
      [ $((SECONDS - t0)) -ge "$lim" ] && break
      sleep $((3 + RANDOM % 4))
    done
    [ -n "$dropped" ] && echo "[box_run] host lease free after $((SECONDS - t0))s: re-queueing for a GPU"
    [ -z "$GOT" ] && { take_lock; GL_RETAKEN=1; }   # take_lock blocks on the GPU queue: the lease can turn busy while it waits
    gl_lease_free && break
    if [ $((SECONDS - t0)) -ge "$lim" ]; then echo "[box_run] HOST_LEASE_WAIT: lease still busy after ${lim}s; launching anyway (the harness queues on it)"; break; fi
    drop_lock; dropped=1; echo "[box_run] HOST_LEASE_FIRST: host lease went busy while queueing for the GPU, GPU released"
  done
  return 0
}
gl_run() {   # gl_run <command...>: ONE game launch. Holds the lock for this command only (takes it if the caller has not), kills the game at the hold cap
  local own="" rc t0 cap=${GL_ROWCAP:-$GL_CAP}
  [ -z "$GOT" ] && { take_lock; own=1; }
  GL_RETAKEN=""; gl_lease_gate; [ -n "$GL_RETAKEN" ] && own=1   # a lock the gate re-took is this launch's own
  [ -n "$SB" ] && echo "${GL_LABEL:-launch}" > "$GL_LOCKS/$SB.row"   # STATUS.json shows the row the GPU is on
  gl_prefix
  t0=$SECONDS
  timeout -k 30 "$cap" "${GLP[@]}" "$@" 9>&- 11>&- 12>&- 13>&- 14>&- 15>&- 16>&- 8>&-; rc=$?   # fds 9 and 11-15 (the GPU lock), 16 (a CPU-row token) and 8 (the lane lock) are not inherited by the game
  if [ $((SECONDS - t0)) -ge $((cap - 1)) ] && [ "$rc" != 0 ]; then
    GL_CAPPED=1
    echo "[box_run] GPU_HOLD_CAP: GPU ${GOT:-?} slot ${SLOT:-?} reached the ${cap}s hold cap in launch '${GL_LABEL:-?}': the game was KILLED (rc $rc)"
  fi
  [ -n "$own" ] && drop_lock
  return $rc
}
'''


# The box-wide build semaphore lives in tools/box/build_sem.sh (the box ninja shim sources the deployed copy, so every client version takes the same tickets).
BUILD_SEM = '\n' + (Path(__file__).resolve().parent / 'box' / 'build_sem.sh').read_text(encoding='utf-8').replace('\r\n', '\n')


# Retain the watchdog for direct foreground callers. Blocking box_run jobs
# have their own session and explicitly opt out.
CLIENT_TIE = r'''
_pp=$(ps -o ppid= -p $PPID 2>/dev/null | tr -d ' ')
if [ -z "${BOX_JOB:-}" ] && [ -n "$_pp" ] && [ "$_pp" != 1 ] && ps -o comm= -p "$_pp" 2>/dev/null | grep -q '^sshd'; then
  ( watchdog=$BASHPID
    while [ "$(ps -o ppid= -p "$watchdog" | tr -d ' ')" = "$$" ]; do
      if ! kill -0 "$_pp" 2>/dev/null; then
        pkill -TERM -g "$(ps -o pgid= -p $$ | tr -d ' ')"
        break
      fi
      sleep 5
    done ) >/dev/null 2>&1 &
fi
'''

OVERLAY_LIST = ".data_overlay.json"
OVERLAY_STAMP = ".data_overlay.stamp"
# LANE-DATA: untracked (gitignored, large) data/ files a lane needs in its box install, e.g. a cooked CC0 texture. The tracked manifest
# lists {rel, sha256, src}; box_run uploads each file once to a content-addressed store on the box and apply_data_overlay copies it
# over the install (sha-checked) for every arm whose revision carries the manifest. The golden is never written.
LANE_DATA_MANIFEST = "tools/box_lane_data.json"
LANE_DATA_STORE = "/workspace/lane-data"


def parse_lane_data(raw):
    """[{rel, sha256, src}] from the manifest bytes (empty for none/blank); every rel must be a data/ path."""
    if not raw:
        return []
    files = json.loads(raw).get("files", [])
    for f in files:
        if not str(f.get("rel", "")).startswith("data/") or ".." in str(f["rel"]).split("/") or len(str(f.get("sha256", ""))) != 64:
            raise ValueError(f"{LANE_DATA_MANIFEST}: bad entry {f!r}")
    return files


def _sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def push_lane_data(repo, sha):
    """Upload the lane-data files the manifest at SHA names that the box store lacks. Returns the number sent."""
    try:
        files = parse_lane_data(git("show", f"{sha}:{LANE_DATA_MANIFEST}", repo=repo))
    except subprocess.CalledProcessError:
        return 0
    if not files:
        return 0
    have = set(run([*SSH, f"mkdir -p {LANE_DATA_STORE}; cd {LANE_DATA_STORE}; ls"], capture_output=True, text=True, check=True).stdout.split())
    sent = 0
    for f in files:
        if f["sha256"] in have:
            continue
        src = Path(f["src"])
        if not src.is_file() or _sha256_file(src) != f["sha256"]:
            raise SystemExit(f"[box_run] lane data {f['rel']}: source {src} is missing or does not match its pinned sha256")
        run([*SCP, str(src), f"{HOST}:{LANE_DATA_STORE}/{f['sha256']}.part"], check=True)
        run([*SSH, f"cd {LANE_DATA_STORE} && mv {f['sha256']}.part {f['sha256']}"], check=True)
        have.add(f["sha256"])
        sent += 1
    print(f"[box_run] lane_data files={len(files)} uploaded={sent} (store {LANE_DATA_STORE})", flush=True)
    return sent


def _sig(path):
    """[size, mtime_ns] of an existing file, [None, None] when absent"""
    try:
        st = Path(path).stat()
    except OSError:
        return [None, None]
    return [st.st_size, st.st_mtime_ns]


def apply_data_overlay(repo, base, tip, arm, install, golden, store=None, git_run=None):
    """Make the lane install carry the arm's own tracked data (box installs start as the golden's data).

    The overlay set is every data/ path the lane changed (git diff --name-only base..tip -- data/); each arm gets those
    files as they are AT ITS OWN revision (the before arm gets the base's version, the after arm the lane's), so an A/B of
    a data change is not blind. Install data is hardlinked from the golden: files are unlinked before the write, and the
    previous run's overlay is restored from the golden first (the install is reused across arms and runs).
    STORE (the box's lane-data store) also lays down the arm's LANE_DATA_MANIFEST files over the install (never the golden).
    Returns (files, bytes); an empty/unknown base gives (0, 0)."""
    install, golden, repo = Path(install), Path(golden), str(repo)

    def git_bytes(*args):
        if git_run:
            return git_run(*args)
        r = console_child.run_console(subprocess.run, ["git", "-C", repo, *args], capture_output=True)
        if r.returncode:
            raise subprocess.CalledProcessError(r.returncode, args, r.stdout, r.stderr)
        return r.stdout

    lane_data = []
    if store:
        try:
            lane_data = parse_lane_data(git_bytes("show", f"{arm}:{LANE_DATA_MANIFEST}"))
        except subprocess.CalledProcessError:
            lane_data = []   # this arm's revision carries no manifest (e.g. the before arm)
    listing = install / OVERLAY_LIST
    try:
        previous = json.loads(listing.read_text())
    except (OSError, ValueError):
        previous = []
    # Unchanged inputs and an untouched install: the overlay is already in place (re-applying it unlinked and re-wrote ~2300 files through one
    # `git show` each, ~40 s, on every run of the same sha). Key = the arm's data tree + base + tip + the golden's revision list; every file
    # the previous apply wrote must still have the size+mtime it was stamped with, so a game that rewrote one forces the full path.
    stamp_path = install / OVERLAY_STAMP
    try:   # the data TREES, not the commits: a code-only commit leaves every tree id (and so the overlay) unchanged
        trees = [git_bytes("rev-parse", f"{x}:data").decode().strip() if x else "" for x in (base, tip, arm)]
        gold_rev = golden / ".data-revision"
        key = hashlib.sha1("|".join([*trees, hashlib.sha1(gold_rev.read_bytes() if gold_rev.is_file() else b"").hexdigest(),
                                   *sorted(f["rel"] + f["sha256"] for f in lane_data)]).encode()).hexdigest()
    except (subprocess.CalledProcessError, OSError, UnicodeDecodeError):
        key = None
    if key:
        try:
            st = json.loads(stamp_path.read_text())
            if st["key"] == key and sorted(st["files"]) == sorted(previous):
                for rel, (size, mtime_ns, gsize, gmtime_ns) in st["files"].items():
                    f, g = install / rel, golden / rel
                    if size is None:
                        if f.exists():
                            raise ValueError(rel)
                    elif (f.stat().st_size, f.stat().st_mtime_ns) != (size, mtime_ns):
                        raise ValueError(rel)
                    if (g.stat().st_size, g.stat().st_mtime_ns) != (gsize, gmtime_ns) if g.exists() else gsize is not None:   # the golden moved under it
                        raise ValueError(rel)
                print(f"[box_run] data_overlay files={st['n']} bytes={st['bytes']} (unchanged since the last run: skipped)", flush=True)
                return st["n"], st["bytes"]
        except (OSError, ValueError, KeyError, TypeError):
            pass
    for rel in previous:   # undo the last overlay: back to the golden's file (a hardlink again) or absent
        dst, src = install / rel, golden / rel
        dst.unlink(missing_ok=True)
        if src.is_file():
            dst.parent.mkdir(parents=True, exist_ok=True)
            try:
                os.link(src, dst)
            except OSError:
                shutil.copy2(src, dst)
    changed = []
    if base:
        out = git_bytes("diff", "--name-only", "--no-renames", "-z", f"{base}..{tip}", "--", "data/")
        changed = sorted(p for p in out.decode("utf-8").split("\0") if p.startswith("data/"))
    # also every tracked data file the golden lacks or holds at different bytes (data merged into the base after the golden was seeded:
    # the lane diff alone would leave it stale, e.g. vegetation placement inputs)
    stale = set()
    for ent in git_bytes("ls-tree", "-r", "-z", arm, "--", "data/").decode("utf-8").split("\0"):
        if not ent:
            continue
        meta, rel = ent.split("\t", 1)
        blob_id = meta.split()[2]
        g = golden / rel
        try:
            raw = g.read_bytes()
        except OSError:
            stale.add(rel)
            continue
        if hashlib.sha1(b"blob %d\0" % len(raw) + raw).hexdigest() != blob_id:
            stale.add(rel)
    changed = sorted(set(changed) | stale)
    files = size = 0
    done = []
    batch = None if git_run else console_child.run_console(subprocess.Popen, ["git", "-C", repo, "cat-file", "--batch"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)   # one process, not one `git show` per file (~25 ms each)

    def blob_of(rel):
        if batch is None:
            try:
                return git_bytes("show", f"{arm}:{rel}")
            except subprocess.CalledProcessError:
                return None   # absent at this arm's revision: the arm has no such file
        batch.stdin.write((arm + ":" + rel + chr(10)).encode())
        batch.stdin.flush()
        head = batch.stdout.readline().split()
        if len(head) < 3 or head[1] != b"blob":   # "<name> missing"
            return None
        data = batch.stdout.read(int(head[2]))
        batch.stdout.read(1)
        return data

    for rel in changed:
        dst = install / rel
        blob = blob_of(rel)
        dst.unlink(missing_ok=True)
        if blob is not None:
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(blob)
            if hashlib.sha256(dst.read_bytes()).hexdigest() != hashlib.sha256(blob).hexdigest():   # sha-check each copied file against its source
                raise RuntimeError(f"data overlay sha mismatch after copy: {rel}")
            size += len(blob)
        files += 1
        done.append(rel)
    if batch is not None:
        batch.stdin.close()
        batch.wait()
    for f in lane_data:   # untracked files shipped by the lane: copied from the box store, sha-checked, listed so the next run restores the golden's file
        dst, src = install / f["rel"], Path(store) / f["sha256"]
        if not src.is_file() or _sha256_file(src) != f["sha256"]:
            raise RuntimeError(f"lane data {f['rel']}: store file {src} missing or corrupt (box_run uploads it before the run)")
        dst.unlink(missing_ok=True)
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, dst)
        if _sha256_file(dst) != f["sha256"]:
            raise RuntimeError(f"lane data sha mismatch after copy: {f['rel']}")
        if f["rel"] not in done:
            done.append(f["rel"])
            files += 1
        size += dst.stat().st_size
    listing.write_text(json.dumps(done))
    if key:
        try:
            stamp_path.write_text(json.dumps({"key": key, "n": files, "bytes": size, "files": {
                rel: [*_sig(install / rel), *_sig(golden / rel)] for rel in done}}))
        except OSError:
            stamp_path.unlink(missing_ok=True)
    else:
        stamp_path.unlink(missing_ok=True)
    print(f"[box_run] data_overlay files={files} bytes={size}", flush=True)
    return files, size


REMOTE = r'''#!/bin/bash
# box_run.py remote half: args GPU BRANCH SHA OUTDIR CAP0 ROWS_B64 (rows newline-joined, base64)
set -uo pipefail
#@@CLIENT_TIE@@
GPU=$1; BR=$2; SHA=$3; OUT=$4; mapfile -t ROWS < <(printf %s "$6" | base64 -d); ROWS=("${ROWS[@]%$'\r'}")   # $5 = cap0, $6 = base64 of the rows
echo "[box_run] lane=$BR branch=${7:-$BR} sha=$SHA"
L=/workspace/lanes/$BR; S=$L/src; I=$L/install; GOLD=/workspace/golden-install; MIRROR=/workspace/toolchains/mirror.git
#@@FRESH_FN@@
T0=$(date +%s); tick() { echo "[box_run] stage=$1 secs=$(( $(date +%s) - T0 )) total"; T0=$(date +%s); }
#@@LANE_FLOOR@@
[ -f /workspace/lanes/EVICTIONS.log ] && grep -F " removed $BR " /workspace/lanes/EVICTIONS.log | tail -1 | sed 's/^/[box_run] earlier eviction for this lane: /'
{   # Below the floor, reclaim idle build dirs, oldest first.
  LFLOOR=${MC2_BOX_LANE_FLOOR_GB:-30}; FREE_GB=$(df -BG --output=avail /workspace | tail -1 | tr -dc 0-9)
  if [ "${FREE_GB:-0}" -lt "$LFLOOR" ]; then
    bash /workspace/mc2-box/lane_cleanup.sh evict "$LFLOOR" "$BR"
    FREE_GB=$(df -BG --output=avail /workspace | tail -1 | tr -dc 0-9)
    if [ "${FREE_GB:-0}" -lt "$LFLOOR" ]; then echo "[box_run] BOX_INFRA: ${FREE_GB:-0} GB free on /workspace, floor $LFLOOR GB, nothing evictable (holders listed above): not running lane $BR"; exit 77; fi
  fi
}
#@@END_LANE_FLOOR@@
mkdir -p /workspace/locks $L $OUT
export I OUT S   # free-text rows (sh:/cpu:/gpu:) run in a child bash and use $I (the install) and $OUT (this run's report dir): unexported they were empty and `cd $I` went home
PURPOSE=lane; MERGE_RUN=""
if [ "${MC2_BOX_GATE:-}" = 1 ] || [ "${MC2_BOX_MERGE:-}" = 1 ] || [ "${MC2_IN_GATE:-}" = 1 ]; then
  PURPOSE=merge; MERGE_RUN=/workspace/locks/merge.$$
fi
GOT=""; SB=""; WANTF=""; LWANT=/workspace/locks/$BR.want; trap '[ -n "${TK:-}" ] && rm -f "$TK"; [ -n "${QTK:-}" ] && rm -f "$QTK"; rm -f "$LWANT"; [ -z "$MERGE_RUN" ] || rm -f "$MERGE_RUN"; [ -n "$WANTF" ] && rm -f "$WANTF"; [ -n "$SB" ] && rm -f /workspace/locks/$SB.owner /workspace/locks/$SB.row' EXIT
[ -z "$MERGE_RUN" ] || : > "$MERGE_RUN"
exec 8>$L/.lane.lock; flock 8   # one run per lane at a time: src, install and out are shared (fd 8 is not passed on to rows)
find $L/out -mindepth 1 -maxdepth 1 -type d -mmin +${MC2_BOX_OUT_KEEP_MIN:-720} -not -path "$(dirname $OUT)" -not -path "$OUT" -exec rm -rf {} + 2>/dev/null   # this lane's report dirs older than 12 h (copied back to the PC already)
#@@DISK_GUARD@@
FREE_GB=$(df -BG --output=avail /workspace | tail -1 | tr -dc 0-9)
if [ "${FREE_GB:-0}" -lt "${MC2_BOX_MIN_FREE_GB:-15}" ]; then echo "[box_run] BOX_INFRA: ${FREE_GB:-0} GB free on /workspace, floor ${MC2_BOX_MIN_FREE_GB:-15} GB: not starting a build"; exit 77; fi
#@@END_DISK_GUARD@@
[ -f /workspace/locks/cores.env ] && . /workspace/locks/cores.env   # the one core map (BUILD_CPUS, GPU<n>_CPUS)
if ! /workspace/bin/box-health --for "$PURPOSE" --rows 0 > "$OUT/health.json"; then
  echo "[box_run] BOX_INFRA: $PURPOSE admission failed"
  python3 -c 'import json,sys; print(*json.load(sys.stdin)["problems"], sep="\n")' < "$OUT/health.json"
  exit 77
fi
rm -f "$OUT"/rows.tsv "$OUT"/fingerprints.tsv   # both are append-only: a stale PASS from an earlier run at this sha must never come back
printf '%s\n' "${ROWS[@]}" > "$OUT/requested.tsv"
BCPUS=${BUILD_CPUS:-}   # builds: the dedicated BUILD_CPUS of cores.env at nice 19, BUILDS at a time (bq_acquire), no GPU lock held (the lock only wraps game rows). No default: a map sized from nproc was the bug (nproc 64, quota 30.72)
[ -n "$BCPUS" ] || { echo "[box_run] BOX_INFRA: /workspace/locks/cores.env has no BUILD_CPUS (deploy: py -3 tools/box_run.py --deploy-box)"; exit 77; }
BUILD_J=$(bq_j "$PURPOSE")
export BQ BR BUILDS BUILD_J
export -f bq_acquire bq_release bq_scan bq_alive bq_now bq_waiting_line bq_stalled
export GIT_LFS_SKIP_SMUDGE=1
# source: bundle was fetched into the mirror as refs/lanes/$BR by the Windows half
git -C $MIRROR worktree prune 2>/dev/null   # an evicted lane dir leaves a dangling worktree record that blocks `worktree add`
if [ -e $S/.git ]; then git -C $S checkout -q -f --detach $SHA; else git -C $MIRROR worktree add -q -f --detach $S $SHA; fi
[ -e $S/.git ] && [ "$(git -C $S rev-parse HEAD 2>/dev/null)" = "$SHA" ] || { echo "[box_run] BOX_INFRA: could not provision the lane source at $SHA ($S; was the lane dir evicted?)"; exit 77; }   # never a silent exit 0 with nothing run
tick source
SOURCE_ONLY=1
for r in "${ROWS[@]}"; do
  case $r in lint|cpu:*) ;; *) SOURCE_ONLY=""; break;; esac
done
cd $S
build_install() {
#@@BUILD_SEM_USE@@
# build: shared ccache keyed without the directory so every lane hits the same objects
export CCACHE_BASEDIR=/workspace CCACHE_NOHASHDIR=1 CCACHE_SLOPPINESS=time_macros
cd $S
# MC2_IMGUI=ON: without it GuiRuntime is compiled out and every front-end screen renders black on the box (imgui_vk_ready=0); a tree configured before this reconfigures once.
grep -q "^MC2_IMGUI:BOOL=ON" build64-ninja/CMakeCache.txt 2>/dev/null || rm -f build64-ninja/build.ninja
[ -f build64-ninja/build.ninja ] || nice -n 19 taskset -c "$BCPUS" cmake -S . -B build64-ninja -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
 -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 -DCMAKE_CXX_FLAGS=-stdlib=libc++ -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld \
 -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache -DMC2_IMGUI=ON \
 -DVulkan_INCLUDE_DIR=/workspace/toolchains/vulkan/include -DMC2_DXC=/workspace/toolchains/dxc/bin/dxc -DMC2_SLANGC=/workspace/toolchains/slang/bin/slangc -DMC2_SPIRV_OPT=/workspace/toolchains/gfxr-1.4.350.0/bin/spirv-opt > $OUT/configure.log 2>&1 || { tail -20 $OUT/configure.log; exit 4; }
rm -f $OUT/.stalled; : > $OUT/build.log; bq_guard $OUT/build.log $OUT/.stalled & WD=$!
nice -n 19 taskset -c "$BCPUS" ninja -C build64-ninja -j$BUILD_J mc2 > $OUT/build.log 2>&1; rc=$?; bq_unguard; bq_release; tail -2 $OUT/build.log
[ -s $OUT/.stalled ] && exit 79   # STALLED already printed by bq_guard
[ $rc = 0 ] || { echo "[box_run] BUILD FAILED rc=$rc (log: $OUT/build.log)"; exit 5; }
tick build
# install: link the big immutable data from the golden install, copy everything else, then deploy the lane build over it
if [ ! -d $I ]; then
  mkdir -p $I; cp -al $GOLD/data $I/ 2>/dev/null; rm -rf $I/data/missions $I/data/terrain_layers
  cp -a $GOLD/data/missions $I/data/ 2>/dev/null; [ -d $GOLD/data/terrain_layers ] && cp -a $GOLD/data/terrain_layers $I/data/
  for f in $GOLD/*; do b=$(basename $f); [ "$b" = data ] && continue; case $b in *.fst) cp -al $f $I/;; *) cp -a $f $I/;; esac; done
  # shared cooked model cache: content-addressed model-*.mci files, hardlinked from the pool (a new lane costs no cache bytes and starts warm)
  [ -d /workspace/cache-pool/content-model ] && { mkdir -p $I/cache/content-model; cp -aln /workspace/cache-pool/content-model/. $I/cache/content-model/ 2>/dev/null; }
fi
(
  flock -s 7
  if [ -f "$GOLD/.data-revision" ] && ! cmp -s "$GOLD/.data-revision" "$I/.data-revision"; then
    # Replace linked files, never write through an existing hardlink.
    while IFS= read -r rel; do
      mkdir -p "$I/$(dirname "$rel")" || exit
      case "$rel" in
        data/missions/*|data/terrain_layers/*|assets/*) cp --remove-destination "$GOLD/$rel" "$I/$rel" ;;
        *) ln -f "$GOLD/$rel" "$I/$rel" ;;
      esac || exit
    done < "$GOLD/.data-revision"
    cp "$GOLD/.data-revision" "$I/.data-revision"
  fi
  # declared intentional assets are linked whatever the golden revision list says (the capture asset guard requires them)
  python3 -c 'import json,sys; print("\n".join(json.load(open(sys.argv[1]))))' "$S/scripts/intentional-asset-changes.json" 2>/dev/null | while IFS= read -r rel; do
    [ -f "$GOLD/$rel" ] || continue
    mkdir -p "$I/$(dirname "$rel")" || exit
    case "$rel" in
      data/missions/*|data/terrain_layers/*|assets/*) cp --remove-destination "$GOLD/$rel" "$I/$rel" ;;
      *) ln -f "$GOLD/$rel" "$I/$rel" ;;
    esac || exit
  done
) 7>/workspace/locks/golden-data.lock || { echo "[box_run] DEPLOY FAILED: golden data refresh"; exit 6; }
# a lane install is reused across golden revisions: drop its loose simulation-input files the golden no longer carries (the refresh above only adds)
# the previous data overlay's own files stay: apply_data_overlay decides (stamp check, else restore and rewrite) whether they are current
declare -A OVL=(); while IFS= read -r r; do [ -n "$r" ] && OVL[$r]=1; done < <(python3 -c 'import json,sys; print(chr(10).join(json.load(open(sys.argv[1]))))' "$I/.data_overlay.json" 2>/dev/null)
for t in data/tgl data/objects data/effects data/missions data/warriors; do
  [ -d "$I/$t" ] && (cd "$I" && find "$t" -type f -print0) | while IFS= read -r -d '' f; do [ -e "$GOLD/$f" ] || [ -n "${OVL[$f]:-}" ] || rm -f -- "$I/$f"; done
done
# deploy_payload.py is Windows-shaped (SDL2.dll, the Windows game exe); on Linux the lane build is the binary plus its shaders
# hardlink, not copy: 330 MB per lane. The linker (lld) writes a new file and renames it over build64-ninja/mc2, so the install keeps the exe it was given; cp is the fallback
rm -f $I/mc2; { ln -f build64-ninja/mc2 $I/mc2 2>/dev/null || cp -f build64-ninja/mc2 $I/mc2; } && chmod +x $I/mc2 || { echo "[box_run] DEPLOY FAILED"; exit 6; }
# optional payload: only what THIS tree built (a lane without crashpad has no crashpad_handler; deploy must never require it)
for opt in crashpad_handler; do [ -f build64-ninja/$opt ] && { rm -f $I/$opt; { ln -f build64-ninja/$opt $I/$opt 2>/dev/null || cp -f build64-ninja/$opt $I/$opt; } && chmod +x $I/$opt || { echo "[box_run] DEPLOY FAILED: $opt"; exit 6; }; }; done
mkdir -p $I/shaders && cp -a $S/shaders/. $I/shaders/ && cp -a build64-ninja/shaders/. $I/shaders/ || { echo "[box_run] DEPLOY FAILED: shaders"; exit 6; }
# Use the tip's tooling for both arms, including when the before revision predates it.
git -C $S checkout -q -f --detach $SHA || exit 6
# data overlay: the arm's own tracked data/ changes (lane diff vs the base) go over the golden's data, before the manifest hashes them
python3 -c 'from tools.box_run import apply_data_overlay; import sys; apply_data_overlay(".", *sys.argv[1:4], sys.argv[4], "/workspace/golden-install", "/workspace/lane-data")' "$OVL_BASE" "$SHA" "$BUILD_SHA" "$I" || { echo "[box_run] DEPLOY FAILED: data overlay"; exit 6; }
PYTHONPATH=scripts python3 - "$I" <<'PY' || { echo "[box_run] DEPLOY FAILED: Magic AI profile"; exit 6; }
import shutil
import sys
from pathlib import Path
from deploy_payload import magic_brain_payload

install = Path(sys.argv[1])
for source, relative, _ in magic_brain_payload(Path.cwd(), install):
    target = install / relative
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)
PY
# The game truncates these caches in place (see GAME_REWRITTEN_DATA in ab.py).
# Break links after restoring overlays, including in already-warm installs.
while IFS= read -r -d '' cache; do
  cp -p "$cache" "$cache.new.$$" && mv -f "$cache.new.$$" "$cache" ||
    { echo "[box_run] DEPLOY FAILED: cannot isolate $cache"; exit 6; }
done < <(find "$I/data/textures" "$I/data/tgl" -type f -links +1 \( -iname '*.lst' -o -iname '*.txm' -o -iname '*.agl' \) -print0)
python3 -c 'from tools.box_run import write_payload_manifest; import sys; write_payload_manifest(sys.argv[1], sys.argv[2])' "$I" "$BUILD_SHA" || { echo "[box_run] DEPLOY FAILED: manifest"; exit 6; }
mkdir -p "$I/saved_bookmarks"
for bookmark in mc2_01_saved_205644 mc2_10_saved_204523; do
  cp "$S/tests/visual/bookmarks/$bookmark.json" "$I/saved_bookmarks/$bookmark.json" || exit 6
done
}
AB_BEFORE=""
for row in "${ROWS[@]}"; do case $row in ab:*) abr=${row#ab:}; abr=${abr%%@*}; abr=${abr%%=*}; AB_BEFORE=$(git rev-parse --verify "$abr^{commit}") || exit 6;; esac; done
[ -z "$AB_BEFORE" ] || git merge-base --is-ancestor "$AB_BEFORE" "$SHA" || { echo "[box_run] AB REFUSED: before is not an ancestor of tip"; exit 6; }
BUILD_SHA=${AB_BEFORE:-$SHA}
OVL_BASE=${AB_BEFORE:-$(git merge-base "$SHA" refs/heads/claude/nifty-mendeleev 2>/dev/null)}   # no nifty ref on the mirror: base empty, overlay files=0
[ -n "$OVL_BASE" ] || echo "[box_run] data_overlay: no base ref (mirror lacks claude/nifty-mendeleev); only an ab: row names one"
if [ -z "$SOURCE_ONLY" ]; then
  [ -d "$GOLD" ] || { echo "[box_run] no golden install: run 'py -3 tools/box_run.py --seed' once"; exit 3; }
  git checkout -q -f --detach "$BUILD_SHA" || exit 6
  build_install
fi
tick install
export INSTALL=$I OUT
# Busy 4K captures ran at ~2.4 fps. Completed poses still exit early.
export MC2_CAPTURE_MIN_FPS=${MC2_CAPTURE_MIN_FPS:-2}
export TMPDIR=$L/tmp; mkdir -p $TMPDIR
grc() { nice -n 19 taskset -c "$BCPUS" "$@" 8>&- 16>&-; }   # CPU rows (build, unit, cpu:, sh:): BUILD_CPUS, no GPU lock
#@@GPU_LOCK_LIB@@
gl_prefix() { GLP=(taskset -c "$CORE" xvfb-run -a -s "-screen 0 1920x1080x24"); }   # one core per run (CORE comes from the slot just taken); -a: a free display per run
gr() { gl_run "$@"; }   # ONE game launch: holds the GPU lock only for this command (see the GPU lock library above)
# CPU rows first, then game rows: the GPU lock is only ever held around ONE game launch (take_lock before, drop_lock right after; owner 2026-12-08)
# determinism:* and saveload* run the engine with --headless (no window, no device: gameos_graphics.cpp), so they are CPU rows too (r7 finding 3)
CR=(); GR=(); for r in "${ROWS[@]}"; do case $r in build|unit|unit-san|lint|cpu:*|sh:*|bm:*|determinism:*|saveload*|scripted-moves) CR+=("$r");; *) GR+=("$r");; esac; done; ROWS=("${CR[@]}" "${GR[@]}")
grh() { nice -n 19 taskset -c "$BCPUS" xvfb-run -a -s "-screen 0 640x480x24" "$@" 9>&- 8>&- 16>&-; }   # headless engine rows: build cores, no GPU lock, private xvfb (SDL init only)
RES=0
FPPY='import sys, json, os
sys.path.insert(0, "tools")
import sim_determinism as sd
fp = sd.data_fingerprint(sys.argv[1])
p = sd.baseline_path(sys.argv[2])
want = json.load(open(p))["data_fingerprint"]["digest"] if os.path.exists(p) else None
print("digest=%s stock=%s baseline=%s problems=%d" % (fp["digest"], fp["stock_digest"], want, len(fp["problems"])))
sys.exit(7 if want and want != fp["digest"] else 0)'
valsum_row() {   # valsum: 2 modes x 2 bookmarks = 4 game launches, each under its own GPU lock; counting the findings holds nothing
  local V=/workspace/toolchains/vvl-1.4.350.0/explicit_layer.d bad=0 m b d e h
  [ -d $V ] && export VK_LAYER_PATH=$V
  : > $OUT/valsum.txt; pushd "$S" > /dev/null || return 9
  for m in sync best-practices; do for b in mc2_01_saved_205644 mc2_10_saved_204523; do
    d=$OUT/val_${m}_$b
    GL_LABEL="valsum:$m:$b"; take_lock
    gr env "MC2_SMOKE_ARTIFACT_ROOT=$OUT/smokes/valsum" python3 tools/visual_verify/capture.py --install "$I" --bookmarks $b --duration 300 --env-declare MC2_VULKAN_VALIDATION=$m --out $d > $d.cap.log 2>&1
    drop_lock
    grep -rah 'VK_VALIDATION v1' $d > $d.vkv; e=$(grep -c severity=error $d.vkv); h=$(grep -c SYNC-HAZARD $d.vkv)
    grep -aq 'id=layer_enabled' $d.vkv || { echo "[valsum] layer not live: $m $b"; bad=1; }
    [ "$e" = 0 ] && [ "$h" = 0 ] || bad=1
    { echo "=== $m $b total=$(wc -l < $d.vkv) err=$e hazard=$h"; sed -E 's/.*severity=([a-z]+) id=([^ ]+).*/\1 \2/' $d.vkv | sort | uniq -c | sort -rn | head -40; } | tee -a $OUT/valsum.txt
  done; done
  popd > /dev/null; return $bad
}
RIDX=0
for row in "${ROWS[@]}"; do
  if [ -n "${BOX_JOB:-}" ] && [ "$RIDX" != 0 ]; then
    checkpoint "$OUT" "$BOX_JOB" "$RIDX" || exit 77
  fi
  RIDX=$((RIDX+1))
  if [[ "$row" =~ ^mission-load:mc2_[a-z0-9]+(,mc2_[a-z0-9]+){0,3}$ ]]; then
    IFS=, read -ra missions <<< "${row#mission-load:}"
    pids=()
    for gpu in "${!missions[@]}"; do
      (
        trap '[ -z "$SB" ] || rm -f "/workspace/locks/$SB.owner" "/workspace/locks/$SB.row"' EXIT
        GPU=$gpu; MC2_GPU_STRICT=1; MC2_BOX_GATE=1; EXCL=1
        mission=${missions[$gpu]}
        arm=$(fresh "$OUT/load-$mission")
        install=$(fresh "$L/tmp/load-$mission")
        mkdir -p "$arm"
        mkdir -p "$install"
        for file in "$I"/*; do
          case "${file##*/}" in
            data|shaders|*.fst) ln -s "$file" "$install/" ;;
            mc2) ln "$file" "$install/" ;;
            *) cp -a "$file" "$install/" ;;
          esac || exit 77
        done
        uuid=$(nvidia-smi --query-gpu=uuid --format=csv,noheader -i "$gpu") || exit 77
        GL_LABEL="mission-load:$mission"; take_lock   # the install above is built; the lock covers the run only
        gr timeout -k 30 660 env "MC2_VK_DEVICE=NVIDIA@${uuid#GPU-}" "MC2_SMOKE_ARTIFACT_ROOT=$arm" \
          "MC2_HOST_LEASE_PATH=$arm/host_game_lease.json" \
          python3 scripts/run_smoke.py --duration 0 --mission "$mission" --keep-logs \
          --exe "$install/mc2" --wait-timeout 600 > "$OUT/load-$mission.log" 2>&1; mlrc=$?
        drop_lock
        exit $mlrc
      ) &
      pids+=("$!")
    done
    rc=0
    for pid in "${pids[@]}"; do wait "$pid" || rc=$?; done
    printf '%s\t%s\n' "$row" "$rc" >> "$OUT/rows.tsv"
    [ "$rc" = 0 ] || RES=1
    continue
  fi
  case $row in ab:*)
    ABOUT=$(fresh "$OUT/ab")
    marks=mc2_01_saved_205644,mc2_10_saved_204523,mc2_01_ab_lowoblique,mc2_10_ab_night_lowoblique; abres=""
    case $row in *@*x*) w=${row##*@}; abres="--env-declare MC2_WIDTH=${w%x*} --env-declare MC2_HEIGHT=${w#*x}";; esac
    case $row in *=*) marks=${row#*=}; marks=${marks%%@*};; esac
    EXCL=1   # perf and A/B launches take every slot of one GPU; each launch queues for it separately (owner 2026-12-08)
    GL_LABEL="$row:capture-before"; take_lock
    gr timeout -k 30 1500 python3 tools/visual_verify/capture.py --install "$I" --bookmarks "$marks" $abres --out "$ABOUT/a" > "$OUT/ab_before.log" 2>&1; rc=$?
    drop_lock
    GL_LABEL="$row:gpu-passes-before"; take_lock   # re-queued, preferring the same GPU
    gr timeout -k 30 1500 python3 tools/box_gpu_passes.py run --install "$I" --out "$ABOUT" --not-measured-ok --name gpu_passes_base --ref-commit "$AB_BEFORE" > "$OUT/ab_gpu_base.log" 2>&1; gprc=$?   # its own fresh log dir
    drop_lock
    BUILD_SHA=$SHA; build_install   # no GPU lock is held while the tip builds
    if [ "$rc" = 0 ]; then
      GL_LABEL="$row:capture-after"; take_lock
      gr timeout -k 30 1500 python3 tools/visual_verify/capture.py --install "$I" --bookmarks "$marks" $abres --out "$ABOUT/b" > "$OUT/ab_after.log" 2>&1; rc=$?
      drop_lock
      GL_LABEL="$row:gpu-passes-after"; take_lock
      gr timeout -k 30 1500 python3 tools/box_gpu_passes.py run --install "$I" --out "$ABOUT" --not-measured-ok --name gpu_passes_tip --ref-commit "$SHA" > "$OUT/ab_gpu_tip.log" 2>&1; gprc2=$?; [ "$gprc" = 0 ] && gprc=$gprc2
      drop_lock
      if [ "$rc" = 0 ]; then
        grc python3 tools/visual_verify/ab.py --compare-only "$ABOUT/a" "$ABOUT/b" --allow-data-delta --out-root "$ABOUT/compare" > "$OUT/ab_compare.log" 2>&1; rc=$?
      fi
    fi
    printf "%s\t%s\n" "$row" "$rc" >> "$OUT/rows.tsv"
    echo "[box_run] row=$row rc=$rc out=$ABOUT"
    if [ -f "$ABOUT/gpu_passes_base.json" ] && [ -f "$ABOUT/gpu_passes_tip.json" ]; then   # jsons next to rows.tsv, ratios in the run output
      cp "$ABOUT/gpu_passes_base.json" "$ABOUT/gpu_passes_tip.json" "$OUT/"
      grc python3 tools/box_gpu_passes.py compare "$OUT/gpu_passes_base.json" "$OUT/gpu_passes_tip.json" --out "$OUT/gpu_passes_ab.txt"
    else echo "[box_run] gpu-passes A/B: NOT MEASURED (a pass run did not finish; see ab_gpu_base.log / ab_gpu_tip.log)"; fi
    printf "%s\t%s\n" "ab-gpu-passes" "${gprc:-1}" >> "$OUT/rows.tsv"; [ "${gprc:-1}" = 0 ] || RES=1
    [ "$rc" = 0 ] || RES=1
    continue ;;
  esac
  name=$(printf %s "$row" | tr -c 'A-Za-z0-9._-' _); case $row in sh:*|cpu:*|gpu:*|bm:*) name=row$RIDX-$(printf %s "$row" | cksum | cut -d' ' -f1);; esac; echo "[box_run] row=$row"   # free-text rows: index + hash, never the row text (File name too long)
  EXCL=${MC2_BOX_GATE:+1}; GL_ROWCAP=""; case $row in ab:*|gpu-passes|nvprof:*) EXCL=1;; esac   # perf rows hold every slot of a GPU, but only for their own launch
  case $row in syncval:gpuav) GL_ROWCAP=1200;; esac   # duration + 900 s grace + cold cache: the one row whose single launch is longer than the default cap
  case $row in
    toy:*) PRE="ninja -C build64-ninja -j$BUILD_J mc2_toy_scene && cp -f build64-ninja/tools/toy_scene/mc2_toy_scene $I/" ;;
    scene:*) PRE="ninja -C build64-ninja -j$BUILD_J mc2_toy_scene && cp -f build64-ninja/tools/toy_scene/mc2_toy_scene $I/" ;;
    toyfx:*) PRE="ninja -C build64-ninja -j$BUILD_J mc2_toy_scene && cp -f build64-ninja/tools/toy_scene/mc2_toy_scene $I/" ;;
    syncval:canary) PRE="git apply tests/syncval/canary_producer_handoff_barrier.patch && { ninja -C build64-ninja -j${BUILD_J:-16} mc2 > $OUT/canary_build.log 2>&1; b=\$?; git checkout -q -- GameOS/gameos/vk_native_producers.cpp; [ \$b = 0 ] || exit 9; [ build64-ninja/mc2 -ef $I/mc2 ] || cp -f --remove-destination build64-ninja/mc2 $I/mc2; }" ;;
    *) PRE="" ;;
  esac
  case $row in build|unit|unit-san|lint|cpu:*|sh:*|bm:*) RUN=grc;; determinism:*|saveload*|scripted-moves) RUN=grh;; *) RUN=gr;; esac
  if [ -n "$PRE" ]; then   # a build the row needs: CPU cores, no GPU lock (it used to run inside the hold); it is a ninja build, so it takes a build ticket like every other build
    bq_acquire
    grc timeout -k 30 1800 bash -c 'cd "$1" && eval "$2"' _ "$S" "$PRE" > $OUT/$name.pre.log 2>&1; prerc=$?; bq_release
    [ $prerc = 0 ] || { echo "[box_run] row=$row PRE-BUILD FAILED rc=$prerc (see $name.pre.log)"; printf "%s\t%s\n" "$row" "$prerc" >> $OUT/rows.tsv; RES=1; continue; }
  fi
  [ "$RUN" = gr ] && [ "$row" != valsum ] && { GL_LABEL=$row; take_lock; }   # taken right before the launch, dropped right after it (below)
  case $row in unit-san) TMO=3000;; unit) TMO=1200;; lint) TMO=3600;; smoke*|screen:*) TMO=600;; capture:*) TMO=1500;; seq:*) TMO=900;; gpu-passes) TMO=1500;; valsum) TMO=3000;; determinism:*|saveload*) TMO=900;; *) TMO=1800;; esac   # a hung row must not hold a GPU or the lane
  case $row in
    smoke-lite)  QS=""; [ -n "$EXCL" ] && [ "$GOT" = "${GATE_GPU:-0}" ] && [ -x /workspace/bin/quiet-slot ] && QS="/workspace/bin/quiet-slot --gpu ${GATE_GPU:-0} --"   # gate GPU: pause and drain the idle filler first (its mc2 jobs are foreign engines that hold the game lease)
                 cmd="$QS python3 scripts/run_smoke.py --lite --keep-logs --exe $I/mc2" ;;
    smoke-tier1) cmd="python3 scripts/run_smoke.py --tier tier1 --keep-logs --exe $I/mc2" ;;
    screen:*)    sc=${row#screen:}; cmd="python3 scripts/screen_shot.py --screen $sc --exe $I/mc2 --out-dir $(fresh $OUT/$name)" ;;
    bm:*)        bmn=${row#bm:}; bmb=${bmn#*=}; bmn=${bmn%%=*}; cmd="mkdir -p tests/visual/bookmarks && printf %s '$bmb' | base64 -d > tests/visual/bookmarks/$bmn.json" ;;   # an owner bookmark file shipped from the PC with the row
    capture:*)   rw=""; rr=${row}; case $rr in *@*x*) w=${rr##*@}; rr=${rr%@*}; rw="--env-declare MC2_WIDTH=${w%x*} --env-declare MC2_HEIGHT=${w#*x}";; esac
                 IFS=: read -r _ m b cev <<< "$rr"; for kv in ${cev//+/ }; do rw="$rw --env-declare $kv"; done   # optional 4th field NAME=VALUE[+NAME=VALUE]
                 cmd="python3 scripts/run_visual_capture.py --mission $m --bookmarks tests/visual/bookmarks/$b.json --exe $I/mc2 --classic-assets $rw --out-dir $(fresh $OUT/$name)" ;;
    seq:*)       rw=""; rr=${row}; case $rr in *@*x*) w=${rr##*@}; rr=${rr%@*}; rw="--size $w";; esac
                 IFS=: read -r _ m b sn sp <<< "$rr"; sq="--frames ${sn:-30}"; [ -z "$sp" ] || sq="$sq --drot ${sp%%,*}"; case $sp in *,*) sq="$sq --dpos ${sp#*,}";; esac
                 cmd="python3 scripts/run_frame_sequence.py --mission $m --bookmarks tests/visual/bookmarks/$b.json --exe $I/mc2 --classic-assets $sq $rw --out-dir $(fresh $OUT/$name)" ;;
    determinism:*) m=${row#*:}; extra=""; ae=""; case $m in *:audit) m=${m%:audit}; ae="MC2_SIM_OVERLAP_AUDIT=12";; esac   # :audit = R0 overlap-audit arm: level 2 (render-owns fence) + 10 ms jitter; any [SIM_OVERLAP v1] VIOLATION line fails the row
                   [ "$m" = mc2_24 ] && extra="--ticks 2600"   # mc2_24: the finale spawns infantry after tick 2404 (as the PC gate)
                   cmd="$ae python3 tools/sim_determinism.py check $m --install $I --headless-both $extra --out $(fresh $OUT/$name)" ;;
    saveload*)   m=${row#saveload}; m=${m#:}; m=${m:-mc2_01}   # headless: a gate GPU has no present-capable surface; the save bytes equal the windowed ones
                 cmd="python3 tools/saveload_roundtrip.py check --mission $m --install $I --mask tools/save_noise_mask.json --first-save-only --headless --out $(fresh $OUT/$name) --save-dir $(fresh $OUT/$name.savegame)" ;;
    unit)        # doctest tier (tests/unit): its own configure with the box clang toolchain (a bare cmake finds no default compiler: "CMAKE_CXX_COMPILER not set")
                 cmd="grep -q '^CMAKE_HOME_DIRECTORY:INTERNAL=/' build64-tests/CMakeCache.txt 2>/dev/null || rm -rf build64-tests; cmake -S \$PWD/tests/unit -B \$PWD/build64-tests -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 -DCMAKE_CXX_FLAGS=-stdlib=libc++ -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache && nice -n 19 ninja -C build64-tests -j$BUILD_J -k 0 mc2_tests && cd build64-tests && { ./mc2_tests --no-breaks --test-case-exclude=\"\$(grep -v '^#' ../tests/unit/box_exclude.txt | sed 's/ *#.*//' | paste -sd,)\" -r=xml -o=unit.xml > unit_out.txt 2>&1; python3 ../tools/box/unit_report.py unit.xml unit_out.txt; }" ;;   # verdict = doctest XML (should_fail controls are counted as controls, never as red)
                 # cwd = the build dir: cmake emits sources relative to it, so a __FILE__-relative test finds its files only from there.
                 # tests/unit/box_exclude.txt: the cases that are data- or ABI-dependent on this box, each with its reason (tracked, not a ratchet row)
    lint)        cmd="python3 tools/lane_merge.py --lint HEAD --base claude/nifty-mendeleev" ;;   # sync_nifty provisions this ref
    scripted-moves) TMO=3600; cmd="ninja -C build64-ninja -j$BUILD_J mc2_scripted_moves && cp -f build64-ninja/mc2_scripted_moves $I/mc2_scripted_moves && python3 tools/play_mission.py --install $I --batch issue-10" ;;
    unit-san)    # same doctest tier under clang ASan+UBSan in its OWN tree (build64-tests-san); UBSan recovers (all findings listed) and is counted from log_path files
                 SANF="-fsanitize=address,undefined -fno-sanitize=vptr -fsanitize-recover=address -fno-omit-frame-pointer"   # vptr off: the harness links stub subsets of the engine, so typeinfo for Mover/Appearance is never emitted and a vptr check only fails the link
                 cmd="cmake -S tests/unit -B build64-tests-san -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 -DCMAKE_CXX_FLAGS='-stdlib=libc++ $SANF' -DCMAKE_C_FLAGS='$SANF' -DCMAKE_EXE_LINKER_FLAGS='-fuse-ld=lld $SANF' -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache && nice -n 19 ninja -C build64-tests-san -j$BUILD_J -k 0 mc2_tests && cd build64-tests-san && rm -f \$OUT/ubsan.* \$OUT/asan.* && ASAN_OPTIONS=detect_leaks=0:halt_on_error=0:log_path=\$OUT/asan UBSAN_OPTIONS=print_stacktrace=1:log_path=\$OUT/ubsan ./mc2_tests --no-breaks; rc=\$?; n=\$(cat \$OUT/ubsan.* 2>/dev/null | grep -c 'runtime error'); a=\$(cat \$OUT/asan.* 2>/dev/null | grep -c 'ERROR: AddressSanitizer'); echo \"[san] rc=\$rc ubsan_findings=\$n asan_findings=\$a\"; [ \$rc = 0 ] && [ \$n = 0 ] && [ \$a = 0 ]" ;;
    gpu-passes)  cmd="python3 tools/box_gpu_passes.py run --install $I --out $OUT --name gpu_passes; rc=\$?; cat $OUT/gpu_passes.txt 2>/dev/null; exit \$rc" ;;   # fixed poses (mc2_01 day, mc2_10 night, mc2_24 battle) off-screen; its own fresh log dir; table in this row's log + $OUT/gpu_passes.json
    nvprof:*)
      if [[ $row =~ ^nvprof:(mc2_[0-9]{2})(:([A-Za-z0-9_][A-Za-z0-9_.-]*))?$ ]]; then
        mark=""
        [ -z "${BASH_REMATCH[3]}" ] || mark="--bookmark ${BASH_REMATCH[3]}"
        cmd="python3 tools/box_gpu_passes.py nvprof --install $I --out $(fresh "$OUT/$name") --mission ${BASH_REMATCH[1]} $mark --gpu-index $GPU"
      else
        cmd="echo 'Expected nvprof:<mission>[:<bookmark-stem>]'; exit 2"
      fi ;;
    build)       cmd="true" ;;   # build-only: the build/install above already ran with no GPU lock; this row just records it
    toy:*)       # toy:<day|dusk|night>[:<low|cinematic|mid|high|yaw,elev,dist>]: one picture from the standalone toy scene (no mission load); the PNG lands in the run's report dir
                 IFS=: read -r _ tp tc <<< "$row"; tc=${tc:-low}
                 cmd="cd $I && ./mc2_toy_scene --capture $OUT/toy_${tp}_$(printf %s "$tc" | tr -c 'A-Za-z0-9' _).png --preset $tp --camera $tc" ;;
    scene:*)     # scene:<patch|nightlamp|shoreline|detail>[:<camera|->[:<preset|->[:<extra toy args, '+' for spaces>]]]: one picture from a toy scene
                 # (e.g. scene:nightlamp:lamp-grazing:night:--time+4  scene:shoreline:shore-grazing:day:--phase+3). The stdout (timings, lamp diagnostics) goes to $OUT/scene_<tag>.log too.
                 IFS=: read -r _ sn sc sp sx <<< "$row"; sc=${sc:--}; sp=${sp:--}
                 sargs=""; [ "$sc" = - ] || sargs="$sargs --camera $sc"; [ "$sp" = - ] || sargs="$sargs --preset $sp"; sargs="$sargs ${sx//+/ }"
                 stag=$(printf %s "${sn}_${sc}_${sp}_${sx}" | tr -c 'A-Za-z0-9' _)
                 cmd="cd $I && ./mc2_toy_scene --scene $sn --capture $OUT/scene_${stag}.png $sargs 2>&1 | tee $OUT/scene_${stag}.log; test \${PIPESTATUS[0]} -eq 0" ;;
    toyfx:*)     # toyfx:<fx list|all>[:<presets, comma>[:<WxH, comma>[:<strip frames>]]]: the toy FX look sheets (docs/toy-fx-loop.md): one PNG per preset x camera x resolution,
                 # contact.png and a motion strip, all under $OUT/toyfx. e.g. toyfx:laser,pulse:day,night:1920x1080,4096x2160:8
                 IFS=: read -r _ fxl fxp fxr fxs <<< "$row"
                 cmd="python3 tools/toy_scene/fx_sheet.py --exe $I/mc2_toy_scene --cwd $I --out $OUT/toyfx --fx ${fxl:-all} --presets ${fxp:-day,night} --res ${fxr:-1920x1080} --strip ${fxs:-0}" ;;
    sh:*)        cmd="trap bq_release EXIT; ${row#*:}" ;;
    cpu:*)       cmd="${row#*:}" ;;   # CPU-only command: no GPU lock
    gpu:*)       cmd="${row#gpu:}" ;;   # arbitrary command that runs the game: takes the lock
    syncval*)    # SYNCVAL row type: Khronos sync validation as a standing gate. syncval (= tier1) | syncval:aa_off | :aa_fxaa | :aa_cmaa | :cold_bake | :nowater | :canary
                 # Every arm fails on any SYNC-HAZARD / severity=error line (run_smoke's vk_validation grade, MC2_VULKAN_VALIDATION=sync, layer_enabled required).
                 # :canary is the deliberate-bug row: it applies tests/syncval/canary_producer_handoff_barrier.patch, rebuilds, and PASSES only if the hazard is reported.
                 arm=${row#syncval}; arm=${arm#:}; arm=${arm:-tier1}; sv="MC2_VULKAN_VALIDATION=sync"
                 # Newer Khronos layer, side by side (the system layer is 1.3.275: no VK_EXT_layer_settings, no syncval extra properties, a semaphore-timeout false positive). Only these rows see it.
                 VVL=/workspace/toolchains/vvl-1.4.350.0/explicit_layer.d; vlp=""; [ -d $VVL ] && vlp="VK_LAYER_PATH=$VVL"; sv="$sv $vlp"
                 case $arm in
                   tier1)     cmd="$sv python3 scripts/run_smoke.py --tier tier1 --keep-logs --exe $I/mc2" ;;
                   aa_off)    cmd="$sv MC2_OPTIONS_OVERRIDE=SpatialAA=0 python3 scripts/run_smoke.py --lite --keep-logs --exe $I/mc2" ;;
                   aa_fxaa)   cmd="$sv MC2_OPTIONS_OVERRIDE=SpatialAA=2 python3 scripts/run_smoke.py --lite --keep-logs --exe $I/mc2" ;;
                   aa_cmaa)   cmd="$sv MC2_OPTIONS_OVERRIDE=SpatialAA=3 python3 scripts/run_smoke.py --lite --keep-logs --exe $I/mc2" ;;
                   cold_bake) rm -rf $OUT/coldhome; mkdir -p $OUT/coldhome   # a fresh $HOME is a fresh user dir, so no <userdir>/cache/shadow: the bake runs cold
                              cmd="$sv HOME=$OUT/coldhome XDG_CONFIG_HOME=$OUT/coldhome python3 scripts/run_smoke.py --lite --keep-logs --exe $I/mc2" ;;
                   imgui|resize) # direct launch (run_smoke does not pass MC2_IMGUI_* through and cannot resize); graded here: layer_enabled present, zero severity=error
                              envx=""; wm=""
                              [ $arm = imgui ] && envx="MC2_IMGUI_DEMO=1"
                              [ $arm = resize ] && { command -v xdotool >/dev/null || apt-get install -y -qq xdotool >/dev/null 2>&1; wm='( sleep 7; w=\$(xdotool search --onlyvisible --name . 2>/dev/null | tail -1); xdotool windowsize \$w 1100 700; sleep 2; xdotool windowsize \$w 1500 900 ) &'; }
                              cmd="cd $I && $wm env $sv $envx ./mc2 --profile stock --mission mc2_01 --duration 18 > $OUT/syncval_$arm.game.log 2>&1; g=\$?; grep -a 'VK_VALIDATION v1' $OUT/syncval_$arm.game.log | grep -c 'severity=error' | sed 's/^/[syncval] errors=/'; grep -aq 'id=layer_enabled' $OUT/syncval_$arm.game.log || { echo '[syncval] layer not live'; exit 1; }; ! grep -a 'VK_VALIDATION v1' $OUT/syncval_$arm.game.log | grep -aq 'severity=error' && [ \$g = 0 ]" ;;
                   nowater)   cmd="$sv python3 scripts/run_smoke.py --mission gaea_peaks_01 --allow-any-mission --keep-logs --exe $I/mc2" ;;
                   gpuav)     cmd="MC2_VULKAN_VALIDATION=gpu-assisted $vlp python3 scripts/run_smoke.py --mission mc2_01 --duration 30 --grace-s 900 --keep-logs --exe $I/mc2" ;;   # GPU-assisted validation run mode (slow: one mission; only this row raises the walltime cap, duration+grace)
                   canary)    cmd="{ $sv python3 scripts/run_smoke.py --lite --keep-logs --exe $I/mc2 > $OUT/canary_smoke.log 2>&1; grep -qa 'SYNC-HAZARD' $OUT/canary_smoke.log && { echo '[syncval] canary: hazard reported, as required'; exit 0; }; echo '[syncval] canary: NO hazard reported (validation is not live or the canary is stale)'; exit 1; }" ;;
                   *) echo "[box_run] unknown syncval arm $arm"; RES=2; continue ;;
                 esac ;;
    valsum)      # Khronos validation summary: sync + best-practices modes on the mc2_01 and mc2_10 bookmarks, newer layer (1.4.350), 300 s captures so the layer reaches steady state.
                 # Prints err / SYNC-HAZARD totals and per-family counts per run (diff two tips' valsum.txt); FAILS on any severity=error or SYNC-HAZARD, or when the layer is not live.
                 # FOUR launches (valsum_row below): each takes the GPU lock for its own 300 s capture and gives it back before the counting.
                 cmd="true" ;;
    *) echo "[box_run] unknown row $row"; RES=2; continue ;;
  esac
  case $row in determinism:*|saveload*)
    # data-fingerprint precheck: refuse up front when the install's stock data is not the data the baseline pins (a full run would only reach that verdict at the end)
    fpm=${row#*:}; fpm=${fpm%:audit}; [ "$row" = saveload ] && fpm=mc2_01
    fpl=$(cd $S && python3 -c "$FPPY" "$I" "$fpm" 2>&1); fprc=$?
    echo "[box_run] data_fp row=$row $fpl"
    printf "%s\t%s\t%s\n" "$row" "$(sha256sum $I/mc2 | cut -c1-16)" "$fpl" >> $OUT/fingerprints.tsv
    if [ $fprc != 0 ]; then
      echo "[box_run] row=$row REFUSED: the install data fingerprint does not match the baseline's; fix the golden install, not the baseline" | tee $OUT/$name.log
      printf "%s\t%s\n" "$row" 7 >> $OUT/rows.tsv; RES=1; continue
    fi ;;
  esac
  [ -n "$GOT" ] && [ "$RUN" = gr ] && echo "$row" > /workspace/locks/$SB.row   # STATUS.json shows the row the GPU is on
  RMARK=$OUT/.rowmark; touch $RMARK
  case $row in lint|cpu:*|sh:*|determinism:*|saveload*) cr_acquire;; esac   # CPU rows on BUILD_CPUS take a CPU-row token (cores.env CPU_ROW_TOKENS)
  case $row in unit|unit-san|scripted-moves) bq_acquire; rm -f $OUT/.stalled; : > $OUT/$name.log; bq_guard $OUT/$name.log $OUT/.stalled & WD=$!;; esac   # unit builds queue behind every other build on the box (and are stall-watched)
  # smoke artifacts (engine logs) land under $OUT, so they copy back and GAME_NOT_RUN finds the engine log (run_smoke's default is the source tree)
  if [ "$row" = valsum ]; then valsum_row > $OUT/$name.log 2>&1; rc=$?
  else $RUN env "MC2_SMOKE_ARTIFACT_ROOT=${MC2_SMOKE_ARTIFACT_ROOT:-$OUT/smokes/$name}" timeout -k 30 $TMO bash -c 'cd "$1" && eval "$2"' _ "$S" "$cmd" > $OUT/$name.log 2>&1; rc=$?; fi
  [ "$RUN" = gr ] && drop_lock   # the GPU goes back to the queue the moment the game exits; result handling below holds nothing

  case $row in unit|unit-san|scripted-moves) bq_unguard; bq_release; [ -s $OUT/.stalled ] && rc=79;; esac
  case $row in lint|cpu:*|sh:*|determinism:*|saveload*) cr_release;; esac
  case $row in gpu:*|sh:*|cpu:*) game_not_run "$cmd" $rc "$OUT" "$RMARK" && { echo "[box_run] row=$row GAME_NOT_RUN: the command names mc2 but no engine log (VK_ENGINE_CONTEXT) was written; is \$I set and ./mc2 launched?"; rc=81; };; esac   # eval from argv: a row may carry spaces, quotes, slashes
  case $row in determinism:*|saveload*) [ $rc != 0 ] && grep -aq "baseline FAIL no baseline at\|check: no baseline for" $OUT/$name.log && rc=78;; esac   # NO_BASELINE: own verdict, never a plain FAIL
  echo "[box_run] row=$row rc=$rc"
  if [[ "$row" == cpu:*scripts/box_contracts.sh* ]]; then
    cat "$OUT/$name.log"
  else
    grep -a "^| mc2_\|result=\|DEPLOY_FINGERPRINT\|FAIL\|PASS" "$OUT/$name.log" | head -8 | cut -c1-220
  fi
  [ "$row" = lint ] && grep -a "LINT FAIL" $OUT/$name.log | head -30 | cut -c1-300   # every red lint line comes back in the row summary
  printf "%s\t%s\n" "$row" "$rc" >> $OUT/rows.tsv
  [ $rc = 0 ] || RES=1
  tick "row:$name"
done
if [ -n "${BOX_JOB:-}" ] && [ "$RIDX" != 0 ]; then
  checkpoint "$OUT" "$BOX_JOB" "$RIDX" || exit 77
fi
# keep run_smoke reports, drop the heavy per-run logs unless asked
[ -d $S/smoke_logs ] && cp -a $S/smoke_logs $OUT/ 2>/dev/null
grep -a -h "DEPLOY_FINGERPRINT\|BUILD_FINGERPRINT" $OUT/*.log 2>/dev/null | sort -u | head -3 | cut -c1-200
exit $RES
'''


REMOTE = REMOTE.replace("#@@FRESH_FN@@", FRESH_FN + BUILD_SEM + GAME_CHECK).replace("#@@CLIENT_TIE@@", CLIENT_TIE).replace("#@@BUILD_SEM_USE@@", "bq_acquire").replace("#@@GPU_LOCK_LIB@@", GPU_LOCK_LIB)


@lru_cache(maxsize=1)
def ssh_mux_supported():
    # Native OpenSSH lacks ControlMaster and Git for Windows can reset the mux socket (12-09: ~40 s handshake per call through the vast.ai proxy);
    # MC2_BOX_SSH_MUX=1 opts a Windows host in (ControlPersist keeps ONE connection for every call that follows), =0 opts a POSIX host out.
    forced = os.environ.get("MC2_BOX_SSH_MUX")
    if forced in ("0", "1"):
        return forced == "1"
    return os.name != "nt"


def run(cmd, *, long_lived=False, **kw):
    if cmd[0] not in ("ssh", "scp"):
        return console_child.run_console(subprocess.run, cmd, **kw)

    if ssh_mux_supported():
        identity = f"{SSH_REPO.resolve()}:{HOST}:{PORT}:{KEY}"
        socket = (SSH_POOL / hashlib.sha256(identity.encode()).hexdigest()[:20]).as_posix()
        cmd = [cmd[0], "-o", f"ControlPath={socket}", "-o", "ControlMaster=auto",
               "-o", "ControlPersist=120s", *cmd[1:]]
    global SSH_CALLS
    check = kw.pop("check", False)
    capture_error = kw.get("capture_output") or kw.get("stderr") == subprocess.PIPE
    if not kw.get("capture_output"):
        kw["stderr"] = subprocess.PIPE
    long_lived = long_lived or kw.get("input") is not None
    for attempt in range(3):
        pool = nullcontext() if long_lived else build_tokens.acquire(
            1, total=4, minimum=1, directory=str(SSH_POOL), poll_s=0.2, timeout_s=120,
            quiet_wait=False)   # an ssh call is not an XTX build: it must not sit out an XTX timing run's quiet lease (that starved the PC heartbeat 16:45-17:26 on 12-11)
        with pool as tokens:
            if not long_lived and not tokens:
                raise TimeoutError(f"SSH token pool {SSH_POOL} exhausted after 120 seconds")
            SSH_CALLS += 1   # each attempt is a real ssh handshake, so a retry counts
            result = subprocess.run(cmd, **console_child.child_kwargs(redirected=True, **kw))
        stderr = result.stderr
        message = stderr.decode(errors="replace") if isinstance(stderr, bytes) else (stderr or "")
        if result.returncode and "timed out during banner exchange" in message.lower():
            if attempt == 2:
                raise OSError(f"{HOST}:{PORT}: SSH banner timed out on all 3 attempts")
            time.sleep(2 ** attempt + random.uniform(0, 1))
            continue
        if message and not capture_error:
            sys.stderr.write(message)
        if check:
            result.check_returncode()
        return result


def git(*a, repo):
    return console_child.run_console(subprocess.run, ["git", "-C", str(repo), *a], capture_output=True, text=True, check=True).stdout.strip()


def has_vk_headless(repo):
    """True when HEAD contains eac614635 (headless VK present): smoke and capture rows then run on any GPU, not only GPU 0"""
    return console_child.run_console(subprocess.run, ["git", "-C", str(repo), "merge-base", "--is-ancestor", "eac614635", "HEAD"], capture_output=True).returncode == 0


# MEASURED 12-09: one ssh call through the vast.ai proxy (ssh5.vast.ai) takes ~40 s wall under box load while the remote command itself takes 0.03 s: the time is connection
# setup. Every timeout therefore sits well above 40 s. ControlMaster with Git's MSYS ssh was tried: "mux_client_request_session: send fds failed" on first use and 10-15 s per call
# afterwards, so it stays off; the answer is fewer round trips (probe + mirror listing are ONE call, gpu ids are asked once).
PROBE_ATTEMPTS, PROBE_CONNECT_TIMEOUT, PROBE_TIMEOUT, PROBE_BACKOFF_S = 5, 90, 120, 5
SSH_CALL_TIMEOUT = 180   # retry_ssh per-call timeout (was 60: a 40 s handshake plus a loaded command timed out at random)
BOX_RELEASE = None        # set by the probe: (release id, git sha the release was deployed from or "") of /workspace/mc2-box/current
MIRROR_REFS = None       # set by the probe: the mirror's ref tips, so bundle_exclusions/box_has need no further ssh call
SSH_CALLS = 0            # ssh/scp invocations this process made (printed at exit of a submit: the round-trip budget)
UNREACHABLE_EXIT = 6   # box requested, probe failed every retry, no --allow-local: never a silent PC run
POLL_ATTEMPTS = 10     # polling a detached run rides out an SSH drop of ~3 min (1+2+4+8+16+30+30+30+30 s) before giving up
LINK_LOST_EXIT = 7     # the SSH link stayed down while polling a detached run: the run lives on, `--resume RUN_ID` collects it


def _backoff(seconds):
    time.sleep(seconds)


def probe_once():
    """One ssh call that proves the box answers AND lists the mirror's ref tips (saves a second round trip later). -> (rc, refs or None, wall_s, command_s)"""
    cmd = (f"s=$(date +%s.%N); r=$(git -C {MIRROR} for-each-ref --format='%(objectname)' 2>/dev/null); e=$(date +%s.%N); "
           "echo \"@@R $(readlink /workspace/mc2-box/current 2>/dev/null | sed 's:.*/::') $(cat /workspace/mc2-box/current/RELEASE_SHA 2>/dev/null)\"; "
           "echo \"@@T $s $e\"; printf '%s\\n' \"$r\"")
    t0 = time.monotonic()
    # BatchMode never prompts; the command is two date calls and one git listing (no heavy remote work)
    r = run(["ssh", "-o", f"ConnectTimeout={PROBE_CONNECT_TIMEOUT}", "-o", "BatchMode=yes", *SSH[1:], cmd], capture_output=True, text=True, timeout=PROBE_TIMEOUT)
    wall = time.monotonic() - t0
    refs, cmd_s = None, 0.0
    if r.returncode == 0:
        lines = (getattr(r, "stdout", None) or "").splitlines()
        for i, ln in enumerate(lines):
            rel = re.fullmatch(r"@@R (\S+)(?: ([0-9a-f]{40}))?", ln.strip())
            if rel:
                global BOX_RELEASE
                BOX_RELEASE = (rel.group(1), rel.group(2) or "")
            m = re.fullmatch(r"@@T (\S+) (\S+)", ln.strip())
            if m:
                try:
                    cmd_s = min(max(float(m.group(2)) - float(m.group(1)), 0.0), wall)   # a remote clock step must not give a negative or longer-than-wall command time
                except ValueError:
                    pass
                refs = [x.strip() for x in lines[i + 1:] if re.fullmatch(r"[0-9a-f]{40}", x.strip())]
                break
    return r.returncode, refs, wall, cmd_s


def probe():
    global MIRROR_REFS
    if box_retired():
        print(RETIRED_MESSAGE, file=sys.stderr)
        return RETIRED_EXIT
    # The box's load average (17-55 from lane builds) and the proxy's ~40 s connection setup can push one SSH handshake past a short timeout; a single miss used to send the
    # rows to the PC, which is at its cap. Try PROBE_ATTEMPTS times with backoff and log every miss.
    rc = 1
    MIRROR_REFS = None   # a listing from an earlier probe must not outlive a probe that returns none (box_has would trust a removed or rebuilt tip)
    for attempt in range(1, PROBE_ATTEMPTS + 1):
        try:
            rc, refs, wall, cmd_s = probe_once()
            if rc == 0:
                if refs:
                    MIRROR_REFS = set(refs)
                print(f"[box_run] probe ok: wall={wall:.1f}s command={cmd_s:.2f}s handshake={max(wall - cmd_s, 0):.1f}s mirror_refs={len(refs) if refs is not None else '?'}", file=sys.stderr, flush=True)
                return 0
            print(f"[box_run] SSH probe miss {attempt}/{PROBE_ATTEMPTS}: ssh exited {rc}", file=sys.stderr, flush=True)
        except (OSError, subprocess.SubprocessError) as exc:
            rc = 1
            print(f"[box_run] SSH probe miss {attempt}/{PROBE_ATTEMPTS}: {exc}", file=sys.stderr, flush=True)
        if attempt < PROBE_ATTEMPTS:
            _backoff(PROBE_BACKOFF_S * attempt)
    return rc


def golden_files(root):
    files = [*root.glob("*.fst"), *(root / "data").rglob("*"), *(root / "assets").rglob("*")]
    return {path.relative_to(root).as_posix(): path for path in sorted(files) if path.is_file()}


def golden_mismatches(files, remote_hashes):
    for rel, source in files.items():
        if isinstance(source, bytes):
            digest = hashlib.sha256(source).hexdigest()
        else:
            with source.open("rb") as asset:
                digest = hashlib.file_digest(asset, "sha256").hexdigest()
        expected = remote_hashes.get(rel)
        if digest != expected:
            yield rel, "hash mismatch" if expected else "missing"


def fingerprint_counted(rel):
    """True for a relative path sim_determinism.data_fingerprint counts as loose stock data."""
    import sim_determinism as sd
    parts = rel.split("/")
    tree = next((t for t in sd.FINGERPRINT_TREES if rel.startswith(t + "/")), None)
    if tree is None or any(d.endswith(".beauty") for d in parts[:-1]):
        return False
    fn = parts[-1]
    if tree == "data/tgl" and (fn.endswith(".cookstamp") or fn.lower().endswith(sd.PACKED_RENDER_ONLY_EXTS)):
        return False
    return not (tree == "data/missions" and fn.endswith(".biome.fit"))


def fingerprint_ref_files(ref):
    """{rel: path}: the baseline-pinned install's fingerprint archives and counted loose files."""
    import sim_determinism as sd
    files = {n: ref / n for n in sd.FINGERPRINT_ARCHIVES if (ref / n).is_file()}
    for tree in sd.FINGERPRINT_TREES:
        for path in (ref / tree).rglob("*"):
            rel = path.relative_to(ref).as_posix()
            if path.is_file() and fingerprint_counted(rel):
                files[rel] = path
    for rel in sd.load_overlay_manifest().get("overlay", {}):
        if (ref / rel).is_file():
            files[rel] = ref / rel
    return files


def box_golden_hashes():
    cmd = ("set -euo pipefail; cd /workspace/golden-install; "
           "exec 7>/workspace/locks/golden-data.lock; flock -s 7; "
           "{ find data assets -type f -print0; printf '%s\\0' *.fst; } | xargs -0 -r sha256sum -z")
    raw = run([*SSH, cmd], capture_output=True, check=True).stdout
    return {entry[66:].decode(): entry[:64].decode() for entry in raw.split(b"\0") if entry}


def intentional_asset_paths():
    """Install-relative paths listed in intentional-asset-changes.json (empty when unreadable)."""
    try:
        return set(json.loads((Path(__file__).resolve().parents[1] / "scripts" / "intentional-asset-changes.json").read_text(encoding="utf-8")))
    except (OSError, ValueError):
        return set()


def revision_keep_cmd(paths):
    """Remote shell (run in the golden under its lock): list every existing declared intentional path in .data-revision."""
    return ("touch .data-revision; for l in " + " ".join(shlex.quote(p) for p in sorted(paths)) +
            "; do [ -f \"$l\" ] && ! grep -qxF -- \"$l\" .data-revision && printf '%s\\n' \"$l\" >> .data-revision; done; true")


def seed(check_only):
    """Check or repair PC-owned golden assets, preserving box-specific files."""
    root = Path(GOLDEN_WIN)
    if not (root / "data").is_dir() or not (root / "assets").is_dir():
        sys.exit(f"[box_run] PC golden data missing: {root}")
    if not check_only:
        run([*SSH, "set -e; mkdir -p /workspace/locks; "
             "[ -d /workspace/golden-install ] || cp -a /workspace/gamerun/install /workspace/golden-install"], check=True)
    files = golden_files(root)
    remote = box_golden_hashes()
    ref = fingerprint_ref_files(Path(FINGERPRINT_REF))
    files.update(ref)   # the baseline-pinned archives and loose simulation data win over the v0.4c copies
    overlay = set(__import__("sim_determinism").load_overlay_manifest().get("overlay", {}))
    keep = overlay | intentional_asset_paths()   # declared intentional assets stay in the golden: the capture asset guard needs them
    extras = sorted(rel for rel in remote if fingerprint_counted(rel) and rel not in ref and rel not in keep)
    for rel in [r for r in files if fingerprint_counted(r) and r not in ref and r not in overlay]:
        del files[rel]   # v0.4c-only loose simulation files stay out of the golden
    mismatches = list(golden_mismatches(files, remote)) + [(rel, "extra to the baseline data") for rel in extras]
    for rel, why in mismatches:
        print(f"[box_run] golden {why}: {rel}", flush=True)
    if mismatches and check_only:
        return 1
    if mismatches:
        with tempfile.TemporaryFile() as archive:
            with tarfile.open(fileobj=archive, mode="w") as tf:
                for rel, _ in mismatches:
                    if rel in extras:
                        continue
                    source = files[rel]
                    if isinstance(source, bytes):
                        entry = tarfile.TarInfo(rel)
                        entry.size = len(source)
                        tf.addfile(entry, io.BytesIO(source))
                    else:
                        tf.add(source, arcname=rel)
            archive.seek(0)
            cmd = ("set -e; stage=$(mktemp -d /workspace/golden-stage.XXXXXX); "
                   "trap 'rm -rf -- \"$stage\"' EXIT; tar -xf - -C \"$stage\"; "
                   "exec 7>/workspace/locks/golden-data.lock; flock 7; "
                   "cd /workspace/golden-install; cp -a --remove-destination \"$stage/.\" .; "
                   "find \"$stage\" -type f -printf '%P\\n' >> .data-revision")
            run([*SSH_STDIN, cmd], stdin=archive, long_lived=True, check=True)
        if extras:   # files only the old source carried: out of the golden, under the same lock
            rm = "cd /workspace/golden-install; exec 7>/workspace/locks/golden-data.lock; flock 7; rm -f -- " + " ".join(shlex.quote(r) for r in extras)
            rm += "; while IFS= read -r l; do [ -e \"$l\" ] && printf '%s\\n' \"$l\"; done < .data-revision > .data-revision.new; mv -f .data-revision.new .data-revision"   # lanes link every listed file: drop the deleted ones
            run([*SSH, rm], check=True)
        for rel, why in golden_mismatches(files, box_golden_hashes()):
            print(f"[box_run] golden sync failed ({why}): {rel}", file=sys.stderr)
            return 1
    if not check_only:
        run([*SSH, "cd /workspace/golden-install; exec 7>/workspace/locks/golden-data.lock; flock 7; "
             + revision_keep_cmd(intentional_asset_paths())], check=True)
    print(f"[box_run] golden parity PASS ({len(files)} files; {len(mismatches)} synced)")
    return 0


# kept only for tools/box_filler_push.py (its own pueue use; box_run itself no longer queues: --queue / --status ID are gone)
PUEUE = "/workspace/toolchains/pueue/pueue"
# copy-back: *.tsv, *.json, images, and the logs: the last 200 lines of each top-level log, every *.log/*.txt below a sub-directory whole when it is under
# LOGCAP_KB (smoke and row diagnostics; two lanes lost theirs on 2026-12-07 when only json/png came back) and the last 200 lines of the bigger ones
LOGCAP_KB = 4096
BACK = ("set -euo pipefail; cd {out}; mkdir -p .tails; for f in *.log; do if [ -f \"$f\" ]; then tail -n 200 \"$f\" > .tails/$f; fi; done; "
        "find . -mindepth 2 -type f \\( -name '*.log' -o -name '*.txt' \\) -size +@KB@k -not -path './.tails/*' -not -path './.job/*' -print0 | "
        "while IFS= read -r -d '' f; do tail -n 200 \"$f\" > \".tails/$(printf %s \"$f\" | sed 's|^\\./||; s|/|_|g')\"; done; "
        "find . -type f \\( -name '*.tsv' -o -name '*.json' -o -name '*.png' -o -name '*.jpg' "
        "-o -name '*_capture.log' -o -name '*.nsys-rep' -o -path './nvprof_*/gpu_passes.txt' -o -path './.tails/*' "
        "-o \\( -path './*/*' \\( -name '*.log' -o -name '*.txt' \\) -size -@KB@k -not -path './.job/*' \\) \\) | tar cf - -T -").replace("@KB@", str(LOGCAP_KB))

# The ordered tar deltas are immutable once published. ctime also catches files
# copied with their original timestamps (such as smoke reports).
CHECKPOINT = r'''
checkpoint() (
  set -euo pipefail
  cd "$1"
  job=$2; part=$3
  touch "$job/next-mark"
  mkdir -p .tails
  for log in *.log; do
    if [ -f "$log" ] && [ "$log" -nt "$job/mark" ]; then
      tail -n 200 "$log" > ".tails/$log"
    fi
  done
  find . -mindepth 2 -type f \( -name '*.log' -o -name '*.txt' \) -size +@KB@k -cnewer "$job/mark" -not -path './.tails/*' -not -path './.job/*' -print0 |
    while IFS= read -r -d '' f; do tail -n 200 "$f" > ".tails/$(printf %s "$f" | sed 's|^\./||; s|/|_|g')"; done
  find . -type f -cnewer "$job/mark" \( -name '*.tsv' -o -name '*.json' -o -name '*.png' -o -name '*.jpg' \
    -o -name '*_capture.log' -o -name '*.nsys-rep' -o -path './nvprof_*/gpu_passes.txt' -o -path './.tails/*' \
    -o \( -path './*/*' \( -name '*.log' -o -name '*.txt' \) -size -@KB@k -not -path './.job/*' \) \) -print0 |
    tar cf "$job/$part.tmp" --null -T -
  mv "$job/$part.tmp" "$job/$part.tar"
  mv "$job/next-mark" "$job/mark"
)
'''.replace("@KB@", str(LOGCAP_KB))

JOB = CHECKPOINT + r'''
set -o pipefail
export BOX_JOB=$1
out=$2
shift 2
exec 6>"$BOX_JOB/lock"
flock -n 6 || exit 0
[ ! -e "$BOX_JOB/started" ] || exit 0
touch "$BOX_JOB/started"
touch "$BOX_JOB/mark"
export -f checkpoint
"$@" 6>&-
rc=$?
cp "$BOX_JOB/run.log" "$out/run.log"
checkpoint "$out" "$BOX_JOB" final || rc=77
printf '%s\n' "$rc" > "$BOX_JOB/rc.tmp"
mv "$BOX_JOB/rc.tmp" "$BOX_JOB/rc"
'''


def expand_bookmark_rows(rows):
    """Rows that name a bookmark FILE on this PC (capture:/seq:/ab:...=) get a leading bm:<name>=<base64> row that writes it into the box
    lane's tests/visual/bookmarks, and name the stem instead: a lane no longer has to commit an owner bookmark before the box can use it."""
    staged, out = [], []
    def stem_for(tok):
        p = Path(tok)
        if not (("/" in tok or "\\" in tok or tok.lower().endswith(".json")) and p.is_file()):
            return tok
        name = "owner_" + re.sub(r"[^A-Za-z0-9_.-]", "_", p.stem)
        row = "bm:%s=%s" % (name, base64.b64encode(p.read_bytes()).decode())
        if row not in staged:
            staged.append(row)
        return name
    for r in rows:
        m = None
        if r.startswith("capture:"):
            m = re.match(r"^capture:([A-Za-z0-9_]+):(.+?)((?:@\d+x\d+)?)$", r)
            if m:
                r = "capture:%s:%s%s" % (m.group(1), stem_for(m.group(2)), m.group(3))
        elif r.startswith("seq:"):
            m = re.match(r"^seq:([A-Za-z0-9_]+):(.+?)((?::\d+(?::[-0-9.,]+)?)?(?:@\d+x\d+)?)$", r)
            if m:
                r = "seq:%s:%s%s" % (m.group(1), stem_for(m.group(2)), m.group(3))
        elif r.startswith("ab:") and "=" in r:
            ref, rest = r[3:].split("=", 1)
            res = ""
            if "@" in rest:
                rest, res = rest.rsplit("@", 1)
                res = "@" + res
            r = "ab:%s=%s%s" % (ref, ",".join(stem_for(t) for t in rest.split(",")), res)
        out.append(r)
    return staged + out


def rows_b64(rows):
    return base64.b64encode("\n".join(rows).encode()).decode()


def ssh_out(cmd):
    return run([*SSH, cmd], capture_output=True, text=True).stdout


def gpu_ids():
    ids = re.findall(r"^GPU (\d+):", ssh_out("nvidia-smi -L"), re.MULTILINE)
    if not ids:
        raise RuntimeError("no GPUs discovered by nvidia-smi -L on the box")
    return ids


def choose_gpu(ids, load, gate_gpu="", gate=False):
    """The GPU `--gpu auto` picks: a merge row takes the gate GPU (when it exists); a lane row takes the least queued+running of the others and never the
    gate GPU (unless it is the only GPU). Ties: lowest index."""
    ids = list(ids)
    gg = gate_gpu if gate_gpu in ids and len(ids) > 1 else ""
    if gate and gg:
        return gg
    pool = [g for g in ids if g != gg] or ids
    return min(pool, key=lambda g: (load.get(g, 99), int(g)))


from smoke_lib.paths import PROOF_ROOT

def local_reports(repo, sha8):
    """Where the fetched reports land: the proofs archive, never the worktree (a copy under <repo>/proofs gets committed)."""
    return Path(os.environ.get("MC2_BOX_PROOFS", (PROOF_ROOT + '/box'))) / Path(repo).resolve().name / sha8


class LinkLost(OSError):
    """The SSH link to the box stayed down through every retry."""


# Older box-qc scripts treat unknown arguments as a request to start the daemon.
# Call the deployed handler directly so a missing lease implementation fails.
LEASE_COMMAND = "python3 -c " + shlex.quote(
    "import runpy,sys; sys.exit(runpy.run_path('/workspace/bin/box-qc')['job_command'](sys.argv[1],sys.argv[2:]))"
)


def retry_ssh(cmd, attempts=4, backoff_cap=None, **kwargs):
    for attempt in range(attempts):
        try:
            result = run(cmd, timeout=SSH_CALL_TIMEOUT, **kwargs)
            if result.returncode:
                raise OSError(f"ssh rc={result.returncode}: {result.stderr!r}"[-400:])
            return result.stdout
        except (OSError, subprocess.TimeoutExpired) as exc:
            if attempt == attempts - 1:
                raise LinkLost(f"box transfer failed after {attempts} attempts: {exc}") from exc
            print(f"[box_run] SSH retry {attempt + 1}: {exc}", flush=True)
            _backoff(min(2 ** attempt, backoff_cap or 2 ** attempt))


def launch_job(job, script, args, out_remote, lane, job_id):
    # A dropped launch acknowledgement can be retried with the same run ID.
    # Validate the script before starting, even if SSH delivered a partial stdin.
    data = REMOTE.encode()
    digest = hashlib.sha256(data).hexdigest()
    launch = (f"set -e; mkdir -p {job} {out_remote}; "
              f"cat > {script}.new.$$; "
              f"test \"$(sha256sum {script}.new.$$ | cut -d' ' -f1)\" = {digest}; "
              f"mv {script}.new.$$ {script}; "
              f"{LEASE_COMMAND} start {shlex.quote(lane)} {job_id} {job} "
              f"-c {shlex.quote(JOB)} box-job {job} {out_remote} "
              f"{args} </dev/null >>{job}/run.log 2>&1")
    retry_ssh([*SSH_STDIN, launch], input=data, capture_output=True)


def copy_part(job, name, length, local_out):
    part = local_out / f".{name}.part"
    receipt = local_out / f".{name}.copied"
    if receipt.exists():
        return
    for attempt in range(4):
        offset = part.stat().st_size if part.exists() else 0
        if offset < length:
            try:
                with part.open("ab") as stream:
                    run([*SSH, f"tail -c +{offset + 1} {job}/{name}.tar"],
                        stdout=stream, stderr=subprocess.PIPE, timeout=180, long_lived=True)
            except (OSError, subprocess.TimeoutExpired):
                pass  # SSH's stdout already contains the received prefix.
        if part.exists() and part.stat().st_size == length:
            with tarfile.open(part) as archive:
                archive.extractall(local_out, filter="data")
            receipt.touch()
            part.unlink()
            print(f"[box_run] copied checkpoint {name}", flush=True)
            return
        if attempt < 3:
            time.sleep(2 ** attempt)
    part.unlink(missing_ok=True)  # an abandoned partial tar is multi-GB dead weight (13 GB of orphans, DISK-G-RCA-1211)
    raise OSError(f"copy-back of checkpoint {name} incomplete after 4 attempts")


def attach_job(job, local_out):
    local_out.mkdir(parents=True, exist_ok=True)
    lock = build_tokens._lock_file(local_out / ".attach.lock")
    if lock is None:
        raise OSError(f"another client is already retrieving {local_out}")
    with lock:
        return poll_job(job, local_out)


def poll_job(job, local_out):
    # Poll with a short SSH request. The delay runs remotely so the SSH
    # session can be interrupted and re-opened without impacting the worker.
    poll = (f"sleep 2; cd {job} || exit 1; "
            "if [ -f rc ]; then printf 'rc '; cat rc; "
            "elif [ ! -f started ]; then echo pending; "
            "elif flock -n lock true; then printf 'rc '; cat rc 2>/dev/null || echo 77; fi; "
            "for f in *.tar; do [ ! -f \"$f\" ] || stat -c '%n %s' \"$f\"; done")
    deadline = time.monotonic() + 60
    next_renew = 0
    while True:
        if time.monotonic() >= next_renew:
            retry_ssh([*SSH, f"if [ -f {job}/lane.json ]; then {LEASE_COMMAND} renew {job}; fi"],
                      attempts=POLL_ATTEMPTS, backoff_cap=30, capture_output=True)
            next_renew = time.monotonic() + 60
        rc, parts = None, []
        for line in retry_ssh([*SSH, poll], attempts=POLL_ATTEMPTS, backoff_cap=30, capture_output=True, text=True).splitlines():
            name, _, size = line.partition(" ")
            if line == "pending":
                if time.monotonic() >= deadline:
                    raise OSError("detached box worker did not start")
            elif name == "rc" and size.isdigit():
                rc = int(size)
            elif re.fullmatch(r"(\d+|final)\.tar", name) and size.isdigit():
                parts.append((name[:-4], int(size)))
            else:
                raise OSError(f"invalid box checkpoint status: {line!r}")
        for name, size in sorted(parts, key=lambda p: int(p[0]) if p[0].isdigit() else float("inf")):
            copy_part(job, name, size, local_out)
        if rc is not None:
            if rc != RC_BOX_INFRA and not any(name == "final" for name, _ in parts) and not (local_out / ".final.copied").exists():
                raise OSError("box job finished without a final checkpoint")
            log = local_out / ".tails" / "run.log"
            if log.exists():
                print(log.read_text(errors="replace").rstrip())
            if (local_out / ".final.copied").exists():   # every part is on this PC: the box's tar copies are dead weight (half of a report dir)
                try:
                    retry_ssh([*SSH, f"rm -f {job}/*.tar"], capture_output=True)
                except OSError:
                    pass
            return rc


def fetch_back(out_remote, local_out):
    # background-launch: allow ssh tar pull, the engine runs on the Linux box
    for stale in ("rows.tsv", "requested.tsv", "fingerprints.tsv"):
        (local_out / stale).unlink(missing_ok=True)
    r = run([*SSH, BACK.format(out=out_remote)], capture_output=True)
    if r.returncode or not r.stdout:
        raise OSError(f"copy-back failed (ssh rc={r.returncode}, empty={not bool(r.stdout)})")
    with tarfile.open(fileobj=io.BytesIO(r.stdout)) as tf:
        tf.extractall(local_out, filter="data")


def row_codes(tsv):
    return [ln.rpartition("\t")[2].strip() for ln in tsv.read_text().splitlines()] if tsv.exists() else []


def verdict(rc, codes=()):
    """(name, exit code). PASS only for rc 0 with every row 0; LOCK_TIMEOUT and NO_BASELINE are distinct and NEVER green."""
    if rc == RC_LOCK_TIMEOUT:
        return "LOCK_TIMEOUT", RC_LOCK_TIMEOUT
    if rc == RC_STALLED or str(RC_STALLED) in codes:
        return "STALLED", RC_STALLED
    if rc == RC_BOX_INFRA:
        return "BOX_INFRA", RC_BOX_INFRA
    if not codes or (rc != 0 and all(c == "0" for c in codes)):
        return "BOX_INFRA", RC_BOX_INFRA
    if rc == 0 and all(c == "0" for c in codes):
        return "PASS", 0
    if str(RC_NO_BASELINE) in codes and all(c in ("0", str(RC_NO_BASELINE)) for c in codes):
        return "NO_BASELINE", 4
    return "FAIL", 1


def refuse_dirty(rows):
    """Rows whose numbers would silently describe the committed state while the worktree differs."""
    return any(r == "gpu-passes" or r.startswith(("ab:", "nvprof:")) for r in rows)


def lane_key(abbrev, sha, repo=None):
    """Reuse a fixed box lane for slot worktrees; retain legacy keys elsewhere."""
    if repo is not None:
        slot = re.fullmatch(r"mc2-slot(\d{2})", Path(repo).resolve().name, re.I)
        if slot:
            from configure_ninja import SLOT_COUNT
            if not 1 <= int(slot.group(1)) <= SLOT_COUNT:
                sys.exit(f"box_run: {slot.group(0)} is retiring; no box lane may be allocated")
            return f"box-lane-{slot.group(1)}"
    return f"detached-{sha[:8]}" if abbrev in ("", "HEAD") else abbrev.replace("/", "_")


STALE_CLIENT_EXIT = 9   # box_run exit code for "this client checkout is stale": run the tools worktree's copy instead
STALE_CLIENT_COMMITS = 20
TOOLS_WORKTREE = "A:/Games/mc2-maintools"   # kept at origin/main: the one checkout whose tools/ are current


def stale_client(own=None, limit=STALE_CLIENT_COMMITS):
    """None when this script's own checkout is current enough, else the refusal text. Stale = HEAD is not an ancestor-or-equal of the integration tip it can
    see AND the tip has more than `limit` commits HEAD lacks. WHY: A:/Games/mc2-main sits parked on an old branch; an old client had the -j30 bug and no main_red_alarm."""
    if os.environ.get("MC2_BOX_ALLOW_STALE") == "1":
        return None
    own = Path(own or Path(__file__).resolve().parents[1])
    ref = integration_ref.resolve(own)
    if not ref:
        return None   # no origin/main to compare (fixture repo): nothing to judge

    def g(*args):
        return console_child.run_console(subprocess.run, ["git", "-C", str(own), *args], capture_output=True, text=True)
    if g("merge-base", "--is-ancestor", "HEAD", ref).returncode == 0:
        return None
    r = g("rev-list", "--count", f"HEAD..{ref}")
    try:
        behind = int(r.stdout.strip())
    except ValueError:
        return None
    if behind <= limit:
        return None
    return (f"box_run REFUSED (exit {STALE_CLIENT_EXIT}): this checkout ({own}) is {behind} commits behind {ref} and is not an ancestor of it (stale client). "
            f"Run {TOOLS_WORKTREE}/tools/box_run.py instead (a worktree kept at origin/main); MC2_BOX_ALLOW_STALE=1 overrides.")


def check_behind_box_fix(repo):
    """Cheap pre-submit warning: a tip that lacks the newest box-clang fix on nifty cannot build on Linux; fail fast on the PC, not after a push + build."""
    r = console_child.run_console(subprocess.run, ["git", "-C", str(repo), "merge-base", "--is-ancestor", NEWEST_BOX_CLANG_FIX, "HEAD"], capture_output=True)
    if r.returncode == 1:
        print(f"[box_run] WARNING: HEAD does not contain {NEWEST_BOX_CLANG_FIX} (box clang fixes on nifty); the Linux build will probably fail. Merge claude/nifty-mendeleev first.", file=sys.stderr)
    return r.returncode


def stale_sim_pins(repo, rows, sha):
    """Find requested pins changed upstream since this lane forked."""
    pins = set()
    for row in rows:
        parts = row.split(":")
        if parts[0] == "determinism" and len(parts) > 1:
            pins.add(f"tests/smoke/sim_determinism/{parts[1]}.json")
        elif parts[0] == "saveload":
            pins.add(f"tests/saveload/baselines/linux/{parts[1] if len(parts) > 1 else 'mc2_01'}.json")
    ref = integration_ref.resolve(repo) if pins else None
    if not ref:
        return None, []
    upstream = git("rev-parse", ref, repo=repo)
    fork = git("merge-base", sha, upstream, repo=repo)
    updated = git("diff", "--name-only", fork, upstream, "--", *sorted(pins), repo=repo).splitlines()
    if not updated:
        return ref, []
    return ref, git("diff", "--name-only", sha, upstream, "--", *updated, repo=repo).splitlines()


STALE_CLIENT_MESSAGE = ("[box_run] STALE_CLIENT: this box_run.py is older than the release deployed on the box ({rel}, deployed from {sha}; this tree does not contain that commit). "
                        "An old client submits builds and games the box no longer allows (the box now clamps them, but the run would not match the box's queue, core map or release). "
                        "Run the maintools copy instead:  py -3 A:/Games/mc2-maintools/tools/box_run.py --repo <this worktree> <same arguments>   (refresh it first: git -C A:/Games/mc2-maintools fetch && git -C A:/Games/mc2-maintools checkout --detach origin/main; "
                        "or rebase this lane onto origin/main). Exit {rc}.")


TOOLS_REPO = Path(__file__).resolve().parent.parent   # the checkout this box_run.py runs from (maintools for lanes)


def check_stale_client(repo, release=None):
    """Refuse (exit 9) when the box's deployed release was built from a commit this tree lacks, i.e. this client is older than the box tooling.
    No recorded sha (a release deployed before RELEASE_SHA existed) or MC2_BOX_ALLOW_STALE=1: no check. Returns 0 or RC_STALE_CLIENT."""
    rel = BOX_RELEASE if release is None else release
    if not rel or not rel[1] or os.environ.get("MC2_BOX_ALLOW_STALE") == "1":
        return 0
    r = console_child.run_console(subprocess.run, ["git", "-C", str(repo), "merge-base", "--is-ancestor", rel[1], "HEAD"], capture_output=True)
    if r.returncode == 0:
        return 0
    print(STALE_CLIENT_MESSAGE.format(rel=rel[0], sha=rel[1][:9], rc=RC_STALE_CLIENT), file=sys.stderr)
    return RC_STALE_CLIENT


def box_has(sha):
    if MIRROR_REFS is not None and sha in MIRROR_REFS:
        return True   # a ref tip the probe already listed: no round trip
    cmd = (f"git -C {MIRROR} rev-parse --git-dir >/dev/null && "
           f"{{ if git -C {MIRROR} cat-file -e {sha}^{{commit}} 2>/dev/null; then echo present; fi; }}")
    return retry_ssh([*SSH, cmd], capture_output=True, text=True).strip() == "present"


def bundle_exclusions(repo):
    """Commits to leave out of a push bundle. A failed mirror listing used to yield no exclusions, so box_run shipped the whole
    1.4 GB history, which held every SSH token for 10+ minutes and idled the box GPUs (owner 12-03). Retry the listing, then fall
    back to a local base the box is known to have; with neither, refuse instead of sending full history."""
    for attempt in range(3):
        try:
            have = sorted(MIRROR_REFS) if (attempt == 0 and MIRROR_REFS) else retry_ssh(
                [*SSH, f"git -C {MIRROR} for-each-ref --format='%(objectname)'"], capture_output=True, text=True).split()
        except OSError:
            break  # Transport retries exhausted. Try a known base below.
        known = console_child.run_console(
            subprocess.run, ["git", "-C", str(repo), "cat-file", "--batch-check"],
            input="".join(h + "^{commit}\n" for h in have), capture_output=True, text=True, check=True)
        excl = ["^" + line.split()[0] for line in known.stdout.splitlines() if " commit " in line]
        if excl:
            return have, excl
        if attempt < 2:
            time.sleep(2 ** attempt)
    for base in ("origin/main", "claude/nifty-mendeleev", "claude/play-1113"):
        try:
            sha = git("rev-parse", "--verify", "-q", base + "^{commit}", repo=repo)
        except subprocess.CalledProcessError:
            continue
        if sha and box_has(sha):
            return [], ["^" + sha]
    raise OSError("cannot learn which commits the box mirror has; refusing to send the full history")


def sync_nifty(repo):
    """The lint row diffs against the mirror's claude/nifty-mendeleev (ungated_tags, ratchets): point it at the local nifty tip, bundling only when the mirror lacks the commit."""
    try:
        nifty = git("rev-parse", "--verify", "-q", "claude/nifty-mendeleev^{commit}", repo=repo)
    except subprocess.CalledProcessError:
        nifty = ""
    if not nifty:
        print("[box_run] lint: no local claude/nifty-mendeleev; the mirror's copy is used as is", file=sys.stderr)
        return
    if not box_has(nifty):
        ref, bundle = "refs/box-run/nifty", Path(tempfile.gettempdir()) / "box_nifty.bundle"
        git("update-ref", ref, nifty, repo=repo)
        try:
            have, excl = bundle_exclusions(repo)
            run(["git", "-C", str(repo), "bundle", "create", "-q", str(bundle), ref, *excl], check=True, capture_output=True)
            run([*SCP, str(bundle), f"{HOST}:/workspace/lanes_nifty.bundle"], check=True)
            run([*SSH, f"GIT_LFS_SKIP_SMUDGE=1 git -C {MIRROR} fetch -q -f /workspace/lanes_nifty.bundle +{ref}:refs/box-run/nifty && rm /workspace/lanes_nifty.bundle"], check=True)
        finally:
            bundle.unlink(missing_ok=True)
            git("update-ref", "-d", ref, repo=repo)
    run([*SSH, f"git -C {MIRROR} update-ref refs/heads/claude/nifty-mendeleev {nifty}"], check=True)


def box_status():
    """print /workspace/STATUS.json (written every 60 s by the filler loop); exit 0 when it is readable"""
    r = run([*SSH, "cat /workspace/STATUS.json"], capture_output=True, text=True)
    if r.returncode or not r.stdout.strip():
        print("[box_run] no STATUS.json on the box (filler loop not running?)", file=sys.stderr)
        return 1
    print(r.stdout.rstrip())
    ev = run([*SSH, "tail -n 15 /workspace/lanes/EVICTIONS.log 2>/dev/null"], capture_output=True, text=True)
    print("lane evictions (last 15, /workspace/lanes/EVICTIONS.log):\n" + ((ev.stdout or "").rstrip() or "  none"))
    return 0


def box_cleanup(branch, dry_run):
    """Remove a lane's install and outputs. Refuse if it is in use."""
    key = lane_key(branch, "0" * 40)
    r = run([*SSH, f"bash /workspace/mc2-box/lane_cleanup.sh one {key}" + (" --dry-run" if dry_run else "")], capture_output=True, text=True)
    print((r.stdout or "").rstrip() or (r.stderr or "").rstrip())
    return r.returncode


def deploy_box(revert=None):
    """upload tools/box/ and run its deploy.sh (apply, or revert [TS]); every replaced box file is backed up first"""
    src = Path(__file__).resolve().parent / "box"
    if revert is None:
        buf = io.BytesIO()
        with tarfile.open(fileobj=buf, mode="w") as tf:
            tf.add(src, arcname=".", filter=lambda ti: (setattr(ti, "uid", 0), setattr(ti, "gid", 0), ti)[2])
            tf.add(Path(console_child.__file__), arcname="console_child.py")
            sha = git("rev-parse", "HEAD", repo=src.parent.parent).encode() + b"\n"   # RELEASE_SHA: check_stale_client compares a submitting client's HEAD with it
            ti = tarfile.TarInfo("RELEASE_SHA")
            ti.size, ti.mode, ti.mtime = len(sha), 0o644, int(time.time())
            tf.addfile(ti, io.BytesIO(sha))
        r = run([*SSH_STDIN, "rm -rf /workspace/mc2-box.incoming && mkdir -p /workspace/mc2-box.incoming && tar xf - -C /workspace/mc2-box.incoming && bash /workspace/mc2-box.incoming/deploy.sh apply"], input=buf.getvalue())
        return r.returncode
    return run([*SSH, f"bash /workspace/mc2-box.incoming/deploy.sh revert {revert}".rstrip()]).returncode


def box_done(lane, dry_run=False):
    command = f"{LEASE_COMMAND} done {shlex.quote(lane)}"
    if dry_run:
        print(command)
        return 0
    return run([*SSH, command], timeout=SSH_CALL_TIMEOUT).returncode


def resolve_repo(repo_arg, cwd=None, script_root=None):
    """(repo Path, warning|None). Explicit --repo wins. Omitted: use the git worktree cwd is in. If cwd is maintools (origin/main) or not a repo, fall back
    to this script's checkout and return a loud warning naming the sha that would ship: a lane that forgets --repo must not silently ship origin/main."""
    if repo_arg:
        return Path(repo_arg), None
    script_root = Path(script_root or Path(__file__).resolve().parents[1])
    cwd = Path(cwd or os.getcwd())
    top = None
    try:
        r = console_child.run_console(subprocess.run, ["git", "-C", str(cwd), "rev-parse", "--show-toplevel"], capture_output=True, text=True)
        if r.returncode == 0 and r.stdout.strip():
            top = Path(r.stdout.strip())
    except Exception:
        pass
    norm = lambda q: os.path.normcase(os.path.realpath(str(q)))
    if top is not None and norm(top) != norm(TOOLS_WORKTREE):
        return top, None
    try:
        sha = git("rev-parse", "--short=12", "HEAD", repo=script_root)
    except Exception:
        sha = "unknown"
    why = "cwd is the maintools worktree (origin/main)" if top is not None else "cwd is not a git repo"
    return script_root, (f"[box_run] LOUD WARNING: --repo not given and {why}: shipping {script_root} at {sha}, NOT your lane branch. "
                         f"If this is a lane, cd into its worktree or pass --repo <worktree>.")


def main():
    global SSH_REPO
    try:   # lane builds run BELOW_NORMAL off the game cores from birth; children inherit (scripts/smoke_lib/lane_pin.py)
        from smoke_lib import lane_pin
        lane_pin.pin_self(__file__)
    except Exception:  # noqa: BLE001 a pin failure never fails a build
        pass
    ap =argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--gpu", default="auto", help="existing GPU index, or auto (discover GPUs with nvidia-smi -L; queue when busy)")
    ap.add_argument("--capture-any-gpu", action="store_true", help="allow capture and smoke rows on any discovered GPU (requires headless-present support)")
    ap.add_argument("--gate", action="store_true", help="merge gate rows and queue priority, using available GPUs")
    ap.add_argument("--seed", action="store_true", help="sync PC golden assets (with --dry-run: check parity only)")
    ap.add_argument("--probe", action="store_true", help="exit 0 if the box answers SSH (merge_gate uses this to choose its host)")
    ap.add_argument("--resume", metavar="RUN_ID", help="reattach to a detached run and retrieve its remaining reports")
    ap.add_argument("--wait", metavar="RUN_ID", help="collect a --detach run (same as --resume RUN_ID); the pueue task-id form is gone, the box has no pueue")
    ap.add_argument("--status", action="store_true", help="print the box's STATUS.json (GPU lock holders, load, free disk); there is no per-task status, use --detach/--wait RUN_ID")
    ap.add_argument("--gpu-strict", action="store_true", help="wait for --gpu N only; otherwise fall back to another discovered GPU")
    ap.add_argument("--cleanup", metavar="BRANCH", help="remove BRANCH's install and outputs on the box")
    ap.add_argument("--dry-run", action="store_true", help="print run paths without contacting the box; with --cleanup: print removals")
    ap.add_argument("--deploy-box", action="store_true", help="install tools/box/ on the box (backs up what it replaces); --revert [TS] undoes it")
    ap.add_argument("--revert", metavar="TS", nargs="?", const="", help="with --deploy-box: restore the backup TS (default newest)")
    ap.add_argument("--repo", default=None, help="tree to ship (default: the git worktree you run from; outside one, this script's own checkout, with a loud warning)")
    ap.add_argument("--allow-local", action="store_true", help="only with this flag may an unreachable box send the rows to the PC 2070 (tools/pc_run.py); without it a failed probe exits 6 (also MC2_BOX_AUTO_LOCAL=1)")
    ap.add_argument("--detach", action="store_true", help="launch the run on the box and print its RUN_ID at once (no SSH link needed afterwards); collect with --wait RUN_ID (or --resume RUN_ID). Works without the pueue queue")
    ap.add_argument("--local", action="store_true", help="run the rows on THIS PC's RTX 2070 via tools/pc_run.py (no box). Also MC2_BOX_LOCAL=1. An unanswered box does NOT fall back to the PC unless --allow-local")
    ap.add_argument("rows", nargs="*")
    a = ap.parse_args([x for x in sys.argv[1:] if x != "--"])
    done = a.rows[:1] == ["done"]
    if done and (len(a.rows) != 2 or not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_./-]*", a.rows[1])):
        ap.error("expected: box_run.py done <lane>")
    repo, repo_warn = resolve_repo(a.repo)
    if repo_warn:
        print(repo_warn, file=sys.stderr, flush=True)
    SSH_REPO = repo
    stale = stale_client()
    if stale:
        print(stale, file=sys.stderr)
        return STALE_CLIENT_EXIT
    retired = box_retired()
    box_only = bool(done or a.resume or a.probe or a.cleanup or a.deploy_box or a.seed or a.wait or a.status)
    if retired and box_only and not a.dry_run:
        print(RETIRED_MESSAGE, file=sys.stderr)   # nothing on a retired box to probe, clean, seed, resume or wait on
        return RETIRED_EXIT
    if done:
        return box_done(lane_key(a.rows[1], ""), a.dry_run)
    local = a.local or os.environ.get("MC2_BOX_LOCAL") == "1" or retired
    if retired and not (a.local or os.environ.get("MC2_BOX_LOCAL") == "1"):
        print("[box_run] the BOX file carries retired=1 (A:/Games/mc2-ops/BOX): running the rows on the PC 2070 via tools/pc_run.py", file=sys.stderr, flush=True)
    elif (a.rows or a.gate) and not local and not a.dry_run and not box_only and probe() != 0:
        if not (a.allow_local or os.environ.get("MC2_BOX_AUTO_LOCAL") == "1"):
            print(f"[box_run] BOX_UNREACHABLE: the box probe failed {PROBE_ATTEMPTS} times (SSH {HOST}:{PORT}); the rows were NOT run anywhere. "
                  "The PC is at its lane cap, so there is no silent fallback: retry in a minute, or pass --allow-local to run on the PC 2070 deliberately.", file=sys.stderr, flush=True)
            return UNREACHABLE_EXIT
        print(f"[box_run] LOUD: --allow-local: the box probe failed {PROBE_ATTEMPTS} times, so these rows go to the PC (tools/pc_run.py), not the box", file=sys.stderr, flush=True)
        local = True
    if local:
        if box_only:
            print("[box_run] --local: nothing to clean/seed/wait on (the PC runs rows in the foreground); nothing done")
            return 0 if (a.cleanup or a.deploy_box or a.seed) else 2
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        import pc_run
        rows = a.rows or (GATE_ROWS if a.gate else [])
        if not rows:
            ap.error("give at least one row, e.g. smoke-lite")
        return pc_run.run_rows(rows, repo, dry_run=a.dry_run)
    if a.wait and not a.resume:
        if "/" not in a.wait:
            ap.error("--wait takes the RUN_ID that --detach printed (lane/sha8/nonce); there is no pueue task queue on the box")
        a.resume, a.wait = a.wait, None
    if a.resume:
        if not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_.-]*/[0-9a-f]{8}/[0-9a-f]{32}", a.resume):
            ap.error("invalid box run ID")
        lane, sha8, nonce = a.resume.split("/")
        local_out = local_reports(repo, sha8) / nonce
        print(f"[box_run] run={a.resume} reports={local_out}", flush=True)
        try:
            rc = attach_job(f"/workspace/lanes/{lane}/out/{sha8}/{nonce}/.job", local_out)
        except LinkLost as exc:
            print(f"[box_run] LINK_LOST: {exc}; the run continues on the box. Collect it with: py -3 tools/box_run.py --resume {a.resume}", file=sys.stderr, flush=True)
            return LINK_LOST_EXIT
        name, code = verdict(rc, row_codes(local_out / "rows.tsv"))
        print(f"[box_run] verdict={name}")
        return code
    if a.probe:
        return probe()
    if a.cleanup:
        return box_cleanup(a.cleanup, a.dry_run)
    if a.deploy_box:
        return deploy_box(a.revert)
    if a.status:
        return box_status()
    if a.seed:
        return seed(a.dry_run)
    if a.gate and not a.rows:
        a.rows = GATE_ROWS
    if not a.rows:
        ap.error("give at least one row, e.g. smoke-lite")
    if any(r.startswith("ab:") for r in a.rows) and len([r for r in a.rows if not r.startswith("bm:")]) != 1:
        ap.error("ab:<before-ref> runs alone (builds and captures both arms)")
    a.rows = expand_bookmark_rows(a.rows)
    dirty = git("status", "--porcelain", "--untracked-files=no", repo=repo)
    if dirty and refuse_dirty(a.rows):
        print("[box_run] REFUSED: the profiling / ab: rows measure the committed tip only and the worktree has uncommitted changes (the box would time the committed state, not yours). Commit first:\n" + dirty[:600], file=sys.stderr)
        return 2
    if dirty:
        print("[box_run] warning: uncommitted changes are NOT sent; the box runs HEAD", file=sys.stderr)
    sha = git("rev-parse", "HEAD", repo=repo)
    abbrev = git("rev-parse", "--abbrev-ref", "HEAD", repo=repo)
    identity = lane_key(abbrev, sha)
    branch = lane_key(abbrev, sha, repo)
    if a.dry_run:
        print(f"[box_run] lane=/workspace/lanes/{branch} branch={abbrev} sha={sha} rows={a.rows} reports={local_reports(repo, sha[:8])}")
        return 0
    ref, stale = stale_sim_pins(repo, a.rows, sha)
    if stale:
        print(f"[box_run] REFUSED: requested baseline pins changed on {ref} since this lane forked. "
              f"Rebase onto {ref} before running these rows: {', '.join(stale)}", file=sys.stderr)
        return 2
    if check_stale_client(TOOLS_REPO):   # the tools checkout (this file's own repo), NOT the --repo lane tree: a lane older than the release is fine
        return RC_STALE_CLIENT
    check_behind_box_fix(repo)
    t = {}
    t0 = time.time()
    # bundle: exclude every commit the mirror already has
    have, excl = bundle_exclusions(repo)
    ref = f"refs/box-run/{branch}"
    git("update-ref", ref, sha, repo=repo)
    bundle = Path(tempfile.gettempdir()) / f"box_{branch}.bundle"
    present = sha in have
    if not present:
        try:
            p = run(["git", "-C", str(repo), "bundle", "create", "-q", str(bundle), ref, *excl], capture_output=True, text=True)
            if p.returncode:
                print(f"[box_run] git bundle create failed rc={p.returncode}: {(p.stderr or p.stdout).strip()[-400:]}", file=sys.stderr)
                present = box_has(sha)   # nothing to send is fine only when the box already has the commit
                if not present:
                    git("update-ref", "-d", ref, repo=repo)
                    return 1
            else:
                remote = (f"set -e; tmp=$(mktemp /workspace/lanes_XXXXXX.bundle); "
                          f"cat > \"$tmp\"; GIT_LFS_SKIP_SMUDGE=1 git -C {MIRROR} fetch -q -f \"$tmp\" "
                          f"+{ref}:refs/lanes/{branch}; rm \"$tmp\"")
                with bundle.open("rb") as payload:
                    run([*SSH_STDIN, remote], stdin=payload, long_lived=True, check=True)
        finally:
            bundle.unlink(missing_ok=True)
    git("update-ref", "-d", ref, repo=repo)
    if present:   # mirror already has this commit: just point the lane ref at it
        run([*SSH, f"git -C {MIRROR} update-ref refs/lanes/{branch} {sha}"], check=True)
    t["bundle+push"] = time.time() - t0
    push_lane_data(repo, sha)
    sync_nifty(repo)
    # gpu choice
    # TODO: drop cap0 (smoke/capture rows forced onto GPU 0) once claude/vk-headless-present (eac614635) is in the base
    cap0 = 1 if (any(r.startswith(("capture", "smoke", "screen", "gpu-passes", "nvprof:", "valsum")) for r in a.rows) and not a.capture_any_gpu and not has_vk_headless(repo)) else 0
    gpu = a.gpu
    if gpu != "auto" and not gpu.isdigit():
        print(f"[box_run] --gpu must be an index or auto, got {gpu!r}")
        return 2
    out_remote = f"/workspace/lanes/{branch}/out/{sha[:8]}"
    local_out = local_reports(repo, sha[:8])
    # one ssh: the remote script arrives on stdin (cat > file) and runs at once; rows travel as one base64 argument
    script = f"/workspace/lanes/.box_lane_{branch}.sh"
    runner = "env MC2_GPU_STRICT=1 bash" if a.gpu_strict else "bash"
    if a.gate:   # a gate run holds every slot of its GPU (exclusive), like the perf rows
        runner = f"env MC2_BOX_GATE=1 {runner}"
    if a.gate or os.environ.get("MC2_IN_GATE") == "1":   # merge priority on the gate GPU (remote gl_blocked kind G); MC2_IN_GATE alone does not make the rows exclusive
        runner = f"env MC2_BOX_MERGE=1 {runner}"
    if os.environ.get("MC2_BOX_GPU_SLOTS", "").isdigit():   # K override for this run only (the box default is GPU_SLOTS in cores.env)
        runner = f"env MC2_BOX_GPU_SLOTS={os.environ['MC2_BOX_GPU_SLOTS']} {runner}"   # a busy --gpu N falls back to auto unless --gpu-strict
    t1 = time.time()
    nonce = uuid.uuid4().hex
    run_id = f"{branch}/{sha[:8]}/{nonce}"
    out_remote = f"{out_remote}/{nonce}"
    job = f"{out_remote}/.job"
    local_out = local_out / nonce
    script = f"{job}/.box_lane_{branch}.sh"
    args = " ".join(shlex.quote(arg) for arg in
                    (script, gpu, branch, sha, out_remote, str(cap0), rows_b64(a.rows), identity))
    print(f"[box_run] run={run_id} reports={local_out}", flush=True)
    launch_job(job, script, f"{runner} {args}", out_remote, identity, nonce)
    if a.detach:
        print(f"[box_run] DETACHED run={run_id}: collect with  py -3 tools/box_run.py --wait {run_id}", flush=True)
        return 0
    try:
        rc = attach_job(job, local_out)
    except LinkLost as exc:
        print(f"[box_run] LINK_LOST: {exc}; the run continues on the box. Collect it with: py -3 tools/box_run.py --resume {run_id}", file=sys.stderr, flush=True)
        return LINK_LOST_EXIT
    t["remote + copy-back"] = time.time() - t1
    print(f"[box_run] gpu={gpu} (see run log for the one taken) sha={sha[:12]} rc={rc} reports={local_out}")
    print("[box_run] timings: " + ", ".join(f"{k}={v:.0f}s" for k, v in t.items()) + f", total={time.time() - t0:.0f}s")
    name, code = verdict(rc, row_codes(local_out / "rows.tsv"))
    print(f"[box_run] verdict={name}")
    if a.gate:
        rec = write_receipt(local_out, sha, identity, a.rows, rc)
        return 3 if rc == RC_BOX_INFRA else gate_verdict(rec)
    return code


def gate_verdict(rec, first_err=""):
    """merge_gate's box stage exit code: 0 every row PASS; 1 a row FAILed (a red gate row, never waived); 3 BOX_INFRA (no
    row verdicts, or rows that never ran: the box failed, not the product, and merge_gate falls back to the Windows rows)."""
    rows = rec["rows"]
    for r in rows:
        print(f"[box_run] gate row {r['row']}: {r['verdict']} exe_sha256_16={r.get('exe_sha256_16', '-')} data_fp={r.get('data_fingerprint', '-')}")
    if not rows or any(r["verdict"] in ("NOT RUN", "LOCK_TIMEOUT") for r in rows):   # LOCK_TIMEOUT: never ran, not green; the box was busy, so the PC rows stand in
        print("BOX_INFRA: " + ", ".join(r["row"] for r in rows if r["verdict"] in ("NOT RUN", "LOCK_TIMEOUT")) + " produced no verdict (remote run died or timed out on the GPU lock before them)" + (f"; first remote stderr line: {first_err[:300]}" if first_err else ""))
        return 3
    return 0 if all(r["verdict"] == "PASS" for r in rows) else 1


def write_receipt(local_out, sha, branch, rows, rc):
    """Advisory clang-gate receipt: sha, rows with verdicts, the box build fingerprint. The PC gate keeps the MSVC tier1."""
    import json
    verdicts = {}
    tsv = local_out / "rows.tsv"
    if tsv.exists():
        for line in tsv.read_text().splitlines():
            row, _, code = line.rpartition("\t")
            c = code.strip()
            verdicts[row] = "PASS" if c == "0" else "NO_BASELINE" if c == str(RC_NO_BASELINE) else f"FAIL(rc={c})"
    # determinism/saveload rows print no build fingerprint: the remote half records the exe sha and the install data fingerprint per row
    row_fp = {}
    fps = local_out / "fingerprints.tsv"
    if fps.exists():
        for line in fps.read_text().splitlines():
            row, _, rest = line.partition("\t")
            exe, _, data = rest.partition("\t")
            row_fp[row] = {"exe_sha256_16": exe, "data_fingerprint": data}
    fp = ""
    locked_gpu = None
    for lg in sorted(local_out.glob("*.log")):
        content = lg.read_text(errors="replace")
        locked = re.search(r"\[box_run\] gpu=(\d+) locked", content)
        if locked:
            locked_gpu = int(locked.group(1))
        for ln in content.splitlines():
            if "DEPLOY_FINGERPRINT" in ln or "BUILD_FINGERPRINT" in ln:
                fp = ln.strip()[:300]
                break
        if fp:
            break
    rec = {"kind": "box-clang-gate-advisory", "sha": sha, "branch": branch, "gpu": locked_gpu, "toolchain": "clang-20 + libc++ + lld, RelWithDebInfo, ccache",
           "rows": [{"row": r, "verdict": verdicts.get(r, "LOCK_TIMEOUT" if rc == RC_LOCK_TIMEOUT else "NOT RUN"), **row_fp.get(r, {})} for r in rows], "fingerprint": fp, "script_rc": rc,
           "note": "advisory; box ms are ratio-only; the PC gate keeps the MSVC tier1"}
    out = local_out / "gate_receipt.json"
    out.write_text(json.dumps(rec, indent=2))
    print(f"[box_run] gate receipt: {out}")
    return rec


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (subprocess.CalledProcessError, OSError, tarfile.TarError) as exc:
        print(f"BOX_INFRA: box_run could not reach or drive the box: {exc}")
        sys.exit(3 if "--gate" in sys.argv else RC_BOX_INFRA)
