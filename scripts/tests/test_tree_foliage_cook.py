import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import tree_foliage_cook as c  # noqa: E402


def _leaf_mesh(n=40, seed=3):
    """n tessellated quad 'leaves' (4x4 grid = 32 tris) scattered in a box; UV = full window."""
    rng = np.random.default_rng(seed)
    pos, uv, idx = [], [], []
    g = np.stack(np.meshgrid(np.linspace(0, 1, 5), np.linspace(0, 1, 5)), -1).reshape(-1, 2)
    quad = []
    for y in range(4):
        for x in range(4):
            a = y * 5 + x
            quad += [a, a + 1, a + 5, a + 1, a + 6, a + 5]
    for i in range(n):
        o = rng.random(3) * 20
        pos.append(np.c_[g[:, 0] * 2 + o[0], g[:, 1] * 3 + o[1], np.full(25, o[2])])
        uv.append(g)
        idx.append(np.array(quad) + 25 * i)
    nrm = np.tile([0., 0., 1.], (25 * n, 1))
    return dict(attrs={'POSITION': np.concatenate(pos).astype(np.float32), 'NORMAL': nrm.astype(np.float32),
                       'TEXCOORD_0': np.concatenate(uv).astype(np.float32)},
                idx=np.concatenate(idx).astype(np.uint32), cls='leaf', tex=0, node=0)


TEX = np.full((8, 8, 4), 255, np.uint8)


def test_dedupe_drops_coincident_triangles_of_either_winding_and_keeps_uv_distinct_ones():
    pos = np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 0]], np.float32)
    uv = np.array([[0, 0], [1, 0], [0, 1], [.5, .5]], np.float32)
    idx = np.array([0, 1, 2, 0, 2, 1, 3, 1, 2], np.uint32)
    assert c.dedupe_tris(pos, idx).reshape(-1, 3).tolist() == [[0, 1, 2]]
    assert c.dedupe_tris(pos, idx, uv).reshape(-1, 3).tolist() == [[0, 1, 2], [3, 1, 2]]


def test_hull_collapses_each_leaf_to_two_triangles_with_exact_uv():
    m = _leaf_mesh()
    cards = c.card_hulls(m, TEX)
    assert cards['nc'] == 40 and cards['uv_fit_max_residual'] < 1e-5
    attrs, idx, s = c.leaf_level(m, cards, np.arange(40), n_keep=40)
    assert len(idx) // 3 == 80 and s == 1.0
    assert np.allclose(cards['weight'], 6, rtol=1e-4)


def test_nested_subsets_preserve_visible_area():
    m = _leaf_mesh()
    cards = c.card_hulls(m, TEX)
    order = np.argsort(-cards['weight'])
    prev = None
    for k in (40, 20, 10, 5):
        attrs, idx, s = c.leaf_level(m, cards, order, n_keep=k)
        a = attrs['POSITION'].reshape(k, 4, 3)
        area = np.linalg.norm(np.cross(a[:, 1] - a[:, 0], a[:, 3] - a[:, 0]), axis=1).sum()
        assert abs(area - cards['weight'].sum()) / cards['weight'].sum() < 1e-4
        assert prev is None or len(idx) < prev
        prev = len(idx)


def test_leaf_card_winding_agrees_with_authored_normals():
    for sign in (-1, 1):
        m = _leaf_mesh()
        m['attrs']['NORMAL'] *= sign
        cards = c.card_hulls(m, TEX)
        for keep in (40, 10):
            attrs, idx, _ = c.leaf_level(m, cards, np.arange(40), n_keep=keep)
            tri = idx.reshape(-1, 3)
            pos = attrs['POSITION'][tri]
            face = np.cross(pos[:, 1] - pos[:, 0], pos[:, 2] - pos[:, 0])
            assert np.all(np.sum(face * attrs['NORMAL'][tri[:, 0]], axis=1) > 0)


def test_bark_chain_is_monotonic_and_respects_cap():
    n = 40
    g = np.mgrid[0:n, 0:n].reshape(2, -1).T.astype(np.float32)
    pos = np.c_[g, np.sin(g[:, 0] / 6) * 3].astype(np.float32)
    idx = []
    for y in range(n - 1):
        for x in range(n - 1):
            a = y * n + x
            idx += [a, a + 1, a + n, a + 1, a + n + 1, a + n]
    attrs = {'POSITION': pos, 'NORMAL': np.tile([0, 0, 1.], (len(pos), 1)).astype(np.float32), 'TEXCOORD_0': g / n}
    idx = np.array(idx, np.uint32)
    counts = [len(idx)]
    for tgt, err in ((600, .02), (150, .05), (30, .1)):
        idx, _ = c.simplify_bark(attrs, idx, tgt, err * n)
        counts.append(len(idx))
    assert counts == sorted(counts, reverse=True) and len(set(counts)) == 4 and counts[-1] >= 6


