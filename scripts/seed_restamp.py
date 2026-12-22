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


def restamp(seed=None, log=print, gone=None) -> int:
    """Returns the number of receipt rows re-stamped, or -1 when skipped/failed. `gone`: the one install that was deleted, so only the seed it linked
    from. With neither: the merge's seed and the lanes' (smoke_lib/paths.py)."""
    if seed is None and os.environ.get('PYTEST_CURRENT_TEST'):
        return -1   # a unit test never writes into the live seeds
    if seed is None and not os.environ.get('MC2_LEAN_SEED'):
        from smoke_lib.paths import LANE_SEED_ROOT, LEAN_SEED_ROOT, seed_near
        if gone is not None:
            return restamp(seed_near(gone), log)
        done = [restamp(s, log) for s in (LEAN_SEED_ROOT, LANE_SEED_ROOT)]
        return sum(n for n in done if n > 0) if max(done) >= 0 else -1
    try:
        seed = Path(seed or os.environ['MC2_LEAN_SEED'])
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
