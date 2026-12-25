"""Reach repair: every place the mission's scripts name must be as reachable for the player's 'Mechs as it is in MC1.

Two repairs, both after the movement map is finished and before it is written:
* ``reopen``: the closings this converter adds (an object's cell, a building's footprint) must not cut off a named place that MC1's own
  ground (gates and walls closed, bridges open) lets the player reach. The smallest cluster of closed cells that joins it is opened again.
* ``fords``: MC1 marks water as ground that 'Mechs wade through and vehicles do not (sub-cell value 2 = bit 1 only; value 1, a cell only
  vehicles could enter, never occurs). A named place on land that only a short stretch of water separates from the player's ground gets a
  shallow ford of three cells' width: open cells, bed lifted to just under the surface (Terrain::getWater: shallow wades, deep stops 'Mechs).
A named place that no ford of ``MAX_FORD`` cells joins stays out of reach and is reported.
"""

from __future__ import annotations

from collections import deque

import numpy as np
from scipy import ndimage

OPEN, WATER = 0x400, 0x08000000
GAMEPLAY_KINDS = {"control", "tower", "gate_light", "gate_medium", "gate_heavy", "turret_cannon", "turret_missile", "turret_laser",
                  "turret_popup_cannon", "turret_popup_lrm", "turret_popup_srm", "bunker", "comm", "hq", "hpg", "mech_bay", "terminal"}
MAX_FORD = 60            # cells (about 42 world units each)
BED_BELOW = 1.5          # bed height under the plane on a ford (the engine's shallow band is the first ShallowDepth below it)
EIGHT = np.ones((3, 3), int)


def _label(open_):
    return ndimage.label(open_)[0]


def _ring(lab, cell, rad=6):
    """Labels of the open cells in the smallest box around ``cell`` that has any."""
    r, c = cell
    n = lab.shape[0]
    for k in range(rad + 1):
        sl = lab[max(r - k, 0):min(r + k + 1, n), max(c - k, 0):min(c + k + 1, n)].copy()
        found = set(np.unique(sl[sl > 0]).tolist())
        if found:
            return found
    return set()


def _start_labels(lab, starts):
    out = set()
    for s in starts:
        out |= _ring(lab, s, 6)
    return out


def _reached(lab, starts_l, cell):
    return bool(_ring(lab, cell) & starts_l)


def reopen(flags, raw_open, keep_closed, starts, targets) -> list[dict]:
    """Open the smallest closed cluster that joins each named place MC1's ground reaches. ``raw_open``: MC1's own open cells (bridges
    open); ``keep_closed``: cells MC1 closes too (gates, walls). Returns one record per reopened cluster."""
    done = []
    reach_orig = _label(raw_open & ~keep_closed)
    start_o = _start_labels(reach_orig, starts)
    wanted = [t for t in targets if _reached(reach_orig, start_o, t)]
    for _ in range(60):
        open_ = (flags & OPEN) != 0
        lab = _label(open_)
        sl = _start_labels(lab, starts)
        lost = [t for t in wanted if not _reached(lab, sl, t)]
        if not lost:
            break
        cand, _n = ndimage.label(raw_open & ~keep_closed & ~open_, structure=EIGHT)
        best = None
        for t in lost:
            r, c = t
            n = flags.shape[0]
            near = np.unique(cand[max(r - 8, 0):min(r + 9, n), max(c - 8, 0):min(c + 9, n)])
            for i in near[near > 0]:
                cl = cand == i
                if best is not None and cl.sum() >= best[0]:
                    continue
                joined = _label(open_ | cl)
                if _reached(joined, _start_labels(joined, starts), t):
                    best = (int(cl.sum()), cl, t)
        if best is None:
            break
        _size, cl, t = best
        flags[cl] = np.where(flags[cl] & WATER, flags[cl], 0x402)
        rr, cc = np.nonzero(cl)
        done.append({"for": list(t), "cells": int(len(rr)), "box": [int(rr.min()), int(cc.min()), int(rr.max()), int(cc.max())]})
    return done


def _lift(vh, side, plane, cells):
    for r, c in cells:
        for vr in {(r + 1) // 3 - 1, (r + 1) // 3, r // 3, r // 3 + 1}:
            for vc in {(c + 1) // 3 - 1, (c + 1) // 3, c // 3, c // 3 + 1}:
                if 0 <= vr < side and 0 <= vc < side and vh[vr * side + vc] < plane - BED_BELOW:
                    vh[vr * side + vc] = plane - BED_BELOW


def fords(flags, vh, side, plane, starts, targets, raw_open, keep_closed) -> tuple[list[dict], list[list[int]]]:
    """Wade lanes to the named places MC1 reaches over water. Returns (fords made, named places still out of reach)."""
    done = []
    n = flags.shape[0]
    for _ in range(40):
        lab = _label((flags & OPEN) != 0)
        sl = _start_labels(lab, starts)
        lost = [t for t in targets if not _reached(lab, sl, t)]
        if not lost:
            break
        goal_labels = set()
        for t in lost:
            goal_labels |= _ring(lab, t) - sl
        water = (flags & WATER) != 0
        dist = {}
        parent = {}
        todo = deque()
        for r, c in zip(*np.nonzero(np.isin(lab, list(sl)))):
            for dr, dc in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                q = (int(r) + dr, int(c) + dc)
                if 0 <= q[0] < n and 0 <= q[1] < n and water[q] and q not in dist:
                    dist[q], parent[q] = 1, None
                    todo.append(q)
        end = None
        while todo and end is None:
            p = todo.popleft()
            for dr, dc in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                q = (p[0] + dr, p[1] + dc)
                if not (0 <= q[0] < n and 0 <= q[1] < n):
                    continue
                if lab[q] in goal_labels:
                    end = p
                    break
                if water[q] and q not in dist and dist[p] < MAX_FORD:
                    dist[q], parent[q] = dist[p] + 1, p
                    todo.append(q)
        if end is None:
            break
        path = []
        while end is not None:
            path.append(end)
            end = parent[end]
        lane = set(path)
        for r, c in path:
            for dr in (-1, 0, 1):
                for dc in (-1, 0, 1):
                    q = (r + dr, c + dc)
                    if 0 <= q[0] < n and 0 <= q[1] < n and water[q]:
                        lane.add(q)
        for q in lane:
            flags[q] = 0x402
        _lift(vh, side, plane, lane)
        done.append({"cells": len(path), "from": list(path[-1]), "to": list(path[0]), "lane_cells": len(lane)})
    lab = _label((flags & OPEN) != 0)
    sl = _start_labels(lab, starts)
    left = [list(t) for t in targets if not _reached(lab, sl, t)]
    return done, left
