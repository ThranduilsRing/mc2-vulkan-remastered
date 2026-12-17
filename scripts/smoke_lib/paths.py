"""Shared PC write destinations. Reference inputs and historical archives stay on E:."""
import os

WRITE_DRIVE = (os.environ.get("MC2_WRITE_DRIVE") or "G:").rstrip("/\\")  # drive-path: ok PC write destinations; MC2_WRITE_DRIVE (e.g. F:) moves every root while G: is dead (12-16); smoke_lib/drive_guard.py refuses a bad one
INSTALL_ROOT = WRITE_DRIVE + "/mc2-installs"
PROOF_ROOT = WRITE_DRIVE + "/mc2-proofs"
CRASH_ROOT = WRITE_DRIVE + "/mc2-crashes"
SCRATCH_ROOT = WRITE_DRIVE + "/mc2-tmp"
STRAY_ROOT = PROOF_ROOT + "/stray-diffs"
ASSET_STORE_ROOT = WRITE_DRIVE + "/mc2-asset-store"
COOK_CACHE_ROOT = WRITE_DRIVE + "/mc2-cook-cache"
LEAN_SEED_ROOT = INSTALL_ROOT + "/_lean-seed"
MERGE_GATE_INSTALL = INSTALL_ROOT + "/merge-gate"


# ONE protected-install list for every install GC / cleanup tool (tools/lane_slot.py gc, tools/install_gc.py, A:/Games/mc2-ops/cleanup_lane_install.py).
# Never deleted by any automatic cleanup: owner installs, golden builds, the persistent gate/smoke installs, seeds, mod installs.
PROTECTED_PREFIXES = ("owner-test-", "v0.4", "_", "merge-acceptance", "merge-standing", "mc2-win64-v0.4", "mods", "merge-gate", "mod_smoke", "mod-install")
PROTECTED_SUBSTRINGS = ("v0.4", "owner-test", "_lean-seed", "mc2x", "exodus", "magicexpansion", "mechcommanderomnitech", "mco-carver", "mod-install",
                        "merge-gate", "mod_smoke")


def is_protected_install(name: str) -> bool:
    """True when an install directory name (last path component) is on the shared protected list."""
    n = str(name).replace("\\", "/").rstrip("/").rsplit("/", 1)[-1].lower()
    return n.startswith(PROTECTED_PREFIXES) or any(w in n for w in PROTECTED_SUBSTRINGS)
