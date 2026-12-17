"""Shared PC write destinations (12-16 layout: the G: scratch SSD died).

FAST (scratch, worktree pool, installs) on F: (870 EVO SSD); build-side caches on A: (SSD, next to the slot worktrees); BULK (proofs,
crash dumps) on the archive HDD under E:/mc2-live only. scripts/smoke_lib/drive_guard.py refuses G: without its SSD marker, E: for FAST
roots and network/huge drives for FAST roots. Env: MC2_WRITE_DRIVE moves the FAST roots, MC2_BULK_ROOT the BULK ones."""
import os

WRITE_DRIVE = (os.environ.get("MC2_WRITE_DRIVE") or "F:").rstrip("/\\")  # drive-path: ok PC FAST root (12-16 layout)
BULK_ROOT = (os.environ.get("MC2_BULK_ROOT") or "E:/mc2-live").rstrip("/\\")  # drive-path: ok PC BULK root on the archive HDD (12-16 layout)
BUILD_DRIVE = "A:"  # drive-path: ok PC build-side caches next to the slot worktrees (12-16 layout)
INSTALL_ROOT = WRITE_DRIVE + "/mc2-installs"
PROOF_ROOT = BULK_ROOT + "/proofs"
CRASH_ROOT = BULK_ROOT + "/crashes"
SCRATCH_ROOT = WRITE_DRIVE + "/mc2-tmp"
STRAY_ROOT = PROOF_ROOT + "/stray-diffs"
ASSET_STORE_ROOT = BUILD_DRIVE + "/mc2-asset-store"
COOK_CACHE_ROOT = BUILD_DRIVE + "/mc2-cook-cache"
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
