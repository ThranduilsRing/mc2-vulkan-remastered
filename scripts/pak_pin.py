"""The game's asset paks are pinned: deploys never repack or rewrite them (owner 12-17 12:08: "never rewrite the game asset pak. it is correct").

merge-1217-104148 repacked paks/loose.mc2pak (13813 files, 6.2 GB, 790 s of a merge's build row) to the identical sha256 because a pack
input receipt missed; every such repack is minutes of merge time and gigabytes of SSD writes. scripts/pak-pin.json names the good paks
by sha256 and size, and a read-only store holds one copy of each. A deploy (merge, lane or game target):
  * keeps an installed pak that matches its pin (hashed, never written);
  * installs a missing pak from the store (one private copy per install, never per deploy: the engine maps paks, so no hard links);
  * NEVER replaces an installed pak that differs from its pin: it is left as it is, the deploy says so, and the NOW alarm pak_rewrite fires;
  * removes a loose file the pak supersedes only when it is byte-identical to what was packed; a changed or new loose asset stays loose
    and overrides the pak (mclib/vfs_index.cpp: loose files on disk win over paks/loose.mc2pak and paks/extras.mc2pak).
Any code path that would write a pinned pak (deploy_payload pack_target / ensure_stock_pak, tools/assets/apply_pack) refuses unless
MC2_PAK_REBUILD=owner-YYYY-MM-DD is set AND that exact token is logged in owner-directives.md first.
"""
from __future__ import annotations

import json
import os
import re
import shutil
from datetime import datetime
from pathlib import Path

PIN_FILE = Path(__file__).resolve().parent / "pak-pin.json"
TOKEN_ENV = "MC2_PAK_REBUILD"
DIRECTIVES = Path(os.environ.get("MC2_OWNER_DIRECTIVES") or "A:/Games/mc2-ops/owner-directives.md")   # drive-path: ok the ops ledger the owner token is checked against; MC2_OWNER_DIRECTIVES overrides
_DEFAULT_ALARM_LOG = Path("A:/Games/mc2-ops/state/pak-rewrite.jsonl")   # drive-path: ok the live NOW alarm log; MC2_PAK_REWRITE_LOG redirects it
ALARM_LOG = _DEFAULT_ALARM_LOG   # MC2_PAK_REWRITE_LOG (read per record) redirects it


class PakRewriteRefused(RuntimeError):
    pass


def pins(path: Path | None = None) -> dict:
    """{"store": dir, "files": {rel: {"sha256", "size"}}}, or {} when no pin file (then nothing is pinned)."""
    override = os.environ.get("MC2_PAK_PIN_FILE", "")
    if override.lower() == "none":   # tests of the repack machinery itself (scripts/tests/conftest.py)
        return {}
    try:
        data = json.loads(Path(path or override or PIN_FILE).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}
    return data if data.get("files") else {}


def accepted(pin: dict) -> set:
    """Every good sha256 of one pinned file: the store's ("sha256") and the other deploy-made ones ("accept": the game-target pak of the
    owner's v0.4 install and the lean seed, which carries kit data, beside the merge/lane one)."""
    return {pin["sha256"], *pin.get("accept", [])}


def owner_token() -> str | None:
    """The owner's rebuild token when it is set AND already logged in owner-directives.md, else None."""
    tok = (os.environ.get(TOKEN_ENV) or "").strip()
    if not re.fullmatch(r"owner-\d{4}-\d{2}-\d{2}", tok):
        return None
    try:
        return tok if tok in DIRECTIVES.read_text(encoding="utf-8", errors="replace") else None
    except OSError:
        return None


def record(kind: str, detail: str, target="") -> None:
    """One state/pak-rewrite.jsonl line; the watchdog raises the NOW alarm pak_rewrite from it. Never raises."""
    log_file = Path(os.environ.get("MC2_PAK_REWRITE_LOG") or ALARM_LOG) if ALARM_LOG == _DEFAULT_ALARM_LOG else ALARM_LOG
    try:
        log_file.parent.mkdir(parents=True, exist_ok=True)
        with log_file.open("a", encoding="utf-8") as f:
            f.write(json.dumps({"t": datetime.now().isoformat(timespec="seconds"), "kind": kind, "detail": detail[:600],
                                "target": str(target)}) + "\n")
    except OSError:
        pass


