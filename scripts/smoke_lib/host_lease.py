# scripts/smoke_lib/host_lease.py
"""FIFO engine slots shared across worktrees, with exclusive reservations for timing proofs.

GPU DISCIPLINE (owner 2026-12-08): a lease covers ONE game run. Take it right before the engine launches, give it back the moment the
engine exits, and queue again for the next run. Builds, unit tests, analysis, image diffs and waiting hold no lease. A batch `hold` is
only for BACK-TO-BACK game runs of one chain (so another lane cannot interleave a timing proof); it is bounded three ways:
  * total wall clock: BATCH_MAX_S (default 900 s = 15 min; env MC2_HOST_LEASE_BATCH_MAX_S). `hold` clamps its ttl to it and the
    holder process releases at that moment with a loud log line; a longer request is shortened, never extended.
  * merge gates (tag `merge-gate-*`) run a serial exclusive game chain that needs consecutive runs: MERGE_BATCH_MAX_S
    (default 1200 s; env MC2_HOST_LEASE_MERGE_BATCH_MAX_S). No other tag gets it.
  * idle between runs: a batch whose owner has launched no engine for BATCH_IDLE_S (default 120 s; env MC2_HOST_LEASE_BATCH_IDLE_S)
    is reclaimed, so a chain that stopped to build, analyse or think gives the GPU back within two minutes. Plain holders are
    reclaimed after IDLE_RECLAIM_S (default 300 s; env MC2_HOST_LEASE_IDLE_S).
Never wrap a whole battery, a build or an analysis in a batch; each launcher takes its own lease per run.

MC2_HOST_CORES_PER_SLOT selects physical cores per slot (default 2).
Slot count has ONE source for every worktree: 3 while the owner cores 0-1 waiver file (WAIVER_PATH, holds an expiry epoch)
is live, otherwise 2. MC2_HOST_GAME_SLOTS is honoured only under a private test/farm lease file. Cores 0..1 stay reserved.
Queue order (launch queue slice 1, see THE LINE below): merge-gate stages (MC2_IN_GATE=1), then merge_run's own rows (MC2_BOX_MERGE=1), then
the holder of a lane's timing reservation, then every other run by arrival, exclusive or not. A lane that waited too long gets one turn before
the next merge row. The word `order` in A:/Games/mc2-ops/LAUNCH-QUEUE-OFF restores the order before that.
A lane that holds the lease, plain or batch, gives it to a waiting merge row between two of its runs (ensure_held).
While a full gate runs (gate window marker, see open_gate_window) lane runs also wait out the gaps between its stages.
A holder whose record was taken away (a hog, an idle holder) learns it from lost_lease(): its run has no verdict.
`host_lease.py line` shows who has the card, who waits, how long and for what.
MC2_HOST_LEASE_EXCLUSIVE=1 reserves every slot. Batch hold/release keeps a reservation
across a serial chain. Dead holders and tickets recover automatically. Private paths
isolate tests; disabling leases requires MC2_OWNER_NO_LEASE=1.

LOCK ORDER (every launcher): host game SLOT first, then the install's deploy-FOLDER lease (smoke_lib/deploy_lease.py).
A process that holds a folder lease never waits for a slot: acquire() raises LockOrderError instead (W114: a headless
det run held the candidate install's folder and waited for a slot while tier1 held a slot and waited for that folder;
only the 3600 s bound broke it). --headless runs take no slot at all (run_smoke and nofocus both skip it). A slot held
through a batch (MC2_HOST_LEASE_BATCH) counts as taken first. Inside the gate a folder wait whose holder is itself
queued for a slot fails within deploy_lease.BLOCKED_HOLDER_S and names both sides.
"""
from __future__ import annotations

import argparse
import atexit
import json
import os
import re
import sys
import time
from contextlib import contextmanager
from pathlib import Path
from typing import Callable, List, Optional, Tuple

try:
    from . import bounded_wait, child_registry, host_os
except ImportError:                       # imported as a top-level module from scripts/
    import host_os
    import bounded_wait                   # type: ignore
    import child_registry                 # type: ignore

def _gpu_adapters():
    """smoke_lib.gpu_adapters, also when this file runs as a script (the batch holder child: python host_lease.py _holder)."""
    try:
        from . import gpu_adapters
    except ImportError:
        import gpu_adapters                # type: ignore
    return gpu_adapters


# Slot zero retains the host-global path; the queue and other slots live beside it.
LEASE_PATH = Path("A:/Games/mc2-opengl/.host_game_lease.json")
if sys.platform != "win32":
    LEASE_PATH = Path.home() / ".cache/mc2/host_game_lease.json"
PATH_ENV = "MC2_HOST_LEASE_PATH"          # tests only: a private lease file (the conftests set one per pytest process)
OFF_ENV = "MC2_HOST_LEASE"                # "off" switches leasing off, owner only (see OWNER_ENV)
OWNER_ENV = "MC2_OWNER_NO_LEASE"          # "1" authorises OFF_ENV; the same owner switch run_smoke --no-lease needs
TIMEOUT_ENV = "MC2_HOST_LEASE_TIMEOUT"    # seconds, default 600
BATCH_ENV = "MC2_HOST_LEASE_BATCH"        # the tag of a `hold` batch lease this process's launches run under
BATCH_MAX_S = float(os.environ.get("MC2_HOST_LEASE_BATCH_MAX_S") or 900)               # total wall clock of any batch hold (owner 12-08: no lane holds a GPU for an hour)
MERGE_BATCH_MAX_S = float(os.environ.get("MC2_HOST_LEASE_MERGE_BATCH_MAX_S") or 1200)  # merge gates only: their serial exclusive game chain needs consecutive runs
DEFAULT_BATCH_TTL_S = BATCH_MAX_S
MAX_BATCH_TTL_S = BATCH_MAX_S             # old name for the plain cap
MERGE_BATCH_PREFIX = "merge-gate"


def batch_cap_s(tag: str) -> float:
    """The longest wall clock a batch named `tag` may hold the lease: the named merge-gate cap, else the general 15 minutes."""
    return MERGE_BATCH_MAX_S if str(tag).startswith(MERGE_BATCH_PREFIX) else BATCH_MAX_S

DEFAULT_TIMEOUT_S = 600.0
HEARTBEAT_INTERVAL_S = 30.0
HEARTBEAT_MAX_AGE_S = 120.0
WAIVER_PATH = Path("A:/Games/mc2-ops/owner_cores_waived_until")
POLL_S = 2.0
REPORT_EVERY_S = 30.0

IDLE_RECLAIM_S = float(os.environ.get("MC2_HOST_LEASE_IDLE_S") or 300)   # holder alive but no engine on the host this long -> reclaim
BATCH_IDLE_S = float(os.environ.get("MC2_HOST_LEASE_BATCH_IDLE_S") or 120)   # a batch whose owner launched no engine this long between runs -> reclaim
MERGE_IDLE_TTL_S = 1200.0                # merge holders get at most 20 idle minutes
# GUARD lease-hog (merge-1218-140120: a lane's nofocus run_visual_capture.py held one plain lease 616 s with no heartbeat; the merge gate's
# tier1 waited its 600 s bound, FAILED and the stack SHRANK). Merges have priority: a plain lane lease (not a batch, not exclusive, not a
# merge/gate holder) older than HOG_S with no heartbeat in that time is broken when a merge-gate ticket heads the queue; the lane's next
# launch re-queues behind the gate (a lane that already holds yields at its next launch while a gate waits). Raises guard alarm lease_hog.
# Nothing is killed: the record goes, the lane's engine finishes (a loaded GPU is a WARN for gate timing, owner 12-17 11:49). The owner's
# game takes no lease record, so it is never broken here (it stays a foreign engine).
HOG_S = float(os.environ.get("MC2_HOST_LEASE_HOG_S") or 180)
LANE_GROUP = "lane-"      # tag of a lane's games in one hold (tools/pc_run.py CardGroup)
GROUP_START_S = 120.0     # such a hold starts no further game once it is this old
LAST_GAME_ENV = "MC2_HOST_LEASE_LAST_GAME"   # the tag of that hold, for the row that has its last game (game_over)


def cores_per_slot() -> int:
    width = int(os.environ.get("MC2_HOST_CORES_PER_SLOT", "2"))
    if not 1 <= width <= 6:
        raise ValueError("MC2_HOST_CORES_PER_SLOT must be between 1 and 6")
    return width


def slot_count() -> int:
    maximum = 6 // max(2, cores_per_slot())
    if not redirected():
        # One shared answer for every worktree, so two processes can never disagree and over-admit: one slot per lane GPU.
        return len(lane_devices())
    count = int(os.environ.get("MC2_HOST_GAME_SLOTS", "2"))
    if not 1 <= count <= maximum:
        raise ValueError(f"MC2_HOST_GAME_SLOTS must be between 1 and {maximum}")
    return count


def waiver_active(now: Optional[float] = None) -> bool:
    """True while the owner cores 0-1 waiver file exists and its expiry epoch is in the future (unparseable = inactive)."""
    try:
        text = WAIVER_PATH.read_text(encoding="utf-8").strip()
    except OSError:
        return False
    try:
        return float(text) > (time.time() if now is None else now)
    except ValueError:
        return False   # an empty or half-written waiver must never raise the slot count


ONE_CARD_PATH = Path("A:/Games/mc2-ops/GPU_ONE_CARD")   # "display" | "lane": game runs on that XTX only; drive-path: ok ops file
# GAMES SIDE BY SIDE (owner 12-23): "display games=4" in that file = four at once. games below 4K whose result is no time share the card; the others have it alone. One file says how many, so every
# worktree agrees. A checkout from before 12-23 does not know the word, reads no switch and takes the two entries of GPU_SPLIT: it uses places 0 and 1.
# The games share one group of CPUs, all those that never compile (game_group); nobody's result is a time, so nobody needs a core of his own.
# After a driver reset or a crash of the PC the count goes back to one by itself (_card_fault). 12-16 to 12-23 the switch gave one game, unseen.
MAX_GAMES = 6                                           # as many slot files as _records() reads
ALONE_TOOLS = frozenset({"profile_4k", "measure", "tracy_capture_compare", "run_battle_bench"})   # their verdict is a time
BIG_PIXELS = 3800 * 2000                                # 3840x2160 and 4096x2160 are big, 2560x1440 is not
GPU_SPLIT_PATH = Path("A:/Games/mc2-ops/GPU_SPLIT")   # lines `slot0=AMD`, `slot1=NVIDIA` (device-name substrings, like MC2_VK_DEVICE)
GPU_SPLIT_DEFAULT = ("AMD", "AMD")
DEVICE_ALIASES = {"AMD": ("amd", "radeon", "xtx", "7900"), "NVIDIA": ("nvidia", "geforce", "rtx", "2070")}


LEGACY_GPU_KEYS = {"lane": 0, "gate": 1}   # legacy aliases for slot0 / slot1
GPU_SPLIT_KEYS = frozenset({"slot0", "slot1", "gate_aux", "lane_uuid", *LEGACY_GPU_KEYS})   # gate_aux: merge_gate.aux_device(); lane_uuid: see lane_uuid()


def _parse_gpu_split(text: str) -> tuple:
    devices = list(GPU_SPLIT_DEFAULT)
    for n, line in enumerate(text.splitlines(), 1):   # p31: an unknown key (slot2=, Slot0=) silently kept the default device
        k, eq, _ = line.partition("=")
        if line.strip() and not line.lstrip().startswith("#") and (not eq or k.strip() not in GPU_SPLIT_KEYS):
            raise ValueError(f"GPU_SPLIT line {n}: unknown key {k.strip()!r} (known: {', '.join(sorted(GPU_SPLIT_KEYS))})")
    for legacy_pass in (True, False):   # legacy keys first so an explicit slotN line always wins
        for line in text.splitlines():
            k, _, v = line.partition("=")
            k = k.strip()
            m = re.fullmatch(r"slot([01])", k)
            index = LEGACY_GPU_KEYS.get(k) if legacy_pass else (int(m.group(1)) if m else None)
            if index is not None and v.strip():
                devices[index] = v.strip()
    return tuple(devices)


def lane_devices() -> tuple:
    """Each physical XTX has its own runtime UUID-keyed slot."""
    if redirected():
        return GPU_SPLIT_DEFAULT
    if runtime_lane_adapter():
        _ga = _gpu_adapters(); adapters, selector = _ga.adapters, _ga.selector
        rows = [r for r in adapters() if "7900 XTX" in r["name"]]
        mode = one_card_mode()
        if mode:
            rows = ([r for r in rows if r["display"] is (mode == "display")] or rows[:1]) * games_per_card()
        return tuple(selector(r) for r in rows)
    try:
        devices = _parse_gpu_split(GPU_SPLIT_PATH.read_text(encoding="utf-8"))
    except OSError:
        devices = GPU_SPLIT_DEFAULT
    # With one XTX visible runtime detection fails and GPU_SPLIT would give two slots on the one card; the switch keeps one.
    # It never drops the RTX 2070 SUPER slot: that is a different card with its own lease file (owner 12-08: the 2070 is THE lane GPU).
    if not one_card_mode():
        return devices
    kept, seen_amd = [], False
    for d in devices:
        if _is_nvidia_label(d):
            kept.append(d)
        elif not seen_amd:
            kept += [d] * games_per_card()
            seen_amd = True
    return tuple(kept)


def _is_nvidia_label(label: Optional[str]) -> bool:
    low = (label or "").split("@")[0].lower()
    return low == "2070" or any(t in low for t in DEVICE_ALIASES["NVIDIA"])


def default_lane_device() -> Optional[str]:
    """The GPU a lane game takes when it names none: the RTX 2070 SUPER whenever this host has a 2070 lease slot, so a lane never lands
    on the owner's XTX (owner 12-08). None = no preference (private test leases and hosts without a 2070 slot keep every slot eligible).
    MC2_LANE_DEFAULT_GPU=any restores the old behaviour for a gate or proof that must see every card."""
    if redirected() or os.environ.get("MC2_LANE_DEFAULT_GPU", "").lower() == "any":
        return None
    return next((d for d in lane_devices() if _is_nvidia_label(d)), None)


def one_card_mode() -> str:
    """Owner kill-switch after driver crashes: "display" or "lane" from ONE_CARD_PATH leaves one game slot (on that card when
    both are visible); "" when absent or unknown. Tests never see the live host file (MC2_TEST_NO_ONE_CARD under pytest)."""
    mode = (_one_card_words() or [""])[0]
    return mode if mode in ("display", "lane") else ""


def _one_card_words() -> List[str]:
    if os.environ.get("MC2_TEST_NO_ONE_CARD") and os.environ.get("PYTEST_CURRENT_TEST"):
        return []
    try:
        return ONE_CARD_PATH.read_text(encoding="utf-8").lower().split()
    except OSError:
        return []


def games_per_card() -> int:
    """How many small games may use the one card at once: `games=N` behind the mode in ONE_CARD_PATH; without it one."""
    words = [w[len("games="):] for w in _one_card_words() if w.startswith("games=")]
    return min(MAX_GAMES, max(1, int(words[0]))) if words and words[0].isdigit() else 1


def _pixels(env) -> int:
    """The size a game is told to play at: MC2_CAPTURE_RES (nofocus.apply_env), else MC2_WIDTH x MC2_HEIGHT; 0 when neither says."""
    m = re.fullmatch(r"\s*(\d+)[xX](\d+)\s*", env.get("MC2_CAPTURE_RES") or "") or \
        re.fullmatch(r"\s*(\d+)x(\d+)\s*", f"{env.get('MC2_WIDTH')}x{env.get('MC2_HEIGHT')}")
    return int(m.group(1)) * int(m.group(2)) if m else 0


def plays_big(env) -> bool:
    """4K or more: such a game has the card alone. A size nobody can read is a small one (owner 12-23)."""
    return _pixels(env) >= BIG_PIXELS


def _asks_alone(argv) -> bool:
    """Does this run need the card for itself, by its tool or by the size in its command or environment? nofocus.spawn looks again at the real size."""
    words = " ".join(map(str, argv[1:]))
    sizes = re.findall(r"(?<![\d.])(\d{4})[xX](\d{4})(?!\d)", words) + re.findall(r"width[ =](\d{4}) .*?height[ =](\d{4})\b", words, re.I)
    return _launch_queue().tool_name(str(argv[0])) in ALONE_TOOLS or plays_big(os.environ) or any(int(w) * int(h) >= BIG_PIXELS for w, h in sizes)


