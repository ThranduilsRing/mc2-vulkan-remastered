"""Re-stamp the lean seed's verification receipts after we deleted hardlinked installs.

Deleting (or creating) a hardlink to a seed file bumps its NTFS ChangeTime without touching the bytes. The seed receipt keys on
ChangeTime (so a same-size edit with a restored mtime is still caught), so every lane/merge install delete used to invalidate the cache
and the next `make-isolated-deploy` re-hashed the whole seed (merge-1215-123835: 1755 s for 18 GB under lane contention).

`restamp()` accepts a new stamp ONLY when device, inode, size and mtime still equal the verified entry (make-isolated-deploy
refresh_link_receipts); any other drift keeps the old stamp and still forces a re-hash. Call it after our own install deletes.
Best effort: never raises, never blocks a gate for long.
"""
from __future__ import annotations

import importlib.util
import os
from pathlib import Path

_TOOL = Path(__file__).with_name('make-isolated-deploy.py')


def restamp(seed=None, log=print) -> int:
    """Returns the number of receipt rows re-stamped, or -1 when skipped/failed."""
    try:
        if seed is None:
            from smoke_lib.paths import LEAN_SEED_ROOT
            seed = os.environ.get('MC2_LEAN_SEED', LEAN_SEED_ROOT)
        seed = Path(seed)
        if not (seed / '.deployed_manifest.csv').is_file():
            return -1
        spec = importlib.util.spec_from_file_location('make_isolated_deploy_restamp', _TOOL)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        n = mod.restamp_seed(seed)
        log(f'[seed_restamp] re-stamped {n} seed receipt rows in {seed}')
        return n
    except Exception as exc:  # a cache refresh must never fail a gate or a release
        log(f'[seed_restamp] skipped: {type(exc).__name__}: {exc}')
        return -1