def test_coverage_error_zero_for_identical_and_positive_for_thinned():
    m = _leaf_mesh()
    model = dict(doc={}, meshes=[m], tex={0: TEX})
    assert c.coverage_error(model, model, res=64, cache={})['mean'] == 0.
    cards = c.card_hulls(m, TEX)
    attrs, idx, _ = c.leaf_level(m, cards, np.arange(40), n_keep=4)
    thin = dict(doc={}, meshes=[dict(m, attrs=attrs, idx=idx)], tex={0: TEX})
    assert c.coverage_error(model, thin, res=64, cache={})['mean'] > 0


def test_visibility_pruning_removes_occluded_cards_without_rescaling():
    m = _leaf_mesh(n=1)
    cards = c.card_hulls(m, TEX)
    attrs, idx, _ = c.leaf_level(m, cards, np.arange(1), n_keep=1)
    # Three coincident cards in one shape: only a depth winner is needed.
    repeated = {k: np.tile(v, (3, 1)) for k, v in attrs.items()}
    mesh = dict(m, attrs=repeated, idx=np.concatenate([idx + 4 * k for k in range(3)]))
    model = dict(doc={}, meshes=[mesh], tex={0: TEX})
    pruned = c.prune_unseen_cards(model, res=64)
    assert c.tris(pruned['meshes']) == 2
    assert np.array_equal(pruned['meshes'][0]['attrs']['POSITION'], attrs['POSITION'])
    assert c.coverage_error(model, pruned, res=64, cache={})['mean'] == 0


def test_coarse_crown_cannot_get_fuller_than_nearer_cards():
    m = _leaf_mesh(n=8)
    cards = c.card_hulls(m, TEX)
    attrs, idx, _ = c.leaf_level(m, cards, np.arange(8), n_keep=8)
    nearer = dict(doc={}, meshes=[dict(m, attrs=attrs, idx=idx)], tex={0: TEX})
    coarse = c.copy.deepcopy(nearer)
    p = coarse['meshes'][0]['attrs']['POSITION'].reshape(-1, 4, 3)
    center = p.mean(1, keepdims=True)
    p[:] = center + 1.5 * (p - center)
    assert c.cap_crown_coverage(coarse, nearer, res=64) < 1
    assert c.tris(coarse['meshes']) == c.tris(nearer['meshes'])
    assert np.array_equal(coarse['meshes'][0]['attrs']['TEXCOORD_0'], attrs['TEXCOORD_0'])
    center, half = c.window_of(nearer)
    for az, el in c.VIEWS:
        win = c.view_window(center, half, az, el)
        assert c.rasterize(coarse, az, el, win, 64).sum() <= c.rasterize(nearer, az, el, win, 64).sum()


def test_recook_lod0_caps_tris_and_chains_lod1(tmp_path, monkeypatch):
    m = _leaf_mesh(n=40)
    cards = c.card_hulls(m, TEX)
    model = dict(doc={}, meshes=[m], tex={0: TEX})
    # budget arithmetic of recook_lod0 on a leaf-only tree: bark share is unused, 2 tris per kept card
    cap = 60
    budget = (cap - int(cap * c.RECOOK_BARK_SHARE)) // 2
    n0 = max(1, int(cards['nc'] * min(1., budget / cards['nc'])))
    n1 = max(1, int(n0 * c.RECOOK_LOD1_SHARE))
    a0, i0, s0 = c.leaf_level(m, cards, np.arange(40), n_keep=n0)
    a1, i1, s1 = c.leaf_level(m, cards, np.arange(40), n_keep=n1)
    assert len(i0) // 3 <= cap and len(i1) < len(i0) and s1 >= s0 >= 1.
    assert c.RECOOK_GATE_COVERAGE[0] <= c.RECOOK_GATE_COVERAGE[1]


def test_mid_budget_splits_a_quarter_of_the_source_into_bark_and_cards():
    bark, cards = c.mid_budget(1_000_000)
    assert bark + 2 * cards <= 250_000 and bark == 100_000 and cards == 75_000
    assert c.mid_budget(0) == (0, 0)