def _card_fault(since: float) -> str:
    """What says that the driver or the PC went down after `since`: the Windows event log (Display 4101 = driver reset, Kernel-Power 41 = the PC died).
    "" = nothing. A log that cannot be read says nothing."""
    if sys.platform != "win32":
        return ""
    import subprocess
    try:
        from scripts import console_child         # type: ignore
    except ImportError:
        import console_child                       # type: ignore
    stamp = time.strftime("%Y-%m-%dT%H:%M:%S.000Z", time.gmtime(since))
    query = f"*[System[(EventID=4101 or EventID=41) and TimeCreated[@SystemTime>='{stamp}']]]"
    try:
        out = subprocess.run(["wevtutil", "qe", "System", "/q:" + query, "/c:20", "/rd:true", "/f:xml"], capture_output=True, text=True, timeout=10,
                             **console_child.child_kwargs(redirected=True, stdin=subprocess.DEVNULL)).stdout or ""
    except (OSError, subprocess.SubprocessError):
        return ""
    if re.search(r"Provider Name='Display'.*?>4101<", out, re.S):
        return "the graphics driver was reset (event Display 4101)"
    return "the PC went down (event Kernel-Power 41)" if re.search(r"Kernel-Power'.*?>41<", out, re.S) else ""


def one_game_only(why: str) -> None:
    """Back to one game at a time, for every worktree, with an alarm. Someone has to write `games=N` again after looking at it."""
    mode = one_card_mode() or "display"
    tmp = ONE_CARD_PATH.with_name(f"{ONE_CARD_PATH.name}.{os.getpid()}.tmp")
    tmp.write_text(mode + "\n", encoding="utf-8")
    _retry_file_change(os.replace, tmp, ONE_CARD_PATH)
    _alarm("one_game_only", f"{why} while games shared the card: back to one game at a time ({ONE_CARD_PATH} says {mode}; `{mode} games=N` turns it on again)")


def _may_share(log: Callable[[str], None]) -> bool:
    """Asked just before a second game goes beside the first: False (and the switch goes back) when the card failed since the switch was set."""
    if redirected() or not ONE_CARD_PATH.is_file():      # no switch: the second place is another card
        return True
    try:
        why = _card_fault(ONE_CARD_PATH.stat().st_mtime)
        if why:
            one_game_only(why)
    except OSError as exc:
        why = f"the switch cannot be read or written ({exc})"
    if why:
        log(f"[host-lease] ONE GAME ONLY: {why}")
    return not why


def lane_uuid() -> Optional[str]:
    """Runtime non-display UUID, falling back to legacy overrides on other hosts."""
    if redirected():
        return None
    detected = runtime_lane_adapter()
    if detected:
        return detected["uuid"]
    env = os.environ.get("MC2_LANE_UUID", "").strip().lower()   # overrides the file (proof runs, hosts without the key)
    if env:
        return env
    try:
        for line in GPU_SPLIT_PATH.read_text(encoding="utf-8").splitlines():
            k, _, v = line.partition("=")
            if k.strip() == "lane_uuid" and v.strip():
                return v.strip().lower()
    except OSError:
        pass
    return None


def runtime_lane_adapter():
    if redirected():
        return None
    return _gpu_adapters().lane_adapter()


def pin_device(device: Optional[str]) -> Optional[str]:
    """Pin PC launches to the acquired slot; leave selection to the lease before acquisition."""
    if device == "2070":
        return device
    detected = runtime_lane_adapter()
    if detected:
        held = held_device()
        # Keep a recorded UUID for post-run validation after the lease is released.
        return held or (device if device in lane_devices() else None)
    uuid = lane_uuid()
    if not device or not uuid or "@" in device:
        return device
    low = device.lower()
    return f"{device}@{uuid}" if any(t in low for t in ("amd",) + DEVICE_ALIASES["AMD"]) else device


_HOST_GPU_NAMES: Optional[List[str]] = None
#: Win32_VideoController reads (timeout s each). 12-17 merge-1217-141235: the one 20 s read timed out under a loaded board, the empty list
#: was cached, and merge_gate's tier1 failed "host gate GPU could not be verified (adapter list unreadable)", shrinking a green stack.
HOST_GPU_READS = (20, 60)
HOST_GPU_RETRY_S = 300   # a failed read is retried by a later call after this long (never cached for the process)
_HOST_GPU_FAILED_AT = float("-inf")


def host_gpu_names() -> Optional[List[str]]:
    """Lower-case adapter names of THIS host (Win32_VideoController), cached; None when it cannot be read or a test redirects the lease."""
    global _HOST_GPU_NAMES, _HOST_GPU_FAILED_AT
    if redirected():
        return None
    if not _HOST_GPU_NAMES and time.monotonic() - _HOST_GPU_FAILED_AT >= HOST_GPU_RETRY_S:
        for timeout in HOST_GPU_READS:
            try:
                from smoke_lib import crash_evidence
                info = crash_evidence._gpu_info(timeout)
                rows = info if isinstance(info, list) else [info] if isinstance(info, dict) else []
                _HOST_GPU_NAMES = [str(r.get("Name", "")).lower() for r in rows if isinstance(r, dict) and r.get("Name")]
            except Exception:
                _HOST_GPU_NAMES = []
            if _HOST_GPU_NAMES:
                break
        else:
            _HOST_GPU_FAILED_AT = time.monotonic()
    return _HOST_GPU_NAMES or None


def device_on_host(label: str, names: Optional[List[str]] = None) -> Optional[bool]:
    """Does a GPU matching the MC2_VK_DEVICE substring `label` exist on this host? None = unknown (do not second-guess)."""
    names = host_gpu_names() if names is None else names
    if not names:
        return None
    label = label.split("@")[0]
    tokens = (label.lower(),) + tuple(DEVICE_ALIASES.get(label, ()))
    return any(t in n for n in names for t in tokens)


GATE_DEFAULT_GPU = "AMD"   # the PC gate card: the one RX 7900 XTX since 12-16 (the RTX 2070 is gone); override per host with MC2_GATE_GPU
_NOT_A_GATE_GPU = ("microsoft basic", "remote display", "virtual", "parsec", "indirect display", "displaylink", "vnc")
_INTEGRATED = ("intel", "uhd graphics", "hd graphics", "iris")
_VENDORS = ("nvidia", "amd", "radeon", "intel")


def gate_device(names: Optional[List[str]] = None, env: Optional[dict] = None) -> tuple:
    """(MC2_VK_DEVICE selector, adapter name) for the gate's game rows, chosen by detection, not by a hardcoded card.

    Order: MC2_GATE_GPU (substring) when set, else GATE_DEFAULT_GPU ("2070": the PC behaviour) when this host has it; else
    the host's own discrete GPU (the single GPU of a one-card host; a discrete card beats an iGPU); the selector is then the
    vendor token when it is unique among the adapters, else the full adapter name. An explicit MC2_GATE_GPU that is absent
    is an error (the owner asked for that card). Unreadable host GPU list = (selector, None): unverified, callers decide.
    Raises RuntimeError when the host has no usable GPU or the explicit card is missing."""
    env = os.environ if env is None else env
    explicit = (env.get("MC2_GATE_GPU") or "").strip()
    want = explicit or GATE_DEFAULT_GPU
    names = host_gpu_names() if names is None else names
    if not names:
        return want, None
    real = [n for n in names if not any(t in n.lower() for t in _NOT_A_GATE_GPU)]
    if not real:
        raise RuntimeError(f"no usable GPU on this host (adapters: {', '.join(names)})")
    hit = [n for n in real if device_on_host(want, [n.lower()])]
    if hit:
        return want, hit[0]
    if explicit:
        raise RuntimeError(f"host gate GPU {explicit!r} (MC2_GATE_GPU) missing; adapters: {', '.join(names)}")
    discrete = [n for n in real if not any(t in n.lower() for t in _INTEGRATED)] or real
    name = discrete[0]
    token = next((v for v in _VENDORS if v in name.lower()), None)
    unique = token and sum(token in n.lower() for n in real) == 1
    return ("NVIDIA" if token == "nvidia" else "AMD" if token in ("amd", "radeon") else token) if unique else name, name


def host_lane_device(devices: Optional[tuple] = None, names: Optional[List[str]] = None) -> Optional[str]:
    """First configured device present on this host, with the merge laptop detected separately."""
    devices = lane_devices() if devices is None else devices
    names = host_gpu_names() if names is None else names
    if not names:
        return devices[0]
    return next((d for d in devices if device_on_host(d, names)),
                "NVIDIA" if device_on_host("NVIDIA", names) else None)


def slot_device(slot: int) -> str:
    devices = lane_devices()
    return devices[slot % len(devices)]


def vram_usage_by_selector() -> dict:
    """{"<name>@<uuid>": dedicated VRAM bytes in use}; {} when the counters are unavailable."""
    try:
        ga = _gpu_adapters()
        usage = ga.dedicated_usage()
        return {ga.selector(r): usage[r["luid"]] for r in ga.adapters() if r["luid"] in usage}
    except Exception:
        return {}


def order_free_slots(free, slot_devices, usage_by_selector, secondary):
    """Free slots, least dedicated VRAM in use first; the non-display card breaks ties and is the whole order
    when usage is unknown for any of them. slot_devices: slot -> selector (callable or mapping)."""
    dev = slot_devices if callable(slot_devices) else slot_devices.__getitem__
    known = all(dev(i) in usage_by_selector for i in free)
    return sorted(free, key=lambda i: ((usage_by_selector[dev(i)] if known else 0), dev(i) != secondary))


def device_hint(env=None) -> Optional[str]:
    """The PC lease chooses the card; other hosts retain explicit device overrides."""
    if runtime_lane_adapter():
        source = os.environ if env is None else env
        return "2070" if source.get("MC2_VK_DEVICE") == "2070" else held_device()
    env = os.environ if env is None else env
    mode = (env.get("MC2_HARNESS_GPU") or "").lower()
    return pin_device(env.get("MC2_VK_DEVICE") or {"2070": "NVIDIA", "xtx": "AMD"}.get(mode) or None)


def _device_matches(slot: int, forced: str) -> bool:
    label = slot_device(slot)
    if "@" in label and "@" in forced:
        return label.partition("@")[2].lower() == forced.partition("@")[2].lower()
    label, low = label.split("@")[0], forced.split("@")[0].lower()
    return low in label.lower() or label.lower() in low or any(t in low for t in DEVICE_ALIASES.get(label, ()))


def eligible_slots(forced: Optional[str]) -> List[int]:
    """Slots a run may take: all of them, or only those whose device matches a forced device. A forced device that names no
    lane GPU at all (a farm laptop, a typo) is not filtered: the engine reports 'matches no accepted device'."""
    every = list(range(slot_count()))
    forced = forced or default_lane_device()
    if not forced:
        return every
    return [i for i in every if _device_matches(i, forced)] or every


@contextmanager
def keyed_by(device: Optional[str]):
    """Run lease calls keyed to `device` (the MC2_VK_DEVICE a child is about to get), so the lease, the queue and the core
    reservation follow the env the child actually receives and not this process's own. None = no change."""
    if not device:
        yield
        return
    prev = os.environ.get("MC2_VK_DEVICE")
    os.environ["MC2_VK_DEVICE"] = device
    try:
        yield
    finally:
        if prev is None:
            os.environ.pop("MC2_VK_DEVICE", None)
        else:
            os.environ["MC2_VK_DEVICE"] = prev


def slot_path(slot: int, path: Optional[Path] = None) -> Path:
    path = path or lease_path()
    return path if slot == 0 else path.with_name(path.stem + f".slot{slot}" + path.suffix)


def affinity_mask(slot: int) -> int:
    """One physical core (two SMT threads) per lane game, a different core per GPU slot (CPU_SPLIT game0/game1)."""
    width = cores_per_slot()
    if _places_share_cpus() and 0 <= slot < MAX_GAMES:   # the name of the place for the overlap check, also of older checkouts; the pin is game_group()
        return game_masks()[slot] if slot < 2 else 3 << 2 * slot
    if not 0 <= slot < 6 // max(2, width):
        raise ValueError("slot exceeds the physical game core budget")
    # The CPU_SPLIT masks describe the owner's PC only (W130 review): the laptop gate sets MC2_NO_CPU_PIN and keeps the legacy shape.
    if not redirected() and sys.platform == 'win32' and not os.environ.get("MC2_NO_CPU_PIN"):
        return game_masks()[slot % 2]
    return ((1 << (width * 2)) - 1) << (4 + slot * max(2, width) * 2)


CPU_SPLIT_PATH = Path("A:/Games/mc2-ops/CPU_SPLIT")
CPU_SPLIT_DEFAULT = {"game0": 0x0003, "game1": 0x000C, "compile": 0xFFF0}   # 5800X3D: SMT siblings are adjacent (2k, 2k+1); 2 cores for games, 6 for compiles


def _cpu_split() -> dict:
    """{"game0", "game1", "compile"} masks from A:/Games/mc2-ops/CPU_SPLIT (same file and defaults as tools/lint_slots.cpu_masks)."""
    try:
        return parse_cpu_split(CPU_SPLIT_PATH.read_text())
    except OSError:
        return dict(CPU_SPLIT_DEFAULT)


def parse_cpu_split(text: str) -> dict:
    """Same grammar as tools/lint_slots.parse_cpu_split (a test holds them equal). The old `lane=` mask is accepted for one window
    as `compile` when the file has no compile line; the old `gate=` mask has no meaning any more and is ignored. An unknown key or a bad value raises ValueError."""
    masks, legacy_lane = dict(CPU_SPLIT_DEFAULT), None
    for n, line in enumerate(text.splitlines(), 1):
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        k, eq, v = line.partition("=")
        k, v = k.strip(), v.strip()
        if not eq or k not in (*masks, "lane", "gate"):   # p31: a typo (gameO=, complie=) silently kept the default mask
            raise ValueError(f"CPU_SPLIT line {n}: unknown key {k!r} (known: game0, game1, compile; legacy lane, gate)")
        try:
            value = int(v, 0)
        except ValueError:
            raise ValueError(f"CPU_SPLIT line {n}: {k}={v!r} is not an integer mask") from None
        if k in masks:
            masks[k] = value
        elif k == "lane":
            legacy_lane = value
    if legacy_lane and not re.search(r"^\s*compile\s*=\s*\S", text, re.M):
        masks["compile"] = legacy_lane
    return masks


def game_masks() -> List[int]:
    masks = _cpu_split()
    return [masks["game0"], masks["game1"]]


def _places_share_cpus() -> bool:
    return not redirected() and sys.platform == "win32" and not os.environ.get("MC2_NO_CPU_PIN") and games_per_card() > 1


def game_group() -> int:
    """The CPUs all small games share: those of both game cores and the ones CPU_SPLIT keeps free of compiles."""
    return ((1 << (os.cpu_count() or 1)) - 1) & ~_cpu_split()["compile"] | game_masks()[0] | game_masks()[1]


def game_cores():
    """The logical CPUs the lane games may use (the union of both per-game cores); every compile runs on the rest (CPU_SPLIT compile)."""
    union = game_masks()[0] | game_masks()[1]
    return [c for c in range(union.bit_length()) if union >> c & 1]


@contextmanager
def _queue_lock():
    path = lease_path().with_suffix(".queue.lock")
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("a+b") as fh:
        with host_os.file_lock(fh):
            yield


@contextmanager
def _after_the_lock(log: Callable[[str], None]):
    """A log function whose messages are printed when the block ends. For a block that holds the queue lock: a print into a pipe that nobody reads
    blocks for ever, and with the lock in hand that stopped every launch on the PC."""
    said: List[str] = []
    try:
        yield said.append
    finally:
        for message in said:
            log(message)


def _records():
    records = [(slot_path(i), _read(slot_path(i))) for i in range(6)]
    return [(p, None if r and r.get("legacy_guard") else r) for p, r in records]


def _remove_records(records):
    """Keep a legacy-visible owner until the last slot releases."""
    removed = {p for p, r in records if _read(p) == r}
    if any(r.get("merge") for p, r in records if r and p in removed):
        try:
            _write_record(follow_path(), _stamp("at"))   # the merge's next game is near: see FOLLOW_S
        except OSError:
            pass                                         # a full disk must not keep the card
    survivors = [(p, r) for p, r in _records() if p not in removed and _holder_alive(r)]
    global_path = lease_path()
    global_rec = _read(global_path)
    guard = global_rec and global_rec.get("legacy_guard")
    if survivors and not global_path.exists():
        taken, _ = _try_take(global_path, "slot compatibility guard")
        guard = taken
    if survivors and (global_path in removed or guard):
        _write_record(global_path, dict(survivors[0][1], legacy_guard=True))
        removed.discard(global_path)
    for p in removed:
        _retry_file_change(p.unlink, missing_ok=True)
    if not survivors and guard:
        _retry_file_change(global_path.unlink, missing_ok=True)


def _ours(rec):
    return bool(rec and _holder_alive(rec) and (rec.get("pid") == os.getpid() or _batch_member(rec)))


def _exclusive(value=None):
    return os.environ.get("MC2_HOST_LEASE_EXCLUSIVE") == "1" if value is None else value