def guard_write(what: str, target="") -> None:
    """Call before any step that would write a pinned pak. Raises PakRewriteRefused unless nothing is pinned or the owner's token is set."""
    if not pins():
        return
    tok = owner_token()
    if tok:
        record("owner_rebuild", f"{what}: allowed by {TOKEN_ENV}={tok}", target)
        return
    record("refused", f"{what}: refused (paks are pinned; {TOKEN_ENV}=owner-YYYY-MM-DD logged in owner-directives.md overrides)", target)
    raise PakRewriteRefused(f"[PAK_PIN] REFUSED {what}: the game asset paks are pinned (scripts/pak-pin.json); a deploy never repacks or "
                            f"rewrites them. Ship a changed asset as a loose override or a mod pack. Owner override: {TOKEN_ENV}=owner-YYYY-MM-DD, "
                            f"logged in owner-directives.md first.")


def store_path(pin: dict, rel: str, store: Path) -> Path:
    return store / f"{pin['sha256']}-{Path(rel).name}"


def apply(target, hashes: dict, sha256_file, hash_with_stamp, log=print, prune: bool = True) -> str:
    """The deploy's pak step while paks are pinned. Fills `hashes` for every pinned file present. Returns a status line:
    'OK pinned ...', or 'FAIL ...' when a pinned pak is missing from both the install and the store."""
    p = pins()
    target, store = Path(target), Path(p["store"])
    kept, installed, differs = [], [], []
    for rel, pin in p["files"].items():
        dst = target / rel
        if not dst.is_file():
            src = store_path(pin, rel, store)
            if not src.is_file():
                return f"FAIL pinned {rel} is not installed and not in the store ({src})"
            dst.parent.mkdir(parents=True, exist_ok=True)
            tmp = dst.with_name(f".{dst.name}.pin-{os.getpid()}")
            shutil.copyfile(src, tmp)
            if sha256_file(tmp) != pin["sha256"]:
                tmp.unlink(missing_ok=True)
                return f"FAIL copy of the pinned {rel} from the store does not match its pin"
            os.replace(tmp, dst)
            installed.append(rel)
        digest, size, stamp = hash_with_stamp(dst, sha256_file)
        hashes[rel] = (digest, size, None, stamp)
        if digest not in accepted(pin):
            differs.append(f"{rel} sha256 {digest[:12]} is none of its pins {sorted(d[:12] for d in accepted(pin))}")
        elif rel not in installed:
            kept.append(rel)
    if differs:
        record("differs", "; ".join(differs), target)
        log(f"WARN [PAK_PIN] installed pak differs from its pin and was NOT rewritten: {'; '.join(differs)}")
    removed, overrides = 0, []
    try:   # prune=False (--no-pack, editor deploys): the loose tree stays as the old pack step left it
        manifest = json.loads((target / "paks/pack-manifest.json").read_text(encoding="utf-8")) if prune else {}
    except (OSError, ValueError):
        manifest = {}
    for rel, packed in (manifest.get("remove") or {}).items():
        f = target / rel
        if not f.is_file():
            hashes.pop(rel, None)
            continue
        if sha256_file(f) == packed:
            f.unlink()
            hashes.pop(rel, None)
            removed += 1
        else:
            overrides.append(rel)
    if overrides:
        log(f"[PAK_PIN] {len(overrides)} changed loose asset(s) stay loose and override the pinned pak: {', '.join(overrides[:8])}"
            + (" ..." if len(overrides) > 8 else ""))
    return (f"OK pinned paks kept={len(kept)} installed-from-store={len(installed)} differs={len(differs)}; "
            f"{removed} superseded loose files removed, {len(overrides)} loose overrides (no repack)")