def test_mid_level_keeps_leaf_area_with_fewer_cards():
    m = _leaf_mesh(n=40)
    cards = c.card_hulls(m, TEX)
    _, idx, s = c.leaf_level(m, cards, np.arange(40), n_keep=10)
    assert len(idx) // 3 == 20 and s > 1.
    assert c.MID_GATE_COVERAGE <= c.RECOOK_GATE_COVERAGE[0]


# --------------------------------------------------------------------------- tet canopy proxy (TT-2)
def _box_density(n=3, rho=0.5, cell=1.0):
    dens = np.zeros((n + 2, n + 2, n + 2))
    dens[1:n + 1, 1:n + 1, 1:n + 1] = rho
    return c.grid_tet_mesh(dens, np.zeros(3), cell)


def test_tetproxy_round_trips_through_the_binary_format(tmp_path):
    p = _box_density()
    f = tmp_path / 'x.tetproxy.bin'
    c.write_tetproxy(f, p)
    q = c.read_tetproxy(f)
    for k in ('verts', 'tets', 'adj', 'sigma', 'hull', 'hull_tet'):
        assert np.array_equal(p[k], q[k]), k
    assert q['cell'] == p['cell'] and q['gain'] == p['gain']


def test_tetproxy_adjacency_is_closed_and_hull_is_the_boundary():
    p = _box_density(4)
    tets, adj = p['tets'], p['adj']
    seen = {}
    for t in range(len(tets)):
        for f in range(4):
            tri = tuple(sorted(np.delete(tets[t], f)))
            n = adj[t, f]
            if n < 0:
                assert tri in {tuple(sorted(h)) for h in p['hull']}
                continue
            assert adj[n, np.nonzero([tuple(sorted(np.delete(tets[n], g))) == tri for g in range(4)])[0][0]] == t
            seen[tri] = seen.get(tri, 0) + 1
    assert all(v == 2 for v in seen.values())
    # a 4x4x4 block of cubes has 6*16 boundary squares = 192 triangles
    assert len(p['hull']) == 192 and (adj < 0).sum() == 192
    vol = np.abs(np.linalg.det(p['verts'][tets[:, 1:]] - p['verts'][tets[:, :1]])) / 6
    assert np.isclose(vol.sum(), 64.0)


def test_tetproxy_sigma_is_positive_and_scales_with_gain():
    p = _box_density(2, rho=0.25)
    assert (p['sigma'] > 0).all() and np.allclose(p['sigma'], 0.25)


def test_tetproxy_transmittance_matches_analytic_beer_lambert():
    p = _box_density(3, rho=0.5)          # 3x3x3 box of density 0.5 at [1,4]^3
    o = np.array([[2.5, 2.5, -5.], [1.2, 3.7, -5.], [0.3, 0.3, -5.]])
    d = np.array([0., 0., 1.])
    tau = c.proxy_optical_depth(p, o, d)
    assert np.allclose(tau, [0.5 * 3, 0.5 * 3, 0.])
    d2 = np.array([1., 1., 2.]); d2 /= np.linalg.norm(d2)
    o2 = np.array([[1.9, 2.1, 0.]])
    lo, hi = (1 - o2[0]) / d2, (4 - o2[0]) / d2
    chord = max(0., min(np.maximum(lo, hi)) - max(np.minimum(lo, hi)))
    assert np.isclose(c.proxy_optical_depth(p, o2, d2)[0], 0.5 * chord)
    assert np.allclose(np.exp(-tau), [np.exp(-1.5), np.exp(-1.5), 1.])


def test_tetproxy_adjacency_walk_equals_the_exact_chord_sum():
    p = _box_density(3)
    rng = np.random.default_rng(5)
    for _ in range(40):
        d = rng.normal(size=3); d /= np.linalg.norm(d)
        o = np.array([2.5, 2.5, 2.5]) - d * 10 + rng.uniform(-3, 3, 3)
        assert np.isclose(c.walk_optical_depth(p, o, d), c.proxy_optical_depth(p, o[None], d)[0], atol=1e-9)