def _game_mask(records, ours) -> int:
    """Borrow both game cores only while no other live lease holds one."""
    mask = 0
    for rec in ours:
        mask |= rec.get("affinity_mask", 3 << (4 + rec.get("slot", 0) * 2))
    if not redirected() and sys.platform == 'win32':
        if _places_share_cpus() and not any(rec.get("exclusive") for rec in ours):
            return game_group()
        reserved = sum(1 << c for c in game_cores())
        mask = ((mask & reserved) or reserved) if any(r not in ours for r in records) else reserved
    return mask


def frame_jobs_workers():
    """MC2_FRAME_JOBS_WORKERS for an engine on the held cores: one worker per logical CPU of the game mask beyond main's.
    The engine default (hw/2, clamped 2..6) assumes a whole machine; a lane game owns the slot's logical CPUs (both game
    slots while it is the sole game, see _game_mask). None when no lease is held."""
    live = [r for _, r in _records() if _holder_alive(r)]
    ours = [r for r in live if _ours(r)]
    if not ours:
        return None
    mask = _game_mask(live, ours)
    workers = max(1, mask.bit_count() - 1) if mask else None
    return min(workers, 3) if workers and _places_share_cpus() else workers     # as for a sole game on both game cores: the group has other games too


TIMING_PRIORITY_ENV = "MC2_GAME_PRIORITY"   # set by profile_4k for an XTX timing capture: the game runs NORMAL / ABOVE_NORMAL on its pinned cores
TIMING_PRIORITY_CLASSES = {"NORMAL": 0x20, "ABOVE_NORMAL": 0x8000}


def _set_affinity(handle, pid, mask) -> None:
    if sys.platform == "win32":
        import ctypes
        from ctypes import wintypes
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel.SetProcessAffinityMask.argtypes = [wintypes.HANDLE, ctypes.c_size_t]
        kernel.SetProcessAffinityMask.restype = wintypes.BOOL
        if not kernel.SetProcessAffinityMask(handle, mask):
            raise ctypes.WinError(ctypes.get_last_error())
        kernel.GetProcessAffinityMask.argtypes = [wintypes.HANDLE, ctypes.POINTER(ctypes.c_size_t), ctypes.POINTER(ctypes.c_size_t)]
        kernel.GetProcessAffinityMask.restype = wintypes.BOOL
        actual, system = ctypes.c_size_t(), ctypes.c_size_t()
        if not kernel.GetProcessAffinityMask(handle, ctypes.byref(actual), ctypes.byref(system)):
            raise ctypes.WinError(ctypes.get_last_error())
        if actual.value != mask:
            raise RuntimeError(f"engine affinity mismatch: requested {mask:#x}, applied {actual.value:#x}")
    elif hasattr(os, "sched_setaffinity"):
        os.sched_setaffinity(pid, {i for i in range(max(os.cpu_count() or 0, mask.bit_length()) ) if mask & (1 << i)})   # every logical CPU of the host, never a fixed 16 (the box has 64)
    priority = "BELOW_NORMAL" if sys.platform == "win32" else "inherited"
    boost = (os.environ.get(TIMING_PRIORITY_ENV) or "").upper()
    if sys.platform == "win32" and boost in TIMING_PRIORITY_CLASSES:   # timing capture only: lane functional games stay BELOW_NORMAL
        kernel.SetPriorityClass.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        kernel.SetPriorityClass.restype = wintypes.BOOL
        if kernel.SetPriorityClass(handle, TIMING_PRIORITY_CLASSES[boost]):
            priority = boost
    print(f"[host-affinity] pid={pid} mask={mask:#x} logical_cpus={mask.bit_count()} priority={priority}", file=sys.stderr, flush=True)


def _refresh_game_affinity() -> None:
    """Called under the queue lock: narrow a running sole game before admitting a neighbour.
    An engine this lease cannot open or pin (another lane's game, WinError 5) is skipped with one log line
    per pid and the rest is pinned; an error on our own engine still raises."""
    if redirected() or sys.platform != "win32" or os.environ.get("MC2_NO_CPU_PIN"):
        return
    import ctypes
    from ctypes import wintypes
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    live = [(p, r) for p, r in _records() if _holder_alive(r)]
    for path, rec in live:
        mask = _game_mask([r for _, r in live], [rec])
        for child in rec.get("engines", []):
            pid = child["pid"]
            if child.get("created") is None or child_registry.process_create_time(pid) != child["created"]:
                continue
            handle = kernel.OpenProcess(0x1200, False, pid)  # SET_INFORMATION | QUERY_LIMITED_INFORMATION
            if not handle:
                if child_registry.pid_alive(pid):
                    err = ctypes.WinError(ctypes.get_last_error())
                    if _ours(rec):
                        raise err
                    _log_default(f"[host-affinity] skipped pid {pid}: cannot open ({err})")
                continue
            try:
                # Recheck after opening: never change a reused PID's affinity.
                if child_registry.process_create_time(pid) == child["created"]:
                    try:
                        _set_affinity(handle, pid, mask)
                    except (OSError, RuntimeError) as err:
                        if not child_registry.pid_alive(pid):
                            continue
                        if _ours(rec):
                            raise
                        _log_default(f"[host-affinity] skipped pid {pid}: cannot pin ({err})")
            finally:
                kernel.CloseHandle(handle)


def apply_affinity(proc) -> None:
    """Pin an engine or its launcher and remember its identity for lease transitions."""
    # The Linux box's slot.sh already assigned game cores with taskset.
    if sys.platform == "linux" and os.environ.get("MC2_SLOT") is not None:
        return
    if os.environ.get("MC2_NO_CPU_PIN"):
        print(f"[host-affinity] pid={proc.pid} mask=unrestricted priority=BELOW_NORMAL pin=off", file=sys.stderr, flush=True)
        return
    with _queue_lock():
        live = [(p, r) for p, r in _records() if _holder_alive(r)]
        ours = [(p, r) for p, r in live if _ours(r)]
        if not ours:
            return
        try:
            _set_affinity(int(proc._handle) if sys.platform == "win32" else None, proc.pid,
                          _game_mask([r for _, r in live], [r for _, r in ours]))
            if not redirected() and sys.platform == "win32":
                path, rec = ours[0]
                children = [c for c in rec.get("engines", []) if child_registry.process_create_time(c["pid"]) == c.get("created")]
                children.append({"pid": proc.pid, "created": child_registry.process_create_time(proc.pid)})
                _write_record(path, dict(rec, engines=children))
        except BaseException:
            proc.kill()
            raise


class HostLeaseBusy(RuntimeError):
    """Another lane holds the host lease, or a game this process did not start is still running."""


class LockOrderError(RuntimeError):
    """This process asked for a host slot while it holds a deploy-folder lease (see LOCK ORDER above). Never retried."""


def _folders_held_here() -> List[str]:
    """Deploy-folder leases this process holds, read from the shared registry. A process can only hold one through
    deploy_lease.acquire_lease, so deploy_lease is already loaded when it matters; no import here (the batch holder runs
    this file as a script, where deploy_lease's package imports fail)."""
    held: List[str] = []
    for name in ("scripts.smoke_lib.deploy_lease", "smoke_lib.deploy_lease", "deploy_lease"):
        mod = sys.modules.get(name)
        if mod is not None and hasattr(mod, "held_by_pid"):
            held += [f for f in mod.held_by_pid(os.getpid()) if f not in held]
    return held


def waiting_ticket(pid: int) -> Optional[dict]:
    """The live slot-queue ticket of `pid` (it is waiting for a host slot), else None."""
    return next((t for t in _tickets() if t.get("pid") == pid), None)


def _log_default(m: str) -> None:
    print(m, file=sys.stderr, flush=True)


def redirected() -> bool:
    """True when a private lease file is in use (a test): the host's real engines are then not this process's business."""
    return bool(os.environ.get(PATH_ENV))


def lease_path() -> Path:
    """One lease file set for the whole PC: slot i = lane GPU i = game core i."""
    return _base_lease_path()


def _base_lease_path() -> Path:
    override = os.environ.get(PATH_ENV)
    if override:
        return Path(override)
    if "pytest" in sys.modules:
        raise RuntimeError(f"a test reached the real host lease {LEASE_PATH}; the conftest.py files set {PATH_ENV} to a private file")
    return LEASE_PATH


_off_logged = False


def disabled(log: Callable[[str], None] = _log_default) -> bool:
    """True only for the owner: MC2_HOST_LEASE=off with MC2_OWNER_NO_LEASE=1. Never follows the cursor-guard test switch."""
    global _off_logged
    if os.environ.get(OFF_ENV, "").lower() != "off":
        return False
    if os.environ.get(OWNER_ENV) == "1":
        return True
    if not _off_logged:
        _off_logged = True
        log(f"[host-lease] {OFF_ENV}=off ignored: it needs {OWNER_ENV}=1 (owner only); leasing as usual")
    return False


def _read(path: Path) -> Optional[dict]:
    try:
        data = path.read_bytes()
        value = json.loads(data.decode("utf-8"))
        return value if isinstance(value, dict) else None
    except (OSError, ValueError):
        return None




QUIET_PATH = Path("A:/Games/mc2-ops/GATE_QUIET.json")
QUIET_OVERRIDE_ENV = "MC2_GATE_QUIET_OVERRIDE"   # "1" (set by an explicit --override-gate-quiet flag, owner only) lets one run through
QUIET_RC = 75                                     # exit code of a launcher that refused: distinct from lease-busy (4)


class GateQuiet(HostLeaseBusy):
    """A merge gate is running its full pass: lane game runs are refused outright, not queued (W114 lost 2 h to two 3600 s lease waits)."""
    rc = QUIET_RC


def gate_window_path() -> Path:
    return _base_lease_path().with_suffix(".gate.json") if redirected() else QUIET_PATH


def open_gate_window(head: str = "", window: str = "") -> None:
    """Called by the merge gate for its whole run: lane (non-gate) game runs are refused while this marker is live."""
    pid = os.getpid()
    held = _read(gate_window_path())
    if held and held.get("pid") != pid and _holder_alive(held):
        # Only the pid that wrote the marker owns it: a concurrent `merge_gate --publish` / `--drop-candidate` must not take over (and then delete) the running gate's marker.
        _log_default(f"[host-lease] gate quiet marker is held by live gate pid {held.get('pid')}; not overwriting it")
        return
    _write_record(gate_window_path(), {"pid": pid, "created": child_registry.process_create_time(pid), "started": time.time(),
                                       "head": head, "window": window, "cmdline": " ".join(sys.argv)[:300]})


def close_gate_window() -> None:
    rec = _read(gate_window_path())
    if rec and rec.get("pid") == os.getpid():
        try:
            gate_window_path().unlink()
        except OSError:
            pass


@contextmanager
def gate_capture_lease(head: str = "", window: str = ""):
    """Per-stage exclusive capture lease (p29 cut 1): the quiet marker exists only while a capture stage runs, never for the whole window.
    Lane game runs on the gate GPU queue on the normal lease the rest of the time; lanes on the other GPU were never affected.
    With two places on the card there is no marker: the stage's batch has one, a lane's small game may have the other (owner 12-23)."""
    if not redirected() and slot_count() > 1:
        yield
        return
    open_gate_window(head, window)
    try:
        yield
    finally:
        close_gate_window()


def check_gate_quiet(log: Callable[[str], None] = _log_default) -> None:
    """Raise GateQuiet when a live gate (not this process, not one of its children) holds the quiet marker. A stale one is logged and ignored."""
    rec = _read(gate_window_path())
    if not rec or rec.get("pid") == os.getpid() or os.environ.get("MC2_IN_GATE") == "1" or os.getppid() == rec.get("pid"):
        return                                   # a run on the lane's GPU never waits for the gate
    if os.environ.get(QUIET_OVERRIDE_ENV) == "1":
        log(f"[host-lease] GATE QUIET overridden ({QUIET_OVERRIDE_ENV}=1): gate pid {rec.get('pid')}")
        return
    if not _holder_alive(rec):
        log(f"[host-lease] ignoring stale gate quiet marker (gate pid {rec.get('pid')} is dead)")
        return
    since = time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(float(rec.get("started", 0))))
    raise GateQuiet(f"GATE QUIET: the PC gate fallback holds both lane GPUs, refusing game run (gate pid {rec.get('pid')} since {since}, head {rec.get('head') or '?'}, "
                    f"window {rec.get('window') or '?'}); retry after the gate or pass the explicit override flag")


_made_room_until = 0.0   # this launch gave its lease to a waiting merge row: until then the marker makes it wait, not fail


def _made_room(wait_s: Optional[float] = None) -> None:
    global _made_room_until
    _made_room_until = time.monotonic() + (YIELD_WAIT_S if wait_s is None else wait_s)


def _pass_gate_quiet(log: Callable[[str], None] = _log_default) -> None:
    """check_gate_quiet; but a launch that made room for the merge (GUARD batch-yield) waits the capture stage out it made room for. It holds no
    ticket meanwhile, so the gate's stages keep first call."""
    global _made_room_until
    while True:
        try:
            check_gate_quiet(log)
            _made_room_until = 0.0
            return
        except GateQuiet:
            left = _made_room_until - time.monotonic()
            if left <= 0 or not bounded_wait.wait_until(lambda: "the merge gate's capture stage runs" if gate_window_blocks() else "",
                                                        "host game lease", left, log=log):
                raise


def gate_window_blocks(now: Optional[float] = None) -> bool:
    """True while a live gate (not this process) holds the window and the marker is inside its TTL."""
    rec = _read(gate_window_path())
    if not rec or rec.get("pid") == os.getpid() or not _holder_alive(rec) or os.environ.get(QUIET_OVERRIDE_ENV) == "1":
        return False
    return True                                  # pid alive (and same create time) is the only staleness test: a gate may run for hours


# ---------------------------------------------------------------- ages (launch queue slice 4, 12-22)
# WHY: a record's age decides whether a batch is dead, a lane a hog, a waiter frozen. By the wall clock, a jump forward (a time sync, a PC that wakes
# up) made every one of them old at once: a living batch lost the card under its running game. So a stamp is written twice: `<field>` by the wall
# clock, for people and for older checkouts, and `<field>_boot` by the clock of this boot, which decides wherever it is there.
_boot = host_os.boot_clock


def _stamp(field: str, wall: Optional[float] = None) -> dict:
    return {field: time.time() if wall is None else wall, field + "_boot": _boot()}


def _age(rec: dict, field: str, unknown: float = float("inf"), now: Optional[float] = None) -> float:
    """Seconds since the stamp `field`; `unknown` when it has none. `now`: the wall clock, for the stamps of older checkouts."""
    boot, wall = _number(rec.get(field + "_boot"), -1.0), _number(rec.get(field), float("nan"))
    if boot >= 0:
        return max(0.0, _boot() - boot)
    return unknown if wall != wall else (time.time() if now is None else now) - wall


def _left(rec: dict, field: str, now: Optional[float] = None) -> float:
    """Seconds until the stamp `field`, which lies ahead (an end)."""
    boot = _number(rec.get(field + "_boot"), -1.0)
    return boot - _boot() if boot >= 0 else _number(rec.get(field), 0.0) - (time.time() if now is None else now)


def _holder_alive(rec: Optional[dict]) -> bool:
    if not rec:
        return False
    if rec.get("batch") and "heartbeat" in rec:
        if _age(rec, "heartbeat") > HEARTBEAT_MAX_AGE_S or _owner_alive(rec) is False:
            return False
    try:
        pid = int(rec.get("pid", 0))
    except (TypeError, ValueError):
        return False
    if not child_registry.pid_alive(pid):
        return False
    created = rec.get("created")
    now = child_registry.process_create_time(pid)
    return created is None or now is None or str(created) == str(now)


def _try_take(path: Path, label: str) -> Tuple[bool, Optional[dict]]:
    """Claim a complete record so legacy readers never mistake publication for a dead owner."""
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + f".{os.getpid()}.take.tmp")
    tmp.write_text(json.dumps({"pid": os.getpid(), "created": child_registry.process_create_time(os.getpid()),
                               "label": label, "cwd": os.getcwd(), "argv": sys.argv[:3], **_stamp("since")}), encoding="utf-8")
    try:
        for _ in range(3):
            try:
                os.link(tmp, path)
            except FileExistsError:
                rec = _read(path)
                if rec is None:
                    return False, None
                if rec.get("pid") == os.getpid() or (_batch_member(rec) and _holder_alive(rec)):
                    return True, None
                if _holder_alive(rec):
                    return False, rec
                if _read(path) == rec:
                    _retry_file_change(path.unlink, missing_ok=True)
                continue
            return True, None
        return False, _read(path)
    finally:
        _retry_file_change(tmp.unlink, missing_ok=True)


_priority_held = False


def _keep_priority(on: bool) -> None:
    """Whoever holds a game slot is not idle: a merge row waits for that slot (console_child.hold_priority)."""
    global _priority_held
    if on != _priority_held:
        host_os.keep_priority(on)
        _priority_held = on


