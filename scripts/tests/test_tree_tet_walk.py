"""TREE-TT-3: a numpy mirror of shaders/vulkan/include/rt_tree_tet.slang (back-face hull candidate, backward exit-face walk) against the exact chord sum."""
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import tree_foliage_cook as c  # noqa: E402

STEP_CAP = 64
FACE = ((1, 2, 3), (0, 3, 2), (0, 1, 3), (0, 2, 1))   # kTetFace in rt_tree_tet.slang: outward-wound triangle opposite vertex f


def _side(a, b, o, d):
    return d @ np.cross(a - o, b - o)


def walk_depth(p, start, o, d, max_s):
    """tetWalkDepth: o inside tet `start`, unit d."""
    tau, s_prev, t = 0.0, 0.0, start
    for _ in range(STEP_CAP):
        v = p['verts'][p['tets'][t]].astype(np.float64)
        face = -1
        for f, (a, b, q) in enumerate(FACE):
            if face < 0 and _side(v[a], v[b], o, d) >= 0 and _side(v[b], v[q], o, d) >= 0 and _side(v[q], v[a], o, d) >= 0:
                face = f
        if face < 0:
            return tau
        a, b, q = FACE[face]
        n = np.cross(v[b] - v[a], v[q] - v[a])
        den = n @ d
        s_exit = n @ (v[a] - o) / den if den > 1e-12 else max_s
        s_exit = min(max(s_exit, s_prev), max_s)
        tau += p['sigma'][t] * (s_exit - s_prev)
        s_prev = s_exit
        nxt = p['adj'][t, face]
        if nxt < 0 or s_exit >= max_s:
            return tau
        t = nxt
    return tau


def tet_transmittance(p, o2w_rows, origin, direction, ray_end, t_min=0.5):
    """rtTreeTetTransmittance for one instance: o2w_rows is the 3x4 object-to-world matrix."""
    m, tr = o2w_rows[:, :3], o2w_rows[:, 3]
    minv = np.linalg.inv(m)
    d_obj = minv @ direction
    o_obj = minv @ (origin - tr)
    scale = np.linalg.norm(d_obj)
    V = p['verts'].astype(np.float64)
    tau_total = 0.0
    for h, tri in enumerate(p['hull']):
        a, b, q = V[tri]
        e1, e2 = b - a, q - a
        pv = np.cross(d_obj, e2)
        det = e1 @ pv
        if abs(det) < 1e-14:
            continue
        tv = o_obj - a
        u = tv @ pv / det
        qv = np.cross(tv, e1)
        w = d_obj @ qv / det
        t = e2 @ qv / det
        if u < 0 or w < 0 or u + w > 1 or t < t_min or t > ray_end:
            continue
        if det > 0:   # front face (entering): the shader skips it
            continue
        eps = 1e-3 * scale
        d = -d_obj / scale
        p_exit = o_obj + d_obj * t
        max_s = max(0.0, (t - t_min) * scale)
        tau_total += walk_depth(p, int(p['hull_tet'][h]), p_exit + d * eps, d, max(0.0, max_s - eps))
    return float(np.exp(-tau_total))


def _forward_depth(p, o, d):
    """Exact sigma * chord over t >= 0 of the ray o + t d."""
    nrm, off = c._planes(p)
    te, tx, _ = c._chords(nrm, off, o[None], d)
    return float((np.maximum(tx[0] - np.maximum(te[0], 0.0), 0.0) * p['sigma']).sum())


def _proxy(n=3, rho=0.5):
    dens = np.zeros((n + 2, n + 2, n + 2))
    dens[1:n + 1, 1:n + 1, 1:n + 1] = rho
    return c.grid_tet_mesh(dens, np.zeros(3), 1.0)


def test_hull_is_wound_outward_and_tets_are_positive():
    p = _proxy()
    V = p['verts'].astype(np.float64)
    T = V[p['tets']]
    assert (np.einsum('ij,ij->i', T[:, 1] - T[:, 0], np.cross(T[:, 2] - T[:, 0], T[:, 3] - T[:, 0])) > 0).all()
    H = V[p['hull']]
    n = np.cross(H[:, 1] - H[:, 0], H[:, 2] - H[:, 0])
    cen = T[p['hull_tet']].mean(1)
    assert (np.einsum('ij,ij->i', n, H[:, 0] - cen) > 0).all()
    for f, (a, b, q) in enumerate(FACE):
        nf = np.cross(T[:, b] - T[:, a], T[:, q] - T[:, a])
        assert (np.einsum('ij,ij->i', nf, T[:, f] - T[:, a]) < 0).all()


