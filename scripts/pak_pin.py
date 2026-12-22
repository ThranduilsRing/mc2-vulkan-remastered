"""The game's asset paks are pinned: deploys never repack or rewrite them (owner 12-17 12:08: "never rewrite the game asset pak. it is correct").

merge-1217-104148 repacked paks/loose.mc2pak (13813 files, 6.2 GB, 790 s of a merge's build row) to the identical sha256 because a pack
input receipt missed; every such repack is minutes of merge time and gigabytes of SSD writes. scripts/pak-pin.json names the good paks
by sha256 and size, and a read-only store holds one copy of each. A deploy (merge, lane or game target):
  * keeps an installed pak that matches its pin (hashed, never written);
  * installs a missing pak from the store (one private copy per install, never per deploy: the engine maps paks, so no hard links);
  * NEVER replaces an installed pak that differs from its pin: it is left as it is, the deploy says so, and the NOW alarm pak_rewrite fires;
  * removes a loose file the pak supersedes only when it is byte-identical to what was packed AND paks/pack-manifest.json describes the
    paks actually installed (every pin holds, every manifest unit sha256 is the installed pak); a changed or new loose asset stays loose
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


class PakPinInvalid(PakRewriteRefused):
    """The pin file is missing, unreadable or malformed: the paks stay pinned (fail closed), so every pak writer refuses too."""


def pins(path: Path | None = None) -> dict:
    """{"store": dir, "files": {rel: {"sha256", "size"}}}, or {} only for MC2_PAK_PIN_FILE=none (nothing pinned, on purpose).
    A pin file that cannot be read or parsed, or has no valid pins, raises PakPinInvalid: it never disables the write guard."""
    override = os.environ.get("MC2_PAK_PIN_FILE", "")
    if override.lower() == "none":   # tests of the repack machinery itself (scripts/tests/conftest.py)
        return {}
    pin_file = Path(path or override or PIN_FILE)
    try:
        data = json.loads(pin_file.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise PakPinInvalid(f"[PAK_PIN] REFUSED: cannot read the pin file {pin_file}: {exc}") from exc
    data = data if isinstance(data, dict) else {}
    files = data.get("files")
    if (not isinstance(data.get("store"), str) or not isinstance(files, dict) or not files
            or not all(isinstance(pin, dict) and isinstance(pin.get("sha256"), str) for pin in files.values())):
        raise PakPinInvalid(f"[PAK_PIN] REFUSED: {pin_file} has no valid pins (needs \"store\" and \"files\": {{rel: {{\"sha256\"}}}})")
    return data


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
    try:
        if not pins():
            return
    except PakPinInvalid as exc:
        record("refused", f"{what}: {exc}", target)
        raise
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


def superseded(target, digest) -> dict:
    """{rel: sha256 packed} of the loose files that apply() would remove again: the install holds every pinned pak on its pin, and the pack
    manifest beside them describes exactly those paks. {} on any doubt, so the deploy copies the loose files as before (merge windows copied
    about 2,250 files and deleted 2,461 on every deploy, 12-22). `digest(path)` -> sha256."""
    target = Path(target)
    try:
        got = {rel: digest(target / rel) for rel in pins()["files"]}
        if any(got[rel] not in accepted(pin) for rel, pin in pins()["files"].items()):
            return {}
        manifest = json.loads((target / "paks/pack-manifest.json").read_text(encoding="utf-8"))
        units, remove = manifest["units"], manifest["remove"]
        if not units or any((got[rel] if rel in got else digest(target / rel)) != unit["sha256"] for rel, unit in units.items()):
            return {}
        return dict(remove)
    except (OSError, ValueError, KeyError, TypeError, AttributeError, PakRewriteRefused):
        return {}


def apply(target, hashes: dict, sha256_file, hash_with_stamp, log=print, prune: bool = True, digest=None) -> str:
    """The deploy's pak step while paks are pinned. Fills `hashes` for every pinned file present. Returns a status line:
    'OK pinned ...', or 'FAIL ...' when a pinned pak is missing from both the install and the store.
    `digest(path)` may answer from a hash receipt whose full file stamp still matches (6.9 GB of paks that no deploy writes); without it every
    installed file is read. A copy from the store is always read back."""
    installed_sha = digest or sha256_file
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
        found, size, stamp = hash_with_stamp(dst, installed_sha)
        hashes[rel] = (found, size, None, stamp)
        if found not in accepted(pin):
            differs.append(f"{rel} sha256 {found[:12]} is none of its pins {sorted(d[:12] for d in accepted(pin))}")
        elif rel not in installed:
            kept.append(rel)
    if differs:
        record("differs", "; ".join(differs), target)
        log(f"WARN [PAK_PIN] installed pak differs from its pin and was NOT rewritten: {'; '.join(differs)}")
    removed, overrides, skipped = 0, [], ""
    try:   # prune=False (--no-pack, editor deploys): the loose tree stays as the old pack step left it
        manifest = json.loads((target / "paks/pack-manifest.json").read_text(encoding="utf-8")) if prune else {}
    except (OSError, ValueError):
        manifest = {}
    if manifest.get("remove"):
        # A loose file goes only when the pak that holds it is the one installed: every pinned file on its pin, and every pak the
        # manifest describes ("units") is the installed one, byte for byte. An accepted pak beside another variant's manifest, a
        # pak off its pin or a manifest without units keeps every loose file (they win over the pak, so nothing is lost).
        units = manifest.get("units") if isinstance(manifest.get("units"), dict) else {}
        if differs:
            skipped = "a pinned file differs from its pin"
        elif not units:
            skipped = "pack-manifest.json names no pak units"
        else:
            for rel, unit in units.items():
                f = target / rel
                got = hashes[rel][0] if rel in hashes else (installed_sha(f) if f.is_file() else None)
                if not isinstance(unit, dict) or got != unit.get("sha256"):
                    skipped = f"installed {rel} is not the pak pack-manifest.json describes"
                    break
        if skipped:
            log(f"WARN [PAK_PIN] loose files NOT pruned: {skipped}")
            manifest = {}
    for rel, packed in (manifest.get("remove") or {}).items():
        f = target / rel
        if not f.is_file():
            hashes.pop(rel, None)
            continue
        if installed_sha(f) == packed:
            f.unlink()
            hashes.pop(rel, None)
            removed += 1
        else:
            overrides.append(rel)
    if overrides:
        log(f"[PAK_PIN] {len(overrides)} changed loose asset(s) stay loose and override the pinned pak: {', '.join(overrides[:8])}"
            + (" ..." if len(overrides) > 8 else ""))
    return (f"OK pinned paks kept={len(kept)} installed-from-store={len(installed)} differs={len(differs)}; "
            f"{removed} superseded loose files removed, {len(overrides)} loose overrides (no repack)"
            + (f"; prune skipped: {skipped}" if skipped else ""))