def release() -> None:
    """Give the lease back if this process holds it."""
    with _queue_lock():
        lost = _lost_locked()
        _remove_records([(p, r) for p, r in _records() if r and r.get("pid") == os.getpid()])
        _refresh_game_affinity()
    _keep_priority(False)
    _close_hold(lost)


def game_over(proc=None, log: Callable[[str], None] = _log_default) -> bool:
    """The last game this process starts has ended; what is left is reading, comparing and writing files. The card goes to the next in line now, not
    when the process ends. 12-23: 41 % of the card time of picture series and 14 % of captures was that work [launch-history against the files' times].
    A lane's group of games ends here with its last row (LAST_GAME_ENV), or when it is too old to start another game; any other batch stays.
    A merge's row keeps it to its end: the time in which the card waits for the merge's next game (FOLLOW_S) starts there.
    With `proc` still running nothing is given back. A caller that is wrong about "last" loses its place in the line, nothing else: the next launch
    asks for the card again. -> True when the card was given back."""
    if _merge_row() or (proc is not None and proc.poll() is None):
        return False
    if lost_lease():
        return False                     # taken away before: release() at the end says so, and the run has no verdict
    rec = next((r for _, r in _records() if _batch_member(r) and _holder_alive(r)), None)
    if rec:
        tag = str(rec["batch"])
        if not tag.startswith(LANE_GROUP) or not (os.environ.get(LAST_GAME_ENV) == tag or _age(rec, "since", 0.0) >= GROUP_START_S):
            return False
        _process_state().pop("member", None)     # given back, not lost
        release_batch(tag)
    elif holds():
        release()
    else:
        return False
    log("[host-lease] the last game has ended: the card goes to the next in line")
    return True


# ---------------------------------------------------------------- a hold that was taken away
# WHY: a merge gate breaks the lease of a lane that holds it over HOG_S (12-22 03:55: a run_smoke of slot08 lost it after 193 s). Nothing told the
# lane: its game went on beside the gate's, and its result read as a normal verdict.

def _process_state() -> dict:
    """What this process knows about its own hold. One dict for every copy of this module in the process (it is imported as
    scripts.smoke_lib.host_lease, smoke_lib.host_lease and host_lease), or one copy's release() would look like a theft to another."""
    return sys.__dict__.setdefault("_mc2_host_lease", {})


def taken_path() -> Path:
    return lease_path().with_suffix(".taken.json")


def _plays(rec: dict) -> Optional[bool]:
    """Does a game started under `rec` run now? None = nobody can tell (a test, a failed scan, a lane game that belongs to no lease)."""
    if redirected():
        return None
    engines = _host_engines()
    if ENUM_FAILED in engines:
        return None
    if any(_managed_engine(pid, [rec]) for pid, _ in engines):
        return True
    return None if unleased_lane_engines([r for _, r in _records() if _holder_alive(r)]) else False


def _note_taken(rec: dict, why: str, game: Optional[bool] = None, over: bool = False, hog: bool = False) -> None:
    """Under the queue lock: leave word for whoever plays under `rec`, whose record goes. `game`: see _plays. `over`: a batch that ended, which is no
    loss for its holder but one for a member that still plays. `hog`: a merge took the card from a lane. The last 20 are kept."""
    old = (_read(taken_path()) or {}).get("taken")
    rows = [r for r in old if isinstance(r, dict)][-19:] if isinstance(old, list) else []
    try:
        _write_record(taken_path(), {"taken": rows + [{**{k: rec.get(k) for k in ("pid", "created", "id")}, **_stamp("at"), "why": why, "game": game,
                                                       "over": over, "hog": hog}]})
    except OSError:
        pass                # the holder still sees that its record is gone


def _note_for(hold: dict) -> Optional[dict]:
    notes = (_read(taken_path()) or {}).get("taken")
    return next((n for n in reversed(notes if isinstance(notes, list) else []) if isinstance(n, dict) and n.get("pid") == hold["pid"]
                 and n.get("id") == hold["id"]), None)


def _my_hold() -> Optional[dict]:
    """What this process plays under: the record it was given ("held"), or the batch it joined ("member"). `launched`: None = nobody knows, False =
    no game yet, else when its last game was started."""
    state = _process_state()
    return next((h for h in (state.get("held"), state.get("member")) if h and h["path"] == str(lease_path())), None)


def _join_batch(label: str) -> None:
    """Remember the batch this launch plays in: it may end (its limit, a release, a dead owner) while the game runs."""
    rec = next((r for _, r in _records() if _batch_member(r) and _holder_alive(r)), None)
    old = _process_state().get("member")
    if rec and not (old and old["path"] == str(lease_path()) and (old["pid"], old["id"]) == (rec.get("pid"), rec.get("id"))):
        _process_state()["member"] = {"path": str(lease_path()), "pid": rec.get("pid"), "id": rec.get("id"), "label": label, "batch": rec.get("batch") or "?",
                                      "launched": False, "lost": "", "note": None}


def _lost_locked() -> str:
    """'' while the record this process plays under is there (or there is none), else why not. The caller holds the queue lock: no writer is half
    way through a record."""
    hold = _my_hold()
    if not hold or hold["lost"]:
        return hold["lost"] if hold else ""
    unreadable = False
    for attempt in range(3):
        if attempt:
            time.sleep(0.05)
        if any(r and r.get("pid") == hold["pid"] and r.get("id") == hold["id"] for _, r in _records()):
            return ""
        unreadable = any(slot_path(i).exists() and _read(slot_path(i)) is None for i in range(6))
        if not unreadable:
            break
    note = hold["note"] = _note_for(hold)
    why = (note["why"] if note else "the lease file cannot be read" if unreadable else
           "its lease record is gone (an older checkout broke it, or it was removed by hand)")
    hold["lost"] = f"batch {hold['batch']}: {why}" if hold.get("batch") else why
    return hold["lost"]


def lost_lease() -> str:
    """'' while this process still has the lease it was given or the batch it joined (or has none), else who took it. Ask when the game has ended and
    before release(): a game whose lease was taken away ran beside another one, so its run has no verdict."""
    with _queue_lock():
        return _lost_locked()


def _beside(hold: dict, note: Optional[dict]) -> bool:
    """Did a game of this lost hold run after the loss, beside whoever has the card now? Yes unless it is known that none did: a tool keeps the card
    while it compares pictures, and what it played before that stands. A game that was just being started is not in the scan yet."""
    launched = hold.get("launched")
    if launched is False:
        return False
    return not note or note.get("game") is not False or (launched is not None and _age(note, "at") > _boot() - launched - 10)


def _close_hold(lost: str = "") -> None:
    """This process's hold is over: close its history row, and say so when it was taken away."""
    hold, state = _my_hold(), _process_state()
    if not hold:
        return
    member = hold is state.get("member")
    del state["member" if member else "held"]
    void = bool(lost) and _beside(hold, hold["note"])
    if void:
        _log_default(f"[host-lease] VOID: {hold['label']} lost the host game lease ({lost}); a game that ran since then has no verdict, run it again")
        if _launch_queue().part_on("checks"):
            state["void"] = f"{hold['label']} lost the host game lease ({lost})"      # _void_exit
    elif lost:
        _log_default(f"[host-lease] {hold['label']} lost the host game lease ({lost}); no game of it ran then")
    if member:
        return
    if hold["row"]:
        hold["row"].end("ENV:lease-lost" if void else None, lost or "the tool's own log has the verdict")
    _publish()


VOID_RC = 8      # = run_smoke.RC_VOID


def _void_exit() -> None:
    """The last thing a launcher does: exit 8 instead of its own code when the card was taken from one of its games. WHY here: some thirty tools start
    games, and until 12-22 all but run_smoke printed VOID and then ended as a pass. merge_gate.INFRA_RE reads the line. Registered when this module is
    loaded (nofocus loads it first), so a tool's own exit handlers have run by now; os._exit is the only way to change the code from here."""
    state = _process_state()
    try:
        if _my_hold():
            release()                    # a member of a batch has no release of its own
    except Exception as exc:  # noqa: BLE001 the end of a process: say it, never fail in it
        print(f"[host-lease] the end of this process could not check its lease ({type(exc).__name__}: {exc})", file=sys.stderr, flush=True)
    why = state.pop("void", "")
    if why and "pytest" not in sys.modules:
        print(f"[runner] VOID: {why}; this run has no verdict, run it again", file=sys.stderr, flush=True)
        sys.stdout.flush()
        os._exit(VOID_RC)


if not _process_state().get("exit_check"):      # once per process, whatever name this module is imported under
    _process_state()["exit_check"] = True
    atexit.register(_void_exit)


_registered = False


def held_device() -> Optional[str]:
    """The acquired slot's GPU; a PC exclusive hold launches on the non-display XTX."""
    records = [rec for _, rec in _records() if _ours(rec)]
    if records and runtime_lane_adapter() and any(r.get("exclusive") for r in records):
        if one_card_mode():   # the kill-switch card, not always the non-display one
            return lane_devices()[0]
        selector = _gpu_adapters().selector
        return selector(runtime_lane_adapter())
    return records[0].get("device") if len(records) == 1 and not records[0].get("exclusive") else None


def holds() -> bool:
    """True when this process already holds the lease, itself or as a member of the live batch named by MC2_HOST_LEASE_BATCH."""
    return any(_ours(rec) for _, rec in _records())


def holds_alone() -> bool:
    """True when the lease is this process's own, so release() gives it back (a batch's lease stays with the batch's holder)."""
    return any(rec and rec.get("pid") == os.getpid() and not rec.get("batch") for _, rec in _records())


def holds_xtx_timing() -> bool:
    return any(_ours(rec) and rec.get("exclusive") and rec.get("label") == "profile-4k XTX timing"
               for _, rec in _records())


def _batch_member(rec: Optional[dict]) -> bool:
    """True when `rec` is a batch lease whose tag this process carries in MC2_HOST_LEASE_BATCH."""
    tag = os.environ.get(BATCH_ENV, "")
    return bool(rec and tag and rec.get("batch") == tag)


def _ancestor_pids() -> set:
    """Pids of this process's ancestors (empty when psutil or the chain is unavailable)."""
    try:
        import psutil
        return {p.pid for p in psutil.Process(os.getpid()).parents()}
    except Exception:
        return set()


def _parent_batch(rec: Optional[dict]) -> bool:
    """True when `rec` is a live batch owned by an ancestor of this process that this process is not a member of."""
    owner = rec.get("owner_pid") if rec else None
    return bool(rec and rec.get("batch") and owner and not _batch_member(rec) and owner in _ancestor_pids())


def _describe(rec: Optional[dict]) -> str:
    rec = rec or {}
    now = time.time()
    def age(field):
        return f"{max(0, now - rec[field]):.0f}s" if field in rec else "unknown"
    return (f"{rec.get('label', 'unknown holder')} pid={rec.get('pid', '?')} "
            f"age={age('since')} heartbeat_age={age('heartbeat')} cwd={rec.get('cwd', '?')!r}")


#: Stands in for the engine list when the host process scan failed or was incomplete: it blocks like a running game, so a failed
#: safety check never reads as a free host (Astra #67). pid 0 is never an engine and never a kill target.
ENUM_FAILED = (0, "process-enumeration-failed")


def _host_engines() -> List[Tuple[int, str]]:
    """Every engine on the host as (pid, image), or [ENUM_FAILED] when the scan could not be completed."""
    try:
        return list(child_registry.engine_processes(strict=True))
    except OSError:
        return [ENUM_FAILED]


def engine_inventory() -> List[Tuple[int, str]]:
    """Every engine on the host, lane installs included: what idle reclamation looks at (a live lane engine is not an idle holder,
    Astra #65). Empty under a private lease file."""
    return [] if redirected() else _host_engines()


def foreign_engines() -> List[Tuple[int, str]]:
    """Engines running on the host as (pid, image). Empty under a private lease file: a test never looks at the real host."""
    if redirected():
        return []
    # An engine running from a lane's scratch, slot or install is a lane's process, not the owner's game (a hung lane editor must not
    # block every other lane); an image path that cannot be read still counts as foreign.
    engines = [(pid, image) for pid, image in _host_engines()
               if (pid, image) == ENUM_FAILED or not host_os.is_lane_image(child_registry.image_path(pid))]
    try:
        import psutil
    except ImportError:
        return engines
    blocking = []
    for pid, image in engines:
        if (pid, image) == ENUM_FAILED:
            blocking.append((pid, image))
            continue
        try:
            # These simulation-only runs open no GPU device and intentionally take no slot.
            if image.lower() in ("mc2.exe", "mc2") and "--headless" in psutil.Process(pid).cmdline():
                continue
        except (psutil.Error, OSError):
            pass  # An unreadable process still blocks; never infer that it is headless.
        blocking.append((pid, image))
    return blocking


def _holder_tag(rec: Optional[dict]) -> str:
    """The batch/lane tag of a record: `merge-gate-123` for `batch merge-gate-123`, else the label as written."""
    tag = str(rec.get("batch") or rec.get("label") or "") if rec else ""
    return tag[len("batch "):] if tag.startswith("batch ") else tag


def _owner_alive(rec: dict) -> Optional[bool]:
    """Liveness of the process that started a batch: None when the record predates owner tracking, else True/False.
    The creation time guards against a recycled pid."""
    try:
        pid = int(rec.get("owner_pid") or 0)
    except (TypeError, ValueError):
        return False
    if pid <= 0:
        return None
    if not child_registry.pid_alive(pid):
        return False
    created = rec.get("owner_created")
    now = child_registry.process_create_time(pid)
    return created in (None, "", "None") or now is None or str(created) == str(now)


def _reclaim_idle(live, engines, log):
    """A live holder with no engine on the host for IDLE_RECLAIM_S is stuck (2026-10-27: one blocked lanes for hours): drop it.
    A batch whose owner process is gone is an orphan (2026-11-11: a killed batch run left a holder for 2 h): drop it at once.
    A batch with a live owner but no engine is bounded by IDLE_RECLAIM_S; `merge*` holders get 20 minutes.
    First-seen-idle times live in a sidecar file (the slot records stay untouched)."""
    side, side_boot = lease_path().with_suffix(".idle.json"), lease_path().with_suffix(".idle-boot.json")   # the second by _boot(); older checkouts write the first
    now, seen, seen_boot, keep = time.time(), (_read(side) or {}), (_read(side_boot) or {}), []
    marks, marks_boot = {}, {}
    holders = [r for _, r in live]
    for p, rec in live:
        cur = _read(p)
        key = f"{rec.get('pid')}:{rec.get('created')}"
        # `engines` is the full inventory, lane installs included (Astra #65). Its own engines, and engines no live holder claims (the
        # owner's game, an unregistered or unleased lane run, a failed scan), keep a holder; another holder's engine does not.
        mine = [e for e in engines if _managed_engine(e[0], [cur or rec]) or not _managed_engine(e[0], holders)]
        if cur and cur.get("batch") and cur.get("heartbeat") is not None:
            mine = [e for e in engines if _managed_engine(e[0], [cur])]   # a live batch (it heartbeats): only ITS engines count, another lane's run does not keep it alive
        if not cur or cur.get("legacy_guard") or mine:
            keep.append((p, rec))
            continue
        if cur.get("batch") and _owner_alive(cur) is False:
            log(f"[host-lease] reclaimed orphan batch holder {_holder_tag(cur)} (owner pid {cur.get('owner_pid')} dead)")
            _note_taken(cur, f"the process that started the batch (pid {cur.get('owner_pid')}) is gone", game=False, over=True)
            _remove_records([(p, cur)])
            continue
        limit = MERGE_IDLE_TTL_S if _holder_tag(cur).startswith("merge") else BATCH_IDLE_S if cur.get("batch") else IDLE_RECLAIM_S
        idle = _boot() - _number(seen_boot[key], 0.0) if key in seen_boot else now - _number(seen.get(key), now)
        if idle > limit:
            log(f"[host-lease] reclaimed idle holder {_holder_tag(cur)} after {idle:.0f} s: {_describe(cur)}")
            _note_taken(cur, f"pid {os.getpid()} reclaimed it: no game ran under it for {idle:.0f} s", game=False)
            _remove_records([(p, cur)])
        else:
            marks[key], marks_boot[key] = seen.get(key, now), seen_boot.get(key, _boot() - idle)
            keep.append((p, rec))
    if marks != seen:
        _write_record(side, marks)
    if marks_boot != seen_boot:
        _write_record(side_boot, marks_boot)
    return keep