def test_backward_walk_matches_the_exact_chord_sum_through_a_scaled_rotated_instance():
    p = _proxy(3, 0.5)
    rng = np.random.default_rng(11)
    ang = 0.7
    rot = np.array([[np.cos(ang), -np.sin(ang), 0], [np.sin(ang), np.cos(ang), 0], [0, 0, 1]])
    m = rot * 2.5
    o2w = np.c_[m, np.array([10.0, -4.0, 3.0])]
    centre_w = o2w @ np.array([2.5, 2.5, 2.5, 1.0])
    checked = 0
    for _ in range(60):
        d = rng.normal(size=3)
        d /= np.linalg.norm(d)
        # start outside, or inside the canopy (a tree receiver): both must give the same answer as the exact sum from the start point
        origin = centre_w - d * rng.uniform(-5.0, 40.0) + rng.uniform(-2, 2, 3)
        got = tet_transmittance(p, o2w, origin, d, 512.0)
        minv = np.linalg.inv(m)
        d_obj, o_obj = minv @ d, minv @ (origin - o2w[:, 3])
        scale = np.linalg.norm(d_obj)
        # exact: only the part of the object-space line with world t >= 0.5 counts
        o_start = o_obj + d_obj * 0.5
        tau = _forward_depth(p, o_start, d_obj / scale)
        assert np.isclose(got, np.exp(-tau), atol=2e-3), (got, np.exp(-tau))
        checked += tau > 0
    assert checked > 10


def test_step_cap_leaks_light_instead_of_hanging():
    p = _proxy(3, 50.0)
    start = int(p['hull_tet'][0])
    o = p['verts'][p['tets'][start]].mean(0).astype(np.float64)
    tau = walk_depth(dict(p, sigma=np.full(len(p['tets']), 50.0)), start, o, np.array([0.0, 0.0, 1.0]), 1e9)
    assert np.isfinite(tau)


def test_shader_wiring_is_pinned():
    inc = (ROOT / 'shaders/vulkan/include/rt_tree_tet.slang').read_text()
    assert 'kTetStepCap = 64' in inc and 'CandidateTriangleFrontFace' in inc and 'kTetMask = 0x40u' in inc
    for f in ('rt_sun_shadow.slang', 'receiver_sun_shadow.slang'):
        t = (ROOT / 'shaders/vulkan/include' / f).read_text()
        assert 'rt_tree_tet.slang' in t and 'sunTetData' in t and 'rtTreeTetTransmittance' in t, f


FIXTURE = ROOT / 'tests' / 'unit' / 'data' / 'tetproxy_min.bin'


def _fixture_proxy():
    dens = np.zeros((2, 2, 1))
    dens[0, 0, 0], dens[1, 0, 0], dens[1, 1, 0] = 0.5, 1.0, 2.0
    return c.grid_tet_mesh(dens, np.array([0.0, 0.0, 0.0]), 1.0, 1.0)


def test_sidecar_header_is_56_bytes_and_the_cooker_output_is_the_cpp_fixture(tmp_path):
    """The C++ loader (vk_rt_tet.h parseSidecar, tests/unit/test_vk_rt_scene.cpp) loads exactly this file: cook -> load round trip across the language boundary."""
    assert c.struct.calcsize(c._HDR) == 56
    out = tmp_path / 'x.tetproxy.bin'
    c.write_tetproxy(out, _fixture_proxy())
    data = out.read_bytes()
    p = c.read_tetproxy(out)
    assert len(data) == 56 + len(p['verts']) * 12 + len(p['tets']) * 32 + len(p['tets']) * 8 + len(p['hull']) * 12 + len(p['hull']) * 4
    assert FIXTURE.read_bytes() == data, 'regenerate tests/unit/data/tetproxy_min.bin with c.write_tetproxy(path, _fixture_proxy()) and update the C++ counts'