def test_voxelize_conserves_alpha_weighted_card_area():
    m = _leaf_mesh(12)
    lo = m['attrs']['POSITION'].min(0)
    # reduce to hull cards (2 tris each) like the LOD2 files
    cards = c.card_hulls(m, TEX)
    attrs, idx, _ = c.leaf_level(m, cards, np.arange(12), n_keep=12)
    lm = dict(m, attrs=attrs, idx=idx)
    org, cell, dims = c.bounds_grid(attrs['POSITION'], 5)
    area = c.voxelize_leaf_area([lm], {0: TEX}, org, cell, dims)
    assert np.isclose(area.sum(), cards['weight'].sum(), rtol=1e-3)
    half = TEX.copy(); half[:, :4, 3] = 0
    area2 = c.voxelize_leaf_area([lm], {0: half}, org, cell, dims)
    assert np.isclose(area2.sum(), cards['weight'].sum() / 2, rtol=2e-2)


# --------------------------------------------------------------------------- tet canopy proxy, per-tet sigma fit (TT-2b)
def _random_sun_rays(p, n, seed):
    rng = np.random.default_rng(seed)
    lo, hi = p['verts'].min(0), p['verts'].max(0)
    out = []
    for _ in range(n):
        d = rng.normal(size=3)
        d /= np.linalg.norm(d)
        o = (lo + hi) / 2 - d * 20 + rng.uniform(-1, 1, 3) * (hi - lo) / 2
        out.append((o, d))
    return out


def test_chord_matrix_times_sigma_is_the_optical_depth():
    p = _box_density(3, rho=0.5)
    p['sigma'] = np.random.default_rng(2).uniform(.1, 1., len(p['tets'])).astype(np.float32)
    for o, d in _random_sun_rays(p, 6, 3):
        L = c.chord_matrix(p, o[None], d)
        assert np.isclose(L @ p['sigma'].astype(np.float64), c.proxy_optical_depth(p, o[None], d)[0])


def test_fit_sigma_recovers_a_known_per_tet_density_on_held_out_rays():
    truth = _box_density(3, rho=0.4)
    truth['sigma'] = np.random.default_rng(4).uniform(.05, .8, len(truth['tets'])).astype(np.float32)

    def sample(seed):
        rs = _random_sun_rays(truth, 150, seed)
        L = c.sp.vstack([c.chord_matrix(truth, o[None], d) for o, d in rs]).tocsr()
        return L, np.exp(-(L @ truth['sigma'].astype(np.float64)))
    L, T = sample(10)
    start = _box_density(3, rho=0.4)
    fit = c.fit_sigma(start, L, T)
    assert (fit['sigma'] > 0).all() and fit['sigma'].dtype == np.float32
    Le, Te = sample(11)
    hit = np.asarray(Le.sum(1)).ravel() > 0
    err = np.abs(np.exp(-(Le @ fit['sigma'].astype(np.float64))) - Te)[hit]
    prior = np.abs(np.exp(-(Le @ start['sigma'].astype(np.float64))) - Te)[hit]
    assert err.max() < .05 and err.mean() < prior.mean() / 4
    assert np.array_equal(fit['dens'], start['dens'])          # the voxel density prior stays in the file


def test_drop_degenerate_removes_only_zero_area_triangles():
    pos = np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0], [2, 0, 0], [1, 0, 0]], np.float32)
    idx = np.array([0, 1, 2, 0, 1, 3, 0, 0, 1, 1, 4, 1, 1, 2, 0], np.uint32)
    assert c.drop_degenerate({'POSITION': pos}, idx).tolist() == [0, 1, 2, 1, 2, 0]


def test_exact_dedupe_keeps_back_to_back_faces_and_drops_true_duplicates():
    pos = np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0]], np.float32)
    nrm = np.array([[0, 0, 1]] * 3, np.float32)
    uv = np.array([[0, 0], [1, 0], [0, 1]], np.float32)
    attrs = dict(POSITION=pos, NORMAL=nrm, TEXCOORD_0=uv)
    # 0 1 2 and its rotation 1 2 0 are the same face; 0 2 1 is the back face
    idx = np.array([0, 1, 2, 1, 2, 0, 0, 2, 1], np.uint32)
    assert c.dedupe_exact_tris(attrs, idx).reshape(-1, 3).tolist() == [[0, 1, 2], [0, 2, 1]]
    # same positions and winding but a different normal is a different surface
    attrs2 = dict(attrs, NORMAL=np.vstack([nrm, -nrm]))
    pos2 = np.vstack([pos, pos])
    a2 = dict(POSITION=pos2, NORMAL=attrs2['NORMAL'], TEXCOORD_0=np.vstack([uv, uv]))
    idx2 = np.array([0, 1, 2, 3, 4, 5], np.uint32)
    assert len(c.dedupe_exact_tris(a2, idx2)) == 6