# ---------------------------------------------------------------- XTX timing reservation (owner 12-12)
# WHY: an exclusive timing window needs every slot free at once, and lanes keep taking new slots, so the timing run starved (2 attempts,
# both NOT RUN). A timing run posts ONE reservation first; while it is live NEW leases (any acquire: run_smoke, nofocus launches, gate rows,
# batch holds) wait, existing holders finish normally, then the timing run takes the exclusive window and drops the reservation (the
# exclusive lease itself keeps the rest out). Stale-safe: the record dies with its process and expires after RESERVE_TTL_S.
# SINCE 12-23 ONLY A MERGE'S RESERVATION KEEPS ANYBODY OUT. The line gives a timing run what it needed: at the head it admits nobody behind it. A lane's
# reservation shut every lane out while merge games went on: 150 lane-minutes of waiting in 6 hours, one 12 s smoke waited 748 s for it. profile_4k
# still posts one while it measures (the build side reads it); one that a checkout from before 12-23 posts early stops only checkouts of that age.
RESERVE_TTL_S = float(os.environ.get("MC2_TIMING_RESERVE_TTL_S") or 300)


def reserve_path() -> Path:
    return lease_path().with_suffix(".timing_reserve.json")


def timing_reservation(now: Optional[float] = None) -> Optional[dict]:
    """The live timing reservation (any process), else None. Dead owner or past expiry = no reservation."""
    rec = _read(reserve_path())
    return rec if rec and _holder_alive(rec) and _left(rec, "expires", now) > 0 else None


def reserved_by_other() -> Optional[dict]:
    """The live reservation of another lane. Its own process and its descendants (a timed gate row's game launcher) are not 'other'."""
    rec = timing_reservation()
    return rec if rec and rec.get("pid") != os.getpid() and rec.get("pid") not in _ancestor_pids() else None


def reserve_timing(label: str, ttl_s: Optional[float] = None) -> bool:
    """Post the reservation (one at a time, host wide). True when this process holds it afterwards."""
    _launch_queue().refuse_timing()       # <ops>/NO_TIMING: no reservation either, it would freeze the other launches
    ttl = RESERVE_TTL_S if ttl_s is None else ttl_s
    with _queue_lock():
        cur = timing_reservation()
        if cur and cur.get("pid") != os.getpid():
            return False
        now = time.time()
        _write_record(reserve_path(), {"pid": os.getpid(), "created": child_registry.process_create_time(os.getpid()), "merge": _merge_row(),
                                       "label": label, "since": (cur or {}).get("since", now), "expires": now + ttl, "expires_boot": _boot() + ttl})
        return True


def release_timing_reservation() -> None:
    with _queue_lock():
        rec = _read(reserve_path())
        if rec and rec.get("pid") == os.getpid():
            _retry_file_change(reserve_path().unlink, missing_ok=True)


def busy_holders() -> list:
    """Live lease records this process does not own (not itself, not its own batch / ancestor's batch): who a timed run must wait out."""
    return [r for _, r in _records() if r and _holder_alive(r) and not _ours(r) and not _parent_batch(r)]


def unleased_lane_engines(holders: list) -> List[Tuple[int, str]]:
    """Lane engines (not headless) running with no live lease record behind them: a batch that hit its cap, a reclaimed holder or an
    orphan outlives its record. They hold the GPU invisibly, so an exclusive (timing) window waits for them like for a holder."""
    if redirected():
        return []
    out = []
    for pid, image in _host_engines():
        if (pid, image) == ENUM_FAILED:
            out.append((pid, image))      # an incomplete scan cannot prove the GPU free
            continue
        if not host_os.is_lane_image(child_registry.image_path(pid)) or _managed_engine(pid, holders):
            continue
        try:
            import psutil
            if "--headless" in psutil.Process(pid).cmdline():
                continue
        except Exception:  # noqa: BLE001 unreadable: still counts
            pass
        out.append((pid, image))
    return out


def headless_lane_engines() -> List[Tuple[int, str]]:
    """Lane games that run without a window. They need no card and hold no lease, but no timing run measures beside one."""
    import psutil
    out = []
    for pid, image in _host_engines():
        if (pid, image) == ENUM_FAILED or not host_os.is_lane_image(child_registry.image_path(pid)):
            continue
        try:
            if "--headless" in psutil.Process(pid).cmdline():
                out.append((pid, image))
        except psutil.Error:             # it has just ended, or it cannot be read: the check under the lease decides
            pass
    return out


# ---------------------------------------------------------------- a game that outlived its lease (launch queue slice 4, 12-22)
# WHY: a killed runner's lease counts for nothing at once, but its game could play on, and the next run started beside it. Since slice 4 the game ends
# with its runner (host_os.end_with_this_process); that takes a moment, and a game of an older checkout has no such tie. Until the game is gone the
# card is taken. Three kinds of games, and only the first is ever ended:
#   * our launcher's record names this very process (pid, start time, exe under a lane root) and its runner is gone: ended here;
#   * its runner lives but has no lease (a batch past its limit, a lease a merge took), or there is no record (somebody started a lane's exe by hand):
#     it is waited for, STRAY_S at most, then an alarm; a merge waits HOG_S at most, and not at all for a game whose lease a merge has just taken;
#   * any other game is the owner's: foreign_engines, waited for as before.
# A small one takes one of the places and no more (12-24 02:00: one of lane 1060 stopped four runs for 13 min); a run waits only when no place is left.
# An exclusive run waits for every one, and every run for a 4K one.
STRAY_S = 600.0


def _runner_died(pid: int) -> bool:
    """True when our launcher's record is about this very process, a lane's game, and its runner is gone. Anything uncertain: False."""
    rec = child_registry.read_record(pid)
    return bool(rec and rec.get("role") != "user" and rec.get("create_time") and rec["create_time"] == child_registry.process_create_time(pid)
                and host_os.is_lane_image(rec.get("exe")) and child_registry.runner_gone(rec))


def _end_orphan(pid: int, image: str, log: Callable[[str], None]) -> None:
    ended, why = child_registry.kill_if_orphan(pid)
    log(f"[host-lease] {image} pid {pid}: its runner is gone, " + ("ended" if ended else f"and it is still there ({why})") + "; the card is taken until it has ended")


def _taken_by_merge(pid: int) -> bool:
    """Was the lease of this game taken by a merge (_break_hogs)? The merge goes first, beside the game if need be (merge-1218-140120)."""
    rec = child_registry.read_record(pid) or {}
    holder = rec.get("lease_holder") or {"pid": rec.get("runner_pid")}
    notes = (_read(taken_path()) or {}).get("taken")
    return any(isinstance(n, dict) and n.get("hog") and n.get("pid") == holder.get("pid") and holder.get("created") in (None, n.get("created"))
               for n in (notes if isinstance(notes, list) else []))


def _plays_big_now(pid: int) -> bool:
    """Does this running game have the card alone by its size? What cannot be read is small, as in plays_big."""
    try:
        import psutil
        return plays_big(psutil.Process(pid).environ())
    except Exception:  # noqa: BLE001 it has just ended, or it is closed to us
        return False


def _in_the_way(strays: List[Tuple[int, str]], merge: bool, exclusive: bool, log: Callable[[str], None]) -> List[Tuple[int, str]]:
    """Those of `strays` (unleased_lane_engines) this run waits for. The caller holds the queue lock. An exclusive run waits for all of them."""
    side = lease_path().with_suffix(".stray.json")
    seen, marks, out = _read(side) or {}, {}, []
    for pid, image in strays:
        if (pid, image) == ENUM_FAILED:
            out += [(pid, image)] if exclusive else []        # for the others foreign_engines says the same
            continue
        if _runner_died(pid):
            _end_orphan(pid, image, log)
        key = f"{pid}:{child_registry.process_create_time(pid)}"
        old = seen.get(key) if isinstance(seen.get(key), dict) else {}
        mark = marks[key] = {"first_boot": _number(old.get("first_boot"), _boot()), "told": bool(old.get("told"))}
        limit = (0.0 if _taken_by_merge(pid) else HOG_S) if merge else STRAY_S
        if exclusive or _boot() - mark["first_boot"] < limit:
            out.append((pid, image))
        elif not mark["told"] and limit:
            mark["told"] = True
            detail = f"{image} pid {pid} ({child_registry.image_path(pid)}) uses the card without a lease for {limit:.0f} s; runs start beside it now"
            log(f"[host-lease] STRAY_GAME: {detail}")
            _alarm("stray_game", detail)
    if marks != seen:
        _write_record(side, marks)
    return out


def _orphans(log: Callable[[str], None]) -> List[Tuple[int, str]]:
    """Games on the card whose runner is gone, each told to end. For a launch that has the lease already: in a batch, the game of a member that was
    killed counts as the batch's own (_managed_engine), so nothing else looks for it."""
    if redirected() or not _launch_queue().part_on("guard"):
        return []
    found = [(pid, image) for pid, image in unleased_lane_engines([]) if (pid, image) != ENUM_FAILED and _runner_died(pid)]
    for pid, image in found:
        _end_orphan(pid, image, log)
    return found


def _wait_quiet_lease(label: str, timeout_s: Optional[float], log: Callable[[str], None], merge: bool = False) -> None:
    """PERF-40: a lane game launch waits while an XTX timing run holds the quiet lease (bounded; the owner's games never get here). A merge row does
    its waiting in the line when that run also has the card: out here no lane saw it, and those in the line went first (12-22)."""
    try:
        from . import quiet_lease
    except ImportError:
        import quiet_lease                 # type: ignore
    if merge and (quiet_lease.active() or {}).get("pid") in [r.get("pid") for _, r in _records() if _holder_alive(r)]:
        return
    # Bounded by the lease itself (it expires); a caller's own timeout, or the host-lease timeout times six, ends it earlier.
    limit = timeout_s if timeout_s is not None else float(os.environ.get(TIMEOUT_ENV) or DEFAULT_TIMEOUT_S) * 6
    if quiet_lease.wait_clear(label, timeout_s=limit, log=log) is None:
        raise HostLeaseBusy(f"{label}: an XTX timing run still holds the quiet lease (smoke_lib/quiet_lease.py status)")


# ---------------------------------------------------------------- THE LINE (launch queue slice 1, 12-22)
# One file of tickets, one per waiting process. Every waiter looks every POLL_S under the queue lock, writes itself back, sorts, and only the head may
# take the card. Checkouts from before 12-22 share the file: they sort by the number `priority` and leave fields they do not know alone, so
# `priority` stays a number and only a ticket's own process ever changes it.
#   0     a stage of the merge gate          0.25  a row merge_run starts beside the gate (it waits out the gate's capture stages)
#   1     every lane run, exclusive or not, by arrival (`queued`, kept when a run has to queue again through no fault of its own)
#   -0.5  a lane whose turn it is: it waited too long (_has_turn)
TURN = -0.5
AGE_LIMIT_S = float(os.environ.get("MC2_HOST_LEASE_AGE_S") or 1800)       # a lane that waited this long gets one turn before the next merge row ...
AGE_SHARE = 0.8          # ... or at this share of its own wait limit: most lanes give up after 600 s and would never reach the first bound
AGE_MIN_S = float(os.environ.get("MC2_HOST_LEASE_AGE_MIN_S") or 300)      # ... but never earlier than this
TURN_STALE_S = 15.0      # a turn whose owner has not looked for this long (a frozen process) holds nobody up
WAITER_STALE_S = 60.0    # neither does any other ticket after this long; its owner writes itself back at its old place when it looks again
KEEP_PLACE_S = 60.0      # a launch that gave up and asks again within this time keeps the time of its first request
# While a merge window lives, the card stays free for its next game this long after its last one. 12-22 (launch-history.jsonl, one night): merge games
# waited 770 s for lane games, 442 s of them for games that had started 0 to 99 s after the merge's last game and a second before its next.
# 100 s until 12-23: 50 of 64 such games asked within 30 s, and waiting for the other 14 kept the card idle for 36 min a day with lanes in the line.
FOLLOW_S = float(os.environ.get("MC2_HOST_LEASE_FOLLOW_S") or 30)
DAMAGED_S = 60.0         # a card record nobody can parse is a leftover of a crash of the PC once it is this old (every writer replaces the whole file)


def _launch_queue():
    """smoke_lib.launch_queue (off switch, history, view), also when this file runs as a script. It imports this module, hence not at the top."""
    try:
        from . import launch_queue
    except ImportError:
        import launch_queue                # type: ignore
    return launch_queue


def queue_path() -> Path:
    return lease_path().with_suffix(".queue.json")


def turn_path() -> Path:
    return lease_path().with_suffix(".turn.json")


def follow_path() -> Path:
    return lease_path().with_suffix(".follow.json")


def _kept_for_merge(ticket: dict, now: float) -> bool:
    """The next game of a live merge window is near, and this lane can still wait: past AGE_SHARE of its own limit it goes on, so that no lane fails by it."""
    waited = _age(ticket, "queued", 0.0, now)
    if waited >= min(AGE_LIMIT_S, AGE_SHARE * _number(ticket.get("limit_s"), 0.0)) or _age(_read(follow_path()) or {}, "at", now=now) >= FOLLOW_S:
        return False
    try:
        from . import lane_pin
    except ImportError:
        import lane_pin                    # type: ignore
    return lane_pin.window_live()


def _tickets() -> List[dict]:
    """The live tickets, in the file's order. A damaged file or entry counts as absent: its owner writes itself back at its next look. So does the
    ticket of a process that lives but stopped looking (suspended, or stuck in a write nobody reads): at the head it would stop every launch on the PC."""
    found = (_read(queue_path()) or {}).get("tickets")
    return [t for t in found if isinstance(t, dict) and _age(t, "polled", 0.0) <= WAITER_STALE_S and _holder_alive(t)] if isinstance(found, list) else []


def _damaged(path: Path) -> bool:
    """True for a lease file that can be read but not parsed, and is no fresh one. One that merely cannot be opened belongs to somebody."""
    try:
        old = abs(time.time() - path.stat().st_mtime) > DAMAGED_S
        text = path.read_bytes()
    except OSError:
        return False
    try:
        return old and not isinstance(json.loads(text.decode("utf-8")), dict)
    except ValueError:
        return old


def _number(value, default: float) -> float:
    try:
        return float(value)
    except (TypeError, ValueError):
        return default


def _rank(ticket: dict, now: float) -> float:
    """Where a ticket sorts. An older checkout's lane (no `id`) still asks for 0, 0.5 or -1 for an exclusive or reserving run: read as today's numbers."""
    p = _number(ticket.get("priority"), 1.0)
    if ticket.get("gate"):
        return p
    if "id" not in ticket or p == 0.5:            # 0.5: a timing run of a checkout from before 12-23 that reserved the card; it waits like the others
        return 1.0
    return 1.0 if p < 0 and _age(ticket, "polled", now=now) > TURN_STALE_S else p


def _join(queue: List[dict], ticket: dict, now: float) -> None:
    """Put a new ticket behind those of its rank that asked earlier. One without `queued` (an older checkout) keeps its place."""
    rank = _rank(ticket, now)
    at = next((i for i, t in enumerate(queue) if _rank(t, now) == rank and _number(t.get("queued"), 0.0) > ticket["queued"]), len(queue))
    queue.insert(at, ticket)


def _high_first(free: List[int]) -> List[int]:
    """Places 0 and 1 are the only ones an older checkout can use (12-23: four old lanes waited 300 s with places 2 and 3 free, this code sat in 0)."""
    return sorted(free, key=lambda i: i < 2) if slot_count() > 2 else free


LONG_GAME_S = 120.0      # a game that plays longer than this (most take 45 s) may play for ten minutes
PAST_ALONE_S = 300.0     # so long after its request a lane's timing run has the line to itself, whoever plays


def _goes_past(queue: List[dict], now: Optional[float]) -> Optional[dict]:
    """The run that may go while a lane's timing run waits for an empty card behind a long game. 12-23 10:39: a click proof held one place for ten
    minutes, a timing run headed the line, seven short runs stood behind it and three places were empty. The same behind a merge: its rows come first,
    one after the other, so the timing run cannot start before they are through (10:55: 329 s in the line, one game on the card)."""
    now = time.time() if now is None else now
    head = queue[0]
    if not head.get("exclusive") or head.get("gate"):
        return None
    playing = [r for _, r in _records() if _holder_alive(r)]
    if any(r.get("exclusive") for r in playing):
        return None
    long = 0 <= now - _number(head.get("queued"), 0.0) < PAST_ALONE_S and any(_age(r, "since", 0.0, now) > LONG_GAME_S for r in playing)
    if not long and not any(r.get("merge") for r in playing):
        return None
    return next((t for t in queue[1:] if "places" in t and not t.get("exclusive")), None)


def _first(queue: List[dict], order: bool, now: Optional[float] = None) -> dict:
    """The ticket whose turn it is. An older checkout knows places 0 and 1 only: while both are taken and another is free, the run behind it goes on;
    when one of the two comes free it is first again."""
    known = [i for i in range(slot_count()) if not _holder_alive(_read(slot_path(i))) or (_read(slot_path(i)) or {}).get("legacy_guard")]
    if not order or not known or min(known) < 2:
        return (order and _goes_past(queue, now)) or queue[0]
    return _goes_past(queue, now) or next((t for t in queue if "places" in t or t.get("exclusive")), queue[0])


def _in_order(queue: List[dict], now: float) -> List[dict]:
    """By rank, then by the time of the first request: older checkouts write the file in an order of their own. A ticket without a time keeps its place."""
    keyed, last = [], 0.0
    for t in queue:
        last = _number(t.get("queued"), last)
        keyed.append(((_rank(t, now), last), t))
    return [t for _, t in sorted(keyed, key=lambda kt: kt[0])]


def _aged(ticket: dict, now: float) -> bool:
    return "id" in ticket and _age(ticket, "queued", 0.0, now) >= min(AGE_LIMIT_S, max(AGE_MIN_S, AGE_SHARE * _number(ticket.get("limit_s"), 0.0)))


def _has_turn(ticket: dict, queue: List[dict], now: float) -> bool:
    """No lane starves behind merges or timing reservations: the longest waiting lane past its age limit goes next, but each merge row in the line lets at
    most one such lane pass (turn_path() has the time of the last one)."""
    if ticket["gate"] or not _aged(ticket, now):
        return False
    lanes = [t for t in queue if t is not ticket and not t.get("gate")]
    if any(_rank(t, now) == TURN or (_aged(t, now) and _number(t.get("queued"), now) < ticket["queued"]) for t in lanes):
        return False
    merges, reservation = [t for t in queue if t.get("gate")], reserved_by_other()
    if reservation and reservation.get("merge"):
        return False                     # it stops this lane but not the merge behind it: with the turn neither could start
    if reservation and not reservation.get("merge"):
        reservation = None               # it holds nobody up (_acquire)
    last = _number((_read(turn_path()) or {}).get("at"), 0.0)
    if last > now + 5:
        last = 0.0                       # the clock was set back since
    return bool(merges or reservation) and all(_number(t.get("queued"), now - AGE_LIMIT_S) > last for t in merges)


def _who(rec: Optional[dict]) -> str:
    """`look run_visual_capture`: class and tool of a lease or a ticket."""
    rec, lq = rec or {}, _launch_queue()
    label = str(rec.get("label") or "")
    argv = rec.get("argv")
    batch = rec.get("batch") or label.startswith("batch ")
    tool = "batch" if batch else lq.tool_name(str(argv[0])) if isinstance(argv, list) and argv else label.split(" ")[0] or "?"
    return f"{rec.get('class') or ('merge' if _holder_tag(rec).startswith('merge') else 'lane')} {tool}"


_last_wait: Tuple[float, dict] = (0.0, {})


def last_wait() -> Tuple[float, dict]:
    """(seconds, {whom or what it waited for: seconds}) of this process's last acquire()."""
    return _last_wait


def line_text(now: Optional[float] = None) -> str:
    """The view: who has the card, who waits, how long and for what. Takes no lock and changes nothing."""
    now = time.time() if now is None else now
    out = [f"game launches at {time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(now))} ({slot_count()} at once; 4K and timing runs alone; merges first, then by arrival)"]

    def lane(rec):
        return Path(str(rec.get("lane") or rec.get("cwd") or "?").replace("\\", "/")).name + ("" if "id" in rec else " [old checkout]")
    held = [r for _, r in _records() if _holder_alive(r)]
    for r in held:
        beat = f", heartbeat {max(0, now - _number(r['heartbeat'], now)):.0f} s ago" if "heartbeat" in r else ""
        out.append(f"has the card: {_who(r)}, {lane(r)}, for {max(0, now - _number(r.get('since'), now)):.0f} s{beat}, pid {r.get('pid')}: {r.get('label')}")
    if not held:
        out.append("has the card: nobody")
    out += [f"plays without a lease: {image} pid {pid} ({child_registry.image_path(pid)})" for pid, image in unleased_lane_engines(held) if pid]
    queue = sorted(_tickets(), key=lambda t: _rank(t, now))
    for n, t in enumerate(queue, 1):
        waited = f"{max(0, now - _number(t['queued'], now)):.0f} s" if "queued" in t else "?"
        turn = " (its turn: it waited too long)" if _rank(t, now) == TURN else ""
        out.append(f"{n}. {_who(t)}, {lane(t)}, waits {waited}{turn}, pid {t.get('pid')}: {t.get('why') or 'behind the ones above'}")
    if not queue:
        out.append("nobody waits")
    res = timing_reservation(now)
    if res:
        out.append(f"timing reservation: {res.get('label')} pid {res.get('pid')}")
    return "\n".join(out)


def _publish() -> None:
    """Rewrite <ops>/state/LAUNCH-QUEUE.txt. A view never stops a run."""
    try:
        lq = _launch_queue()
        if not lq._private():
            lq.publish(line_text())
    except Exception as exc:  # noqa: BLE001
        _log_default(f"[launch-queue] the view was not written ({type(exc).__name__}: {exc})")


def acquire(label: str, *, own_row: bool = False, **kwargs) -> None:
    """Hold the host lease, or raise HostLeaseBusy (arguments: _acquire). The holder runs BELOW_NORMAL until release().
    Every grant has a row in the launch history. `own_row`: the caller writes it (run_smoke knows the outcome)."""
    global _last_wait
    _launch_queue().refuse_timing()       # <ops>/NO_TIMING: a timing run gets no card, and so holds up nobody
    if not label.startswith("batch "):    # a batch plays nothing itself; its members ask
        _launch_queue().refuse_extra()
    if _my_hold() and not holds():
        _close_hold(lost_lease())         # taken away between two launches: said once, then this process queues like any other
    _last_wait = (0.0, {})
    asked, state, me = time.time(), _process_state(), (label, str(lease_path()))
    before = state.pop("gave_up", None)
    again = before and before["me"] == me and 0 <= asked - before["at"] < KEEP_PLACE_S
    # profile_4k asks for 285 s at a time: by its last request alone it would never be old enough for a turn. Waiting for the quiet lease counts too.
    kwargs["queued"] = kwargs.get("queued") or (before["queued"] if again else asked)

    def row():
        batch = label[len("batch "):] if label.startswith("batch ") else None
        r = _launch_queue().Launch(at_exit=False, lane=Path.cwd().name, queued=round(kwargs.get("queued") or asked, 1), batch=batch,
                                   tool="batch" if batch else _launch_queue().tool_name(sys.argv[0]))
        r.waited(*_last_wait)
        return r
    try:
        _acquire(label, **kwargs)
    except HostLeaseBusy as exc:
        if kwargs.get("wait", True):
            state["gave_up"] = {"me": me, "queued": kwargs["queued"], "at": time.time()}
        if not own_row and _last_wait[0] >= 1:
            row().end("ENV:wait-limit", str(exc))
        raise
    held = _process_state().get("held")
    if held and held["row"] is None and not held["own_row"]:
        if own_row:
            held["own_row"] = True
        else:
            held["row"] = row()
            held["row"].granted()
    _keep_priority(True)


def _acquire(label: str, *, wait: bool = True, timeout_s: Optional[float] = None, kill_orphans: bool = False,
            log: Callable[[str], None] = _log_default,
            sleep: Callable[[float], None] = time.sleep, clock: Callable[[], float] = time.monotonic,
            scan: Optional[Callable[..., List[Tuple[int, str]]]] = None, exclusive: Optional[bool] = None,
            inventory: Optional[Callable[[], List[Tuple[int, str]]]] = None, queued: Optional[float] = None) -> None:
    """Hold the host lease, or raise HostLeaseBusy. See the module docstring for the rules. `queued`: when this run first asked, if not now."""
    global _registered, _last_wait
    if disabled(log):
        log(f"[host-lease] OFF ({OFF_ENV}=off, owner): {label} launches without the host lease")
        return
    if any(_batch_member(rec) and _holder_alive(rec) for _, rec in _records()):
        if wait and not _merge_row():
            _yield_batch(label, log)      # here, not only at the launch: run_smoke comes here before it takes its deploy folder, once per mission
        if any(_batch_member(rec) and _holder_alive(rec) for _, rec in _records()):
            _join_batch(label)
            return
    deadline = clock() + timeout_s if timeout_s is not None else None
    merge = _merge_row() or label.startswith("batch " + MERGE_BATCH_PREFIX)
    if not holds():
        _wait_quiet_lease(label, timeout_s, log, merge)
    _pass_gate_quiet(log)
    # The words of the label and the tool, not a folder's name: an install called ...-perf-... made every smoke of its lane exclusive.
    named = " ".join(w for w in label.split() if not re.search(r"[\\/]", w)) + " " + _launch_queue().tool_name(sys.argv[0])
    exclusive = _exclusive(exclusive) or _asks_alone(sys.argv) or any(word in named.lower() for word in ("perf", "fps", "frame-time", "frametime", "tracy"))
    if holds():
        if exclusive and not all(_ours(_read(slot_path(i))) for i in range(slot_count())):
            raise HostLeaseBusy("cannot upgrade a held normal slot; release it before requesting exclusive")
        return
    folders = _folders_held_here()
    if folders:
        raise LockOrderError(f"lock order: {label} (pid {os.getpid()}) asks for a host game slot while it holds the deploy-folder "
                             f"lease of {', '.join(folders)}; take the slot first (smoke_lib/host_lease.py LOCK ORDER), "
                             "or pass --headless for a run that needs no slot")
    # Idle reclamation needs every engine, lane installs included (Astra #65); an injected scan alone (tests) stands for both.
    inventory = inventory or (engine_inventory if scan is None else None)
    scan = scan or foreign_engines
    if timeout_s is None:
        timeout_s = float(os.environ.get(TIMEOUT_ENV) or DEFAULT_TIMEOUT_S)
    path = queue_path()
    started = time.monotonic()
    if deadline is None:
        deadline = clock() + timeout_s
    last_report = -REPORT_EVERY_S
    # The numbers are explained at THE LINE. An exclusive run at the head admits nobody behind it.
    # A gate row outranks an exclusive lane lease (12-20: merge-1220-035455 waited behind a perf baseline and was killed as a HANG).
    # A merge row outside the gate (GUARD batch-yield 12-21) comes next: ahead of every lane, but like a lane it waits out the gate's own window.
    order = _launch_queue().part_on("order")
    res = timing_reservation() or {}
    res_pid = res.get("pid") if res.get("merge") or not order else None
    reserved_here = bool(res_pid and (res_pid == os.getpid() or res_pid in _ancestor_pids()))   # the timing run that posted the reservation, or its child
    if order:
        priority = 0 if _in_gate() else 0.25 if merge else 1
    else:
        priority = -1 if reserved_here else 0 if _in_gate() else 0.25 if merge else 0.5 if exclusive else 1
    res_logged = False
    asked = time.time() if queued is None else queued
    ticket = {"pid": os.getpid(), "created": child_registry.process_create_time(os.getpid()), "exclusive": exclusive,
              "priority": priority, "label": label, "argv": sys.argv[:3], "cwd": os.getcwd(), "gate": merge,
              "id": f"{asked:.0f}-{os.getpid()}-{time.monotonic_ns() % 10**6}", "queued": asked, "queued_boot": _boot() - max(0.0, time.time() - asked),
              "limit_s": timeout_s, "places": slot_count(),
              "class": _launch_queue().game_class(_launch_queue().tool_name(sys.argv[0])), "lane": Path.cwd().name}
    behind, blocker, looked = {}, "", started
    granted = joined = False

    def tally() -> None:
        """Book the time since the last look on whatever was in the way then."""
        nonlocal looked
        global _last_wait
        t = time.monotonic()
        if blocker:
            behind[blocker] = behind.get(blocker, 0.0) + t - looked
        looked = t
        _last_wait = (t - started, dict(behind))
    try:
        while True:
            with _after_the_lock(log) as later, _queue_lock():
                tally()
                now = time.time()
                queue = [ticket if t.get("pid") == ticket["pid"] and t.get("id") == ticket["id"] else t for t in _tickets()]
                ticket.update(_stamp("polled", now))
                if not any(t is ticket for t in queue):
                    _join(queue, ticket, now) if order else queue.append(ticket)
                # merge without _merge_row(): the batch of a gate that merge_run did not start. It never waited out a window, which is its own gate's.
                window = (not _in_gate() and not reserved_here and merge == _merge_row() if order else priority in (0.25, 1)) and gate_window_blocks()
                turn = order and not window and _has_turn(ticket, queue, now)
                if turn and exclusive and (unleased_lane_engines([r for _, r in _records() if _holder_alive(r)]) or scan()):
                    turn = False                                 # it could not start: then its turn would only stop the merge
                # the merge's next game needs one place: with two of them free, a lane takes the other
                kept = order and not merge and not turn and (exclusive or len(eligible_slots(device_hint())) - len([r for _, r in _records() if _holder_alive(r)]) < 2) \
                    and _kept_for_merge(ticket, now)
                ticket["priority"] = TURN if turn else priority
                queue = _in_order(queue, now) if order else sorted(queue, key=lambda t: _number(t.get("priority"), 1.0))   # stable: FIFO within a class
                head = _first(queue, order, now) is ticket
                records = _records()
                if any(_batch_member(rec) and _holder_alive(rec) for _, rec in records):
                    _join_batch(label)
                    return
                for p, rec in records:
                    if rec is None and _damaged(p):
                        later(f"[host-lease] removing {p.name}: it cannot be parsed and nobody has written it for {DAMAGED_S:.0f} s (left by a crash of the PC)")
                        _retry_file_change(p.unlink, missing_ok=True)
                dead = [(p, rec) for p, rec in records
                        if rec and p.exists() and not _holder_alive(rec)
                        and not (_read(p) or {}).get("legacy_guard")]
                for _p, rec in dead:
                    later(f"[host-lease] reclaiming slot of dead holder: {_describe(rec)}")
                _remove_records(dead)
                live = [(p, r) for p, r in records if _holder_alive(r)]
                foreign = scan() if head else []
                if head:
                    live = _reclaim_idle(live, inventory() if inventory else foreign, later)
                if ticket["gate"] and (head or (order and _rank(queue[0], now) == TURN and queue[1] is ticket)) and (exclusive or len(live) >= slot_count()
                                                                                                                     or any(r.get("exclusive") for _, r in live)):
                    live = _break_hogs(live, later)         # also behind a lane whose turn it is: that lane cannot break it, and both would wait for it
                pc_adapter = runtime_lane_adapter()
                if foreign and kill_orphans and not pc_adapter:
                    for pid, _img in foreign:
                        if (pid, _img) == ENUM_FAILED:
                            continue
                        killed, note = child_registry.kill_if_orphan(pid)
                        later(f"[host-lease] game PID {pid}: {note}")
                    foreign = scan()
                managed = [r for _, r in live]
                foreign = [(pid, img) for pid, img in foreign if not _managed_engine(pid, managed)]
                owner_slots = []
                if pc_adapter:
                    selector = _gpu_adapters().selector
                    secondary = selector(pc_adapter)
                    owner_slots = [i for i in range(slot_count()) if slot_device(i) != secondary] if foreign else []
                # Slot IDs keep two-core spacing even for a narrower caller. Check
                # recorded masks as well, including leases from the old layout.
                occupied = [r.get("affinity_mask", ((1 << (2 * r.get("cores_per_slot", 1))) - 1)
                                  << (4 + r.get("slot", 0) * 2 * r.get("cores_per_slot", 1))) for _, r in live]
                free = [i for i in eligible_slots(device_hint())
                        if (not slot_path(i).exists() or (_read(slot_path(i)) or {}).get("legacy_guard"))
                        and i not in owner_slots
                        and not any(affinity_mask(i) & mask for mask in occupied)]
                if pc_adapter:
                    free = order_free_slots(free, slot_device, vram_usage_by_selector(), secondary)
                legacy = any("slot" not in rec for _, rec in live) or (lease_path().exists() and _read(lease_path()) is None)
                reservation = reserved_by_other()
                if order and reservation and not reservation.get("merge"):
                    reservation = None                           # a lane's reservation holds up nobody
                guard = _launch_queue().part_on("guard")
                unleased = unleased_lane_engines([r for _, r in live]) if (not live if exclusive else guard) and head and not reservation else []
                if guard and unleased:
                    unleased = _in_the_way(unleased, merge, exclusive, later)
                beside = len(unleased)
                if guard and not exclusive and (not free or len(free) > beside and not any(_plays_big_now(pid) for pid, _ in unleased)):
                    unleased = []                                # each takes a place, and one is left (or none was free without them)
                eligible = head and not reservation and not unleased and not (foreign and (not pc_adapter or exclusive)) and not legacy and not window and not kept and (not live if exclusive else
                            bool(free) and not any(r.get("exclusive") for _, r in live))
                if eligible and (live or beside) and not _may_share(later):
                    eligible = False
                if eligible:
                    allocated = []
                    for i in (range(slot_count()) if exclusive else _high_first(free)[:1]):
                        guard = i == 0 and (_read(slot_path(i)) or {}).get("legacy_guard")
                        taken, _ = (True, None) if guard else _try_take(slot_path(i), label)
                        if not taken:
                            _remove_records(allocated)
                            eligible = False
                            break
                        rec = {"pid": os.getpid(), "created": ticket["created"], "label": label,
                               "cwd": os.getcwd(), "argv": sys.argv[:3], **_stamp("since")} if guard else _read(slot_path(i))
                        _write_record(slot_path(i), dict(rec, slot=i, exclusive=exclusive, device=slot_device(i),
                                                       cores_per_slot=cores_per_slot(), merge=merge, lane=ticket["lane"],
                                                       **{k: ticket[k] for k in ("id", "class", "queued")},
                                                       affinity_mask=sum(affinity_mask(j) for j in range(slot_count())) if exclusive else affinity_mask(i)))
                        allocated.append((slot_path(i), _read(slot_path(i))))
                    if eligible:
                        try:
                            _refresh_game_affinity()
                        except BaseException:
                            _remove_records(allocated)
                            raise
                        if turn and any(t.get("gate") for t in queue):
                            _write_record(turn_path(), {"at": now, "pid": os.getpid(), "label": label})
                        queue.remove(ticket)
                if not eligible:
                    ticket["why"] = blocker = ("timing reservation of " + str(reservation.get("label")) if reservation else
                                               "a lane game without a lease" if unleased else
                                               "a game nobody here started (the owner's)" if foreign else
                                               _who(live[0][1]) if live else "the gate's capture stage" if window else "the merge's next game" if kept else
                                               "in line: " + _who(queue[0]) if not head else "the lease files of an older checkout" if legacy else "no free card")
                _write_record(path, {"tickets": queue})
                if eligible:
                    granted, blocker = True, ""
                    _process_state().pop("member", None)
                    _process_state()["held"] = {"path": str(lease_path()), "pid": os.getpid(), "id": ticket["id"], "label": label, "row": None, "own_row": False,
                                                "lost": "", "note": None, "turn": turn, "launched": None}
                    if not _registered:
                        atexit.register(release)
                        _registered = True
                    return
                holder = live[0][1] if live else (queue[0] if not head else None)
                if reservation and not res_logged:
                    res_logged = True
                    later(f"[host-lease] {label}: new game leases pause while an XTX timing reservation is pending "
                        f"({reservation.get('label')} pid {reservation.get('pid')}, expires in {max(0, float(reservation['expires']) - time.time()):.0f} s); existing holders finish first")
                why = (f"an XTX timing reservation is pending ({reservation.get('label')} pid {reservation.get('pid')}); new leases wait" if reservation
                       else "a lane engine runs with no lease record: " + ", ".join(f"{img} pid {pid}" for pid, img in unleased) if unleased
                       else "a game this process did not start is running: " + ", ".join(f"{img} pid {pid}" for pid, img in foreign)
                       if foreign else "a merge window runs and its next game is near" if kept and not live else "the host game lease is held by " + _describe(holder))
            if not joined:
                joined = True
                _publish()
            if not wait:
                raise HostLeaseBusy(why + "; queued behind another lane")
            own = next((r for _, r in live if _parent_batch(r)), None)
            if own:   # about to wait behind the batch its own ancestor (the gate) holds: it can never be granted, fail now
                raise HostLeaseBusy(f"SELF-DEADLOCK: {label} would wait on the lease batch {_holder_tag(own)} held by its own parent "
                                    f"(owner pid {own.get('owner_pid')}); run it inside that batch ({BATCH_ENV}) or serialize it")
            if clock() >= deadline:
                raise HostLeaseBusy(f"gave up after {timeout_s:.0f} s: {why}" if not foreign else
                                    f"gave up after {timeout_s:.0f} s: {_describe(holder)}; {why}")
            if clock() - last_report >= REPORT_EVERY_S:
                last_report = clock()
                log(bounded_wait.countdown_line("host game lease", why, deadline - clock(), timeout_s))
                _publish()
            sleep(min(POLL_S, max(0, deadline - clock())))
    finally:
        with _queue_lock():
            tally()
            if not granted:
                _remove_records([(p, r) for p, r in _records() if r and r.get("pid") == os.getpid()])
            _write_record(path, {"tickets": [t for t in _tickets() if not (t.get("pid") == ticket["pid"] and t.get("id") == ticket["id"])]})
        _publish()


@contextmanager
def shared_window():
    """A launch under a normal slot: nothing is held outside the body, and a slot an engine launch took inside it is released at the end."""
    release()
    try:
        yield
    finally:
        release()


@contextmanager
def exclusive_window(label: str, **kwargs):
    """Hold every slot only for the body (one measured window), then give them back so other lanes' normal runs interleave.

    A held normal slot cannot be upgraded, so call this from a process that holds nothing outside the window."""
    release()
    acquire(label, exclusive=True, **kwargs)
    try:
        yield
    finally:
        release()


def _managed_engine(pid, holders):
    rec = child_registry.read_record(pid)
    if not rec or rec.get("create_time") != child_registry.process_create_time(pid):
        return False
    identity = rec.get("lease_holder")
    return any((identity == {key: holder.get(key) for key in ("pid", "created")} if identity else
                rec.get("runner_pid") == holder["pid"]) for holder in holders)


def _in_gate() -> bool:
    return os.environ.get("MC2_IN_GATE") == "1"


def _merge_row() -> bool:
    """A merge_gate stage, or a row merge_run starts beside the gate (its save row; MC2_BOX_MERGE=1 in every row child). Until 12-21 only the
    first counted as a waiting gate, so no lane ever yielded to the save row."""
    return _in_gate() or os.environ.get("MC2_BOX_MERGE") == "1"


YIELD_WAIT_S = MERGE_BATCH_MAX_S + DEFAULT_TIMEOUT_S   # a merge gate's batch may last its full cap, then the queue


def _yield_batch(label: str, log: Callable[[str], None] = _log_default) -> None:
    """GUARD batch-yield 12-21 (owner's order: the merge has first call on the game lease): a lane's batch hands the lease to a waiting merge row
    between two of its runs, then queues for the same batch again; the wait does not use up the batch's time. A run is never interrupted: with
    another engine of the batch still running, the batch yields at a later launch. A pending timing reservation of the gate keeps the batch (the
    merge row waits for it too; a lane's reservation holds up no merge since launch queue slice 1), and so does a process holding a deploy folder
    (LOCK ORDER)."""
    rec = next((r for _, r in _records() if _batch_member(r) and _holder_alive(r)), None)
    waiting = gate_waiting() if rec else None
    reserved = timing_reservation() if waiting else None
    if not waiting or _folders_held_here() or (reserved and (reserved.get("merge") or not _launch_queue().part_on("order"))):
        return
    engines = engine_inventory()
    if ENUM_FAILED in engines or any(_managed_engine(pid, [rec]) for pid, _ in engines):
        return
    tag, left = rec["batch"], _left(rec, "expires")
    _process_state().pop("member", None)     # given back between two runs, not lost
    log(f"[host-lease] {label}: batch {tag} yields the lease to the waiting merge row ({waiting.get('label')} pid {waiting.get('pid')}); queueing again")
    release_batch(tag)
    if left >= 1:   # else the batch was over anyway: this launch queues for itself
        t0 = time.monotonic()
        try:
            hold(tag, ttl_s=left, timeout_s=YIELD_WAIT_S, exclusive=bool(rec.get("exclusive")), owner_pid=int(rec.get("owner_pid") or 0), log=log,
                 made_room=True)
        except HostLeaseBusy as exc:   # nothing ran: an environment red (see ensure_held), not a failure of the lane's run
            raise HostLeaseBusy(f"gave up after {time.monotonic() - t0:.0f} s: host game lease: {label} did not get it back from the merge: {exc}") from None
    else:
        _made_room()


def gate_waiting() -> Optional[dict]:
    """A live merge-gate ticket queued for a slot (GUARD lease-hog), else None. One that takes the other place at its next look is not waiting."""
    held = [r for _, r in _records() if _holder_alive(r)]
    room = len(held) < slot_count() and not any(r.get("exclusive") for r in held)
    return next((t for t in _tickets() if t.get("gate") and t.get("pid") != os.getpid() and (t.get("exclusive") or not room)), None)


def ensure_held(label: str, log: Callable[[str], None] = _log_default, alone: bool = False) -> None:
    """Hold the lease before an engine launch (re-entrant). A lane that already holds a plain lease while a merge gate waits gives it back
    first and queues again (GUARD lease-hog: merges have priority; the run it just finished was its current capture); so does a batch member. A lane
    that got the card because it was its turn (_has_turn) plays the one run it waited for first."""
    try:
        if alone and not holds():
            acquire(label, log=log, exclusive=True)
        _ensure_held(label, log)
        if alone:
            _go_alone(label, log)
    except BaseException:
        hold = _my_hold()
        if hold and hold["launched"] is None:
            hold["launched"] = False         # nothing ran under it, so nothing is lost with it
        raise
    hold = _my_hold()
    if hold:
        hold["launched"] = _boot()


def _go_alone(label: str, log: Callable[[str], None]) -> None:
    """The run has a shared place and its game turns out to be a 4K one: nobody new comes in from now on, and it waits until the others are done.
    Two such runs do not wait for each other: the one that said it first goes first. The place is not given back (LOCK ORDER: the caller may hold its
    install folder)."""
    if disabled(lambda m: None):
        return
    timeout_s = float(os.environ.get(TIMEOUT_ENV) or DEFAULT_TIMEOUT_S)

    def busy() -> str:
        with _after_the_lock(log) as later, _queue_lock():
            mine = [(p, r) for p, r in _records() if _ours(r)]
            if not mine or (mine[0][1].get("exclusive") and not mine[0][1].get("alone")):
                return ""                        # it has every place already, or it lost its own (ensure_held says so)
            path, rec = mine[0]
            if not rec.get("alone"):
                rec = dict(rec, exclusive=True, alone=_boot(), alone_waits=True)
            rec = dict(rec, **_stamp("heartbeat"))
            first = (rec["alone"], rec["pid"])
            others = [r for _, r in _records() if r and _holder_alive(r) and not _ours(r)
                      and not (r.get("alone_waits") and (_number(r.get("alone"), 0.0), r.get("pid")) > first)]
            _beat(path, dict(rec, alone_waits=bool(others)), later)
        return "a 4K game has the card alone and waits for " + ", ".join(_describe(r) for r in others) if others else ""
    if not bounded_wait.wait_until(busy, "host game lease", timeout_s, poll_s=POLL_S, report_s=REPORT_EVERY_S, log=log):
        raise HostLeaseBusy(f"gave up after {timeout_s:.0f} s: host game lease: {label} is a 4K game and another game still has the card; not launched")


def _ensure_held(label: str, log: Callable[[str], None]) -> None:
    held = _process_state().get("held") or {}
    its_turn = held.get("turn") and not held.get("launched")
    if not _merge_row() and not its_turn and any(r and r.get("pid") == os.getpid() and not r.get("batch") and not r.get("exclusive") for _, r in _records()):
        waiting = gate_waiting()
        if waiting and not _folders_held_here():   # LOCK ORDER: a folder-lease holder never re-queues for a slot; the gate's hog break covers it
            log(f"[host-lease] {label}: yielding the lease to the waiting merge gate ({waiting.get('label')} pid {waiting.get('pid')}); queueing again")
            release()
            _made_room()
    lost = lost_lease()
    if lost and _folders_held_here():     # taken away between the grant and this launch; LOCK ORDER forbids queueing again under the folder
        raise HostLeaseBusy(f"gave up after 0 s: host game lease: {label} lost it before the launch ({lost}); not launched")
    t0 = time.monotonic()
    for _ in range(3):
        held = holds()
        acquire(label, log=log)   # a batch member yields in here
        if not held and holds():
            return   # a grant made just now scanned the host; a lease taken earlier, or a batch's, did not look again
        _wait_owner_game(label, log)
        if holds() or disabled(lambda m: None):
            return
        # The lease went while the owner played (a batch ends at its TTL, and after BATCH_IDLE_S with no engine of its own): never launch without it.
        if _folders_held_here():   # LOCK ORDER: no new slot under a deploy folder
            break
        log(f"[host-lease] {label}: the lease ended during the wait for the owner's game; queueing again")
    # "gave up after N s: ... host game lease" is what merge_gate.INFRA_RE and merge_run read as an environment red, never a tip's.
    raise HostLeaseBusy(f"gave up after {time.monotonic() - t0:.0f} s: host game lease: it ended while {label} waited for a game this process did "
                        "not start; not launched")


def owner_engines() -> List[Tuple[int, str]]:
    """The engines acquire() waits for: running on the host, not a lane's image, not --headless, not launched under a live lease."""
    holders = [r for _, r in _records() if _holder_alive(r)]
    return [(pid, img) for pid, img in foreign_engines() if not _managed_engine(pid, holders)]


def _wait_owner_game(label: str, log: Callable[[str], None] = _log_default) -> None:
    """GUARD owner-game-at-launch 12-21: acquire() scans for the owner's game when it GRANTS the slot, but the engine starts later (run_smoke
    checks assets and the deploy for 20-60 s in between; a batch member never scans at all), so a game the owner started meanwhile shared the
    GPU with a gate row. Every engine launch looks again and waits, holding the slot (nobody else may launch either) with a heartbeat; when the
    bound runs out it raises HostLeaseBusy and nothing is launched. The text is an environment red for merge_gate and merge_run."""
    if disabled():
        return
    timeout_s = float(os.environ.get(TIMEOUT_ENV) or DEFAULT_TIMEOUT_S)
    seen, beat = [""], [time.monotonic()]

    def busy() -> str:
        engines = owner_engines() + _orphans(log)
        seen[0] = "a game this process did not start is running: " + ", ".join(f"{img} pid {pid}" for pid, img in engines) if engines else ""
        if engines and time.monotonic() - beat[0] >= HEARTBEAT_INTERVAL_S:
            beat[0] = time.monotonic()
            heartbeat()
        return seen[0]
    if not bounded_wait.wait_until(busy, "host game lease", timeout_s, poll_s=POLL_S, report_s=REPORT_EVERY_S, log=log):
        raise HostLeaseBusy(f"gave up after {timeout_s:.0f} s: host game lease: {seen[0]}; {label} not launched")


def heartbeat(clock: Callable[[], float] = time.time) -> int:
    """Refresh `heartbeat` on this process's own plain lease records -> how many were refreshed (0 = holds none; never takes a lease).
    GUARD lease-hog-heartbeat 12-21 (18:46: a lane's nofocus sweep_campaign.py ran one long engine and was broken as a hog at 182 s with
    heartbeat_age=unknown): a run that legitimately holds the lease past HOG_S calls this while its engine is alive (sweep_campaign polls
    every HEARTBEAT_INTERVAL_S), so it reads as alive, not hung. Batch holders keep their own heartbeat (holder_loop)."""
    n = 0
    with _after_the_lock(_log_default) as later, _queue_lock():
        for path, rec in _records():
            if rec and rec.get("pid") == os.getpid() and not rec.get("batch"):
                n += _beat(path, dict(rec, **_stamp("heartbeat", clock())), later)
    return n


def _beat(path: Path, rec: dict, log: Callable[[str], None]) -> bool:
    """Write a record with a new heartbeat. One that cannot be written (a disk that is full for a moment) ends no run and no batch: the old record
    stays, and the next look tries again."""
    try:
        _write_record(path, rec)
        return True
    except OSError as exc:
        log(f"[host-lease] the heartbeat was not written ({exc}); trying again")
        return False


def _hog(rec: Optional[dict], now: float) -> bool:
    """A plain lane lease held past HOG_S with no heartbeat in that time (GUARD lease-hog). Batches, exclusive (timing) holds, merge/gate
    holders and the legacy guard are never hogs here: they have their own bounds. A merge row says so in its record (`merge`): on 12-21 23:51 the
    gate broke the lease of its own window's save row. A lane's group of games (LANE_GROUP) is a batch, but a lane's: the merge waits until its last
    game may have run HOG_S. Its holder process heartbeats whatever the game does, so its age counts."""
    if not rec or (rec.get("exclusive") and not rec.get("alone")) or rec.get("legacy_guard") or rec.get("merge"):
        return False
    if rec.get("batch"):
        return str(rec["batch"]).startswith(LANE_GROUP) and _age(rec, "since", 0.0, now) > GROUP_START_S + HOG_S
    tag = _holder_tag(rec).lower()
    if tag.startswith(("merge", "gate")) or "merge_gate" in " ".join(map(str, rec.get("argv") or [])):
        return False
    return _age(rec, "heartbeat" if rec.get("heartbeat") else "since", 0.0, now) > HOG_S


def lease_hog_alarm(detail: str) -> None:
    _alarm("lease_hog", detail)


def _alarm(name: str, detail: str) -> None:
    """state/guard-alarms/<name>.json (watchdog GUARD_ALARMS -> NOW ALARM) + a W135 GUARD line (scripts/slot_lock.alarm's format).
    A private lease file (tests) writes only under MC2_LEASE_HOG_OPS; never the live ops dir. Never raises."""
    ops = os.environ.get("MC2_LEASE_HOG_OPS") or (None if redirected() else os.environ.get("MC2_OPS_DIR") or "A:/Games/mc2-ops")  # drive-path: ok
    if not ops:
        return
    now = time.time()
    try:
        d = Path(ops) / "state" / "guard-alarms"
        d.mkdir(parents=True, exist_ok=True)
        p = d / f"{name}.json"
        old = _read(p) or {}
        hits = (old.get("hits") or [])[-19:] + [{"at": now, "detail": detail[:300]}]
        p.write_text(json.dumps({"name": name, "at": now, "detail": detail[:300], "hits": hits}), encoding="utf-8")
        with (Path(ops) / "W135-queue.txt").open("ab") as f:
            f.write(f"{time.strftime('%H:%M', time.localtime(now))} GUARD {name.upper()} {detail[:300]}\n".encode("utf-8"))
    except OSError:
        pass


def _break_hogs(live, log):
    """A merge-gate ticket at the head of the queue breaks every lane hog (see HOG_S); returns the records still live."""
    now, keep = time.time(), []
    for p, rec in live:
        cur = _read(p)
        if cur and _hog(cur, now):
            limit = f"{GROUP_START_S + HOG_S:.0f} s" if cur.get("batch") else f"{HOG_S:.0f} s without a heartbeat"
            detail = f"merge gate pid {os.getpid()} broke the host game lease of {_describe(cur)} (held > {limit})"
            log(f"[host-lease] LEASE_HOG: {detail}")
            _note_taken(cur, f"the merge took it (pid {os.getpid()}) after {_age(cur, 'since', 0.0, now):.0f} s; a lane has it for {limit} at most "
                             "while a merge waits", game=_plays(cur), hog=True)
            _remove_records([(p, cur)])
            lease_hog_alarm(detail)
            continue
        keep.append((p, rec))
    return keep


# ---------------------------------------------------------------- batch lease (hold / release)
# WHY: a proof chain (deploy check, smoke, capture, determinism pair) is several runner processes; between two of them another lane
# could take the lease and interleave its engine with the chain. `hold` parks the lease in a small holder process of its own (an agent's
# shell does not outlive one tool call, so no caller pid would do); runner processes started with MC2_HOST_LEASE_BATCH=<tag> enter it.
# The lease still ends on a dead holder pid (the usual rule), on `release`, and at the TTL, so a forgotten hold cannot wedge the host.

def _retry_file_change(operation, *args, **kwargs):
    """Windows readers can briefly deny replacement or deletion of a lease record."""
    deadline = time.monotonic() + 2.0
    while True:
        try:
            return operation(*args, **kwargs)
        except PermissionError as exc:
            remaining = deadline - time.monotonic()
            if getattr(exc, "winerror", None) not in (5, 32) or remaining <= 0:
                raise
            time.sleep(min(0.02, remaining))


def _write_record(path: Path, rec: dict) -> None:
    tmp = path.with_name(path.name + f".{os.getpid()}.tmp")
    try:
        tmp.write_text(json.dumps(rec), encoding="utf-8")
        _retry_file_change(os.replace, tmp, path)
    except OSError:
        tmp.unlink(missing_ok=True)      # a full disk leaves half a file
        raise


def _batch_over() -> None:
    """The holder's record is gone. That is how a batch ends (release_batch); only a note left for it says that it was taken away."""
    held = _process_state().get("held")
    note = _note_for(held) if held else None
    if note and not note.get("over"):
        held["note"] = note
        _close_hold(note["why"])
    else:
        _close_hold()


def _end_batch(why: str) -> None:
    """The holder ends its own batch: leave word for a member that still plays, then give the card back."""
    with _queue_lock():
        for _, rec in _records():
            if rec and rec.get("pid") == os.getpid():
                _note_taken(rec, why, game=_plays(rec), over=True)
    release()


def holder_loop(tag: str, ttl_s: float, *, exclusive: Optional[bool] = None, owner_pid: Optional[int] = None,
                owner_created: Optional[str] = None, log: Callable[[str], None] = _log_default,
                sleep: Callable[[float], None] = time.sleep, clock: Optional[Callable[[], float]] = None, timeout_s: Optional[float] = None) -> int:
    """Body of the holder process: take the lease (waiting as usual), mark it as batch `tag`, keep it until it is released, taken
    away, its owner process dies, or the TTL passes. -> 0 on a normal end, 4 when the lease could not be taken. `clock` (tests): instead of _boot.
    `owner_pid` 0 means unowned (the CLI `hold`, whose caller exits on purpose): then only the TTL and idle reclaim bound it."""
    ttl_s = min(ttl_s, batch_cap_s(tag))                         # defence in depth: the holder never outlives the cap even when called directly
    owner = int(owner_pid) if owner_pid is not None else 0     # 0 = unowned: no caller process outlives this hold
    owner = owner if owner > 0 else None
    created = owner_created if owner_created not in (None, "", "None") else (
        child_registry.process_create_time(owner) if owner else None)
    try:
        acquire(f"batch {tag}", log=log, exclusive=exclusive, timeout_s=timeout_s)
    except HostLeaseBusy as exc:
        log(f"[host-lease] batch {tag}: {exc}")
        return 4
    clock = clock or _boot
    end, beat = clock() + ttl_s, clock()
    with _queue_lock():
        paths = [p for p, r in _records() if _ours(r)]
        for path in paths:
            rec = dict(_read(path) or {}, batch=tag, **_stamp("heartbeat"), expires=time.time() + ttl_s, expires_boot=_boot() + ttl_s, label=f"batch {tag}")
            if owner:
                rec.update(owner_pid=owner, owner_created=created)
            _write_record(path, rec)
    path = paths[0]
    while True:
        cur = _read(path)
        if not cur or cur.get("pid") != os.getpid() or cur.get("batch") != tag:
            _batch_over()
            return 0                                   # released (or cleared) from outside
        if clock() >= end:
            log(f"[host-lease] BATCH CAP: batch {tag} held the lease its full {ttl_s:.0f} s wall clock (a batch may cover only back-to-back game runs), releasing it NOW; re-queue per run")
            _end_batch(f"the batch reached its limit of {ttl_s:.0f} s")
            return 0
        if _owner_alive(cur) is False:
            log(f"[host-lease] reclaimed orphan batch holder {tag} (owner pid {cur.get('owner_pid')} dead)")
            _end_batch(f"the process that started the batch (pid {cur.get('owner_pid')}) is gone")
            return 0
        if clock() - beat >= HEARTBEAT_INTERVAL_S:
            with _after_the_lock(log) as later, _queue_lock():
                for held_path in paths:
                    rec = _read(held_path)
                    if rec and rec.get("pid") == os.getpid() and rec.get("batch") == tag and _beat(held_path, dict(rec, **_stamp("heartbeat")), later):
                        beat = clock()
        sleep(POLL_S)


def hold(tag: str, ttl_s: float = DEFAULT_BATCH_TTL_S, *, timeout_s: Optional[float] = None, exclusive: Optional[bool] = None,
         owner_pid: Optional[int] = None, log: Callable[[str], None] = _log_default, made_room: bool = False) -> int:
    """Start the holder process and wait until it holds the lease. -> its pid. Raises HostLeaseBusy when it cannot.
    `made_room`: the batch gave its lease to a merge row, so a capture stage's quiet marker makes the holder wait instead of end.
    The holder is reclaimed as soon as `owner_pid` (default: this process) dies, so a killed batch cannot wedge the host;
    pass 0 for a hold whose caller is meant to exit (the `hold` CLI)."""
    import subprocess
    try:
        from scripts import console_child         # type: ignore
    except ImportError:
        sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
        import console_child                       # type: ignore
    if not tag or not all(c.isalnum() or c in "-_." for c in tag):
        raise ValueError(f"batch tag {tag!r}: use letters, digits, '-', '_' or '.'")
    ttl_s = min(max(ttl_s, 1.0), batch_cap_s(tag))   # the wall-clock cap: a longer request is shortened (see the module docstring)
    owner = os.getpid() if owner_pid is None else int(owner_pid)
    inherited = next((r for _, r in _records() if _batch_member(r) and _holder_alive(r)), None)
    if inherited:
        if inherited["batch"] == tag:
            return inherited["pid"]
        raise HostLeaseBusy(f"cannot nest a host lease batch inside {_describe(inherited)}")
    timeout_s = timeout_s if timeout_s is not None else float(os.environ.get(TIMEOUT_ENV) or DEFAULT_TIMEOUT_S)
    flags = 0x00000200 | 0x01000000 if sys.platform == "win32" else 0     # new process group, break away from the caller's job
    argv = [sys.executable, str(Path(__file__).resolve()), "_holder", "--tag", tag, "--ttl", str(ttl_s),
            "--owner-pid", str(owner), "--owner-created", str(child_registry.process_create_time(owner) if owner else None),
            "--wait-timeout", str(timeout_s + 5)]   # until 12-21 the holder gave up after its own 600 s, whatever the caller asked; +5: the caller ends it
    if made_room:
        argv.append("--made-room")
    if _exclusive(exclusive):
        argv.append("--exclusive")
    quiet = {"stdin": subprocess.DEVNULL, "stdout": subprocess.DEVNULL, "stderr": subprocess.DEVNULL}
    try:
        proc = subprocess.Popen(argv, **console_child.child_kwargs(redirected=True, creationflags=flags, **quiet))
    except OSError:                                # the caller's job forbids breakaway: the holder then lives as long as that job
        proc = subprocess.Popen(argv, **console_child.child_kwargs(redirected=True, creationflags=flags & ~0x01000000, **quiet))
    deadline = time.monotonic() + timeout_s
    last = time.monotonic() - REPORT_EVERY_S + 2.0      # first line only after the holder had time to take a free lease
    while True:
        rec = next((r for _, r in _records() if r and r.get("pid") == proc.pid), None)
        if rec and rec.get("pid") == proc.pid and rec.get("batch") == tag:
            return proc.pid
        holder = next((r for _, r in _records() if _holder_alive(r)), None)
        if proc.poll() is not None:
            raise HostLeaseBusy(f"batch {tag}: holder exited (rc {proc.returncode}); {_describe(holder)}")
        if time.monotonic() >= deadline:
            proc.terminate()
            raise HostLeaseBusy(f"batch {tag}: not held after the wait; the lease is held by {_describe(holder)}")
        if time.monotonic() - last >= REPORT_EVERY_S:
            last = time.monotonic()
            log(f"[host-lease] batch {tag}: waiting for the lease (held by {_describe(holder)})")
        time.sleep(0.25)


def release_batch(tag: str) -> Tuple[bool, Optional[dict]]:
    """End batch `tag`: remove its lease (the holder sees that and exits). -> (removed, the record). Another lease is left alone."""
    with _queue_lock():
        records = _records()
        matched = [(p, r) for p, r in records if r and r.get("batch") == tag]
        if matched:
            _note_taken(matched[0][1], f"pid {os.getpid()} released the batch", game=_plays(matched[0][1]), over=True)
        _remove_records(matched)
        _refresh_game_affinity()
        return bool(matched), matched[0][1] if matched else records[0][1]


# ---------------------------------------------------------------- status / clear-dead

def status() -> dict:
    """What the lease looks like right now: the file, its holder (and whether that process is alive), the engines running."""
    path = lease_path()
    records = [r for _, r in _records() if r]
    rec = next((r for r in records if _holder_alive(r)), records[0] if records else None)
    engines = [{"pid": pid, "image": img, "path": child_registry.image_path(pid)} for pid, img in foreign_engines()]
    return {"path": str(path), "holder": rec, "holder_alive": _holder_alive(rec) if rec else False,
            "slots": records, "engines": engines, "off": disabled(lambda m: None), "private": redirected()}


def slots_free() -> bool:
    """True when fewer live holders than game slots: a launch could be admitted now. Read-only: queues nothing, takes nothing."""
    live = sum(1 for _, r in _records() if r and _holder_alive(r))
    return live < slot_count()


def clear_dead() -> Tuple[bool, Optional[dict]]:
    """Remove a lease whose holder process is gone. -> (removed, the record). A live holder is left alone: that lane is running."""
    with _queue_lock():
        removed = None
        records = _records()
        for path, rec in records:
            if path.exists() and not _holder_alive(rec):
                removed = rec
        _remove_records([(p, r) for p, r in records if r and p.exists() and not _holder_alive(r)
                         and not (_read(p) or {}).get("legacy_guard")])
        return removed is not None, removed or next((r for _, r in records if r), None)


def _print_status(st: dict) -> int:
    print(f"host lease file: {st['path']}" + (" (private, test)" if st["private"] else "") + (" [OFF: owner]" if st["off"] else ""))
    rec = st["holder"]
    if rec is None:
        print("holder: none (free)")
        code = 0
    else:
        since = time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(float(rec.get("since", 0))))
        print(f"holder: {_describe(rec)} since {since}, process {'ALIVE' if st['holder_alive'] else 'DEAD (clear-dead removes it)'}")
        code = 1 if st["holder_alive"] else 2
    for e in st["engines"]:
        print(f"engine: {e['image']} pid {e['pid']} {e['path'] or ''}")
    if not st["engines"]:
        print("engines running: none")
    return code


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(prog="host_lease", description="the host-wide engine lease")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("status", help="holder, whether it is alive, engines running (exit 0 free / 1 held / 2 held by a dead process)")
    sub.add_parser("free", help="exit 0 when a game slot can be admitted now (fewer live holders than slots), 1 when every slot is held; takes no ticket (box_run uses it to avoid holding a GPU while waiting for this lease)")
    sub.add_parser("line", help="who has the card, who waits, how long and for what (read only)")
    sub.add_parser("clear-dead", help="remove the lease when its holder process is dead; a live holder is left alone")
    h = sub.add_parser("hold", help="hold the lease for a chain of runs: start a holder process, print the env line the chain's runs need")
    h.add_argument("--tag", required=True, help="batch name; runs started with MC2_HOST_LEASE_BATCH=<tag> enter the held lease")
    h.add_argument("--exclusive", action="store_true", default=None)
    h.add_argument("--ttl", type=float, default=DEFAULT_BATCH_TTL_S, help=f"seconds until the lease lapses (capped at {BATCH_MAX_S:.0f}, merge-gate-* tags at {MERGE_BATCH_MAX_S:.0f})")
    h.add_argument("--wait-timeout", type=float, default=None, help="seconds to wait for the lease (default MC2_HOST_LEASE_TIMEOUT or 600)")
    r = sub.add_parser("release", help="end a batch lease taken with hold")
    r.add_argument("--tag", required=True)
    hl = sub.add_parser("_holder")                 # the holder process itself; started by hold
    hl.add_argument("--tag", required=True)
    hl.add_argument("--exclusive", action="store_true", default=None)
    hl.add_argument("--ttl", type=float, required=True)
    hl.add_argument("--owner-pid", type=int, default=None)      # the process that started the batch (hold passes its own)
    hl.add_argument("--owner-created", default=None)
    hl.add_argument("--wait-timeout", type=float, default=None)
    hl.add_argument("--made-room", action="store_true")
    argv = ["clear-dead" if a == "--clear-dead" else a for a in (sys.argv[1:] if argv is None else argv)]   # deploy_lease spelling
    args = ap.parse_args(argv)
    if args.cmd == "status":
        return _print_status(status())
    if args.cmd == "line":
        print(line_text())
        return 0
    if args.cmd == "free":
        return 0 if slots_free() else 1
    if args.cmd == "_holder":
        if args.made_room:
            _made_room(args.wait_timeout)
        return holder_loop(args.tag, args.ttl, exclusive=args.exclusive, owner_pid=args.owner_pid,
                           owner_created=args.owner_created, timeout_s=args.wait_timeout)
    if args.cmd == "hold":
        try:
            pid = hold(args.tag, args.ttl, timeout_s=args.wait_timeout, exclusive=args.exclusive, owner_pid=0)
        except (HostLeaseBusy, ValueError) as exc:
            print(f"[host-lease] {exc}", file=sys.stderr)
            return 4
        print(f"[host-lease] batch {args.tag} held by pid {pid} for at most {min(args.ttl, batch_cap_s(args.tag)):.0f} s; "
              f"run the chain with {BATCH_ENV}={args.tag}, end it with: host_lease release --tag {args.tag}")
        return 0
    if args.cmd == "release":
        removed, rec = release_batch(args.tag)
        print(f"[host-lease] batch {args.tag} released" if removed else
              f"[host-lease] batch {args.tag} not held (lease: {_describe(rec) if rec else 'free'})")
        return 0 if removed else 1
    removed, rec = clear_dead()
    if removed:
        print(f"[host-lease] cleared the lease left by {_describe(rec)}")
    elif rec is None:
        print("[host-lease] no lease to clear")
    else:
        print(f"[host-lease] NOT cleared: {_describe(rec)} is alive; wait for that run")
    return 0 if removed or rec is None else 1


if __name__ == "__main__":
    sys.exit(main())
