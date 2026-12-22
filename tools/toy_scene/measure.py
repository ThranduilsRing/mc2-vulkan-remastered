#!/usr/bin/env python3
"""measure.py -- per-pass GPU milliseconds for the toy scene (and, for the equivalence check, for the real game), as JSON.

    py -3 tools/toy_scene/measure.py --gpu xtx --res 1920x1080 --poses inland_low,pulled,close,obl12
    py -3 tools/toy_scene/measure.py --toggle hex_off --toggle opt:GroundAo=false     # one run per toggle set, plus the baseline
    py -3 tools/toy_scene/measure.py --ab base hex_off --repeat 3                     # A B A B A B back to back, delta with noise bounds
    py -3 tools/toy_scene/measure.py --target game --install D:/mc2-installs/pc-lane-03 --mission mc2_01 --poses inland_low
    py -3 tools/toy_scene/measure.py --target game --install <install> --poses jl25,jl12,jpull --res 4096x2160 --tree-census --repeat 3   # tree ms per pass
    py -3 tools/toy_scene/measure.py --watch                                          # keep one toy open, print a number after every shader save

WHAT: runs the toy (or the game, off-screen, through scripts/run_smoke.py) at fixed poses and reads the engine's own `[VK_GPU_PASSES v1]`
timestamp-query lines (one window mean per 120 frames). A sample is one window; the reported number is the MEDIAN over the windows after the
warm-up windows, with the spread (min / max / MAD) next to it. Poses pilot_chase / pilot_cockpit (game only) drive the pilot camera. Groups: terrain, water, props, shadow, post, mech, total (the GPU span).
HOW LONG A GAME RUN PLAYS: only as long as the number needs. The first run at a pose plays --duration (30 s) and shows when each window arrives; later
runs there play until the 14th (2 x --windows) should have arrived, plus 15 %, at least 10 s. The 30 s run counts the same first 14 windows, so both arms
of an A/B cover the same stretch. A short run with fewer than --windows (7) windows is thrown away and played again at --duration. What a pose needs is
kept in <scratch>/measure/run-length.json for 12 h, so drivers that call this script once per run save too. --fixed-length: --duration for every run.
WHY: the toy scene stands in for GPU COST only (docs/toy-scene-perf.md); this is the one command that turns a toy run into numbers and compares
shader variants without rebuilding the engine.

TOGGLES (--toggle NAME, repeatable, a set = one variant): a name from SHADER_TOGGLES (a text patch of the shipped Slang, baked with the build's own
slang_compile.py (slangc + spirv-opt flags) into a private copy of the SPIR-V directory, selected through MC2_VULKAN_SPV_DIR: the shipped
shaders are never touched), `opt:Key=Value` (an options.cfg key, through MC2_OPTIONS_OVERRIDE), or `ENV:NAME=VALUE` (an engine gate).
`--patch FILE:OLD=>NEW` (repeatable) is an ad-hoc source patch for an experiment.

Background only: nothing here shows a window (toy: --headless; game: run_smoke off-screen) and a game run first requires whose_mc2.py == 0.
"""
import argparse
import hashlib
import json
import math
import os
import re
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
try:
    import console_child  # noqa: E402  (one conhost per child otherwise)
except Exception:  # pragma: no cover - the box has no console_child
    class console_child:  # noqa: N801  (stand-in: plain spawn off Windows)
        @staticmethod
        def child_kwargs(**_):
            return {}
from smoke_lib.paths import SCRATCH_ROOT  # noqa: E402

sys.path.insert(0, str(ROOT / "tools" / "shader_offline_build"))
import shader_common  # noqa: E402
import slang_compile  # noqa: E402

TAG = "[VK_GPU_PASSES v1] frame="
WINDOW_FRAMES = 120   # vk_gpu_profile.cpp kLogEvery
SDK = Path(os.environ.get("VULKAN_SDK", "C:/VulkanSDK/1.4.350.0")) / "Bin"

# --- poses: one definition for the toy and the game -------------------------------------------------------------------------------------
# look-at world x,y (mission units), yaw/rot degrees, elevation (proj) degrees, distance (alt). The game parks its camera there
# (MC2_CAMERA_PARK x,y,rot,proj,alt); the toy centres its patch on the same mission vertex and orbits at the same yaw/elevation/distance.
# NOT a top-down game: every set has a 10-15 degree elevation pose.
POSES = {
    "inland_low": dict(x=-1280.0, y=2816.0, yaw=35.0, elev=12.0, dist=420.0, note="inland, low oblique 12 deg (toy_inland.json inland_low)"),
    "inland_obl15": dict(x=-1280.0, y=2816.0, yaw=35.0, elev=15.0, dist=700.0, note="inland, 15 deg"),
    "inland_mid": dict(x=-1280.0, y=2816.0, yaw=35.0, elev=40.0, dist=700.0, note="inland, 40 deg"),
    "pulled": dict(x=-1280.0, y=2816.0, yaw=35.0, elev=30.0, dist=1800.0, note="inland, pulled back 30 deg"),
    "close": dict(x=-1280.0, y=2816.0, yaw=35.0, elev=25.0, dist=220.0, note="inland, close 25 deg"),
    "forest_25": dict(x=-700.0, y=3400.0, yaw=35.0, elev=25.0, dist=1300.0, note="NE forest, 25 deg, 1300 wu (densest 25 deg pose of a 22-pose scan: ~1030 tree instances in view; 1500 not reached anywhere)"),
    "obl12": dict(x=-1280.0, y=2816.0, yaw=215.0, elev=12.0, dist=900.0, note="inland, 12 deg, looking the other way"),
    "shore_low": dict(x=2816.0, y=2176.0, yaw=35.0, elev=12.0, dist=420.0, note="mission shoreline (vertex 72,33), low oblique"),
    "shore_obl15": dict(x=2816.0, y=2176.0, yaw=35.0, elev=15.0, dist=700.0, note="shoreline spot, 15 deg"),
}
# Pilot-height poses (game target only): MC2_PILOT_MODE=1 and a scripted possess (F8); the camera is the pilot rig's (docs/VEGETATION-MODULE.md 6.6:
# cockpit eye 6.5 m, chase 12 m up / 30 m back), standing at the possessed mech's mission start (a teleport to the inland_low spot did not move the view; no trees are in view there). The park string only arms the run.
PILOT_SCRIPTS = {
    "pilot_chase": "\n".join(["wait 30", "keydown F8", "wait 2", "keyup F8", "wait 600", ""]),
    "pilot_cockpit": "\n".join(["wait 30", "keydown F8", "wait 2", "keyup F8", "wait 20", "keydown F7", "wait 2", "keyup F7", "wait 600", ""]),
}
for _name, _note in (("pilot_chase", "pilot mode, chase eye 12 m up / 30 m back"), ("pilot_cockpit", "pilot mode, cockpit eye 6.5 m")):
    POSES[_name] = dict(x=-1280.0, y=2816.0, yaw=35.0, elev=12.0, dist=420.0, pilot=_name, note=_note)
# Jacaranda-cluster poses (game only, brief 887 / 842): the densest jacaranda cluster (-106.667, 2581.333) at LOD0 range (60 wu, [TREE_LOD_GROUP v1] inst=5 at LOD0) and pulled.
JL_X, JL_Y = -106.667, 2581.333
for _name, _el, _dist, _note in (("jl25", 25.0, 60.0, "jacaranda cluster, 25 deg at 60 wu (LOD0)"), ("jl12", 12.0, 60.0, "jacaranda cluster, 12 deg at 60 wu (LOD0)"),
                                 ("jpull", 30.0, 700.0, "jacaranda cluster, pulled back 30 deg at 700 wu")):
    POSES[_name] = dict(x=JL_X, y=JL_Y, yaw=35.0, elev=_el, dist=_dist, game_only=True, note=_note)
DEFAULT_POSES = "inland_low,pulled,close,obl12"
MAP_HALF_VERTS = 50   # mission vertex = MAP_HALF_VERTS + x / 128 (verified against toy_inland.json); the toy's --center takes the vertex
STEP = 128.0

# --- toggles -----------------------------------------------------------------------------------------------------------------------------
# (file relative to shaders/vulkan, regex, replacement).  Applied to a private copy of the Slang sources; every toggle is a deletion of one cost, nothing else.
# The terrain island loads terrain_tier1_baked / _live (+ _rt) (vulkan_terrain_island_island.cpp), which all include terrain_tier1_baked.frag.slang.
# A pattern that matches other than exactly once is a hard error naming the toggle (check_toggle_sources); never a silent no-op.
_HEX = r"(float4 hexTileGrad\(Sampler2DArray<float4> tex, float layer, float2 uv, float2 dx, float2 dy, float rotStrength, bool isNormal, float4 mean, float lowLod\) \{)"
_BAKED = "terrain_tier1_baked.frag.slang"
SHADER_TOGGLES = {
    "detail_off": [(_BAKED, r"#define TS_detailEnabled \(kSp_detailEnabled < 0 \? uT\.detailEnabled : kSp_detailEnabled\)", "#define TS_detailEnabled 0")],
    "hex_off": [("terrain/terrain_hex_tiling.slang", _HEX, r"\1\n    if (true) return tex.SampleGrad(float3(uv, layer), dx, dy);")],
    "pom_off": [(_BAKED, r"#define TERRAIN_CUT_POM \(\(\(kPlanarReflection != 0 \|\| kLowTerrain != 0\) && kReflectCutPom != 0\) \|\| kLadderCutPom != 0\)", "#define TERRAIN_CUT_POM true")],
    "albedo_only": [(_BAKED, r"#define TS_lightingEnabled \(kSp_lightingEnabled < 0 \? uT\.lightingEnabled : kSp_lightingEnabled\)", "#define TS_lightingEnabled 0")],
    "shadows_off": [(_BAKED, r"#define TS_enableShadows \(kSp_enableShadows < 0 \? uT\.enableShadows : kSp_enableShadows\)", "#define TS_enableShadows 0"),
                    ("terrain/ground_shadow.slang", r"(float terrainDynamicShadow\(float3 worldPos,float3 N\) \{)", r"\1\n    if (true) return 1.0;")],
}
# Engine-gate toggles with directory-safe names (a --toggle name never carries a colon or an equals sign). MC2_TREE_HIDE is a diagnostic: the
# matching tree species is drawn nowhere, so the delta against base is that species' cost.
ENV_TOGGLES = {
    "hide_jacaranda": "MC2_TREE_HIDE=jacaranda",
    "hide_island_tree_01": "MC2_TREE_HIDE=island_tree_01",
    "hide_island_tree_03": "MC2_TREE_HIDE=island_tree_03",
    "hide_tree_small_02": "MC2_TREE_HIDE=tree_small_02",
    # MC2_TREE_SUN_RAY looks (value = mode + 10 * near radius in wu): B one hard ray, C movers only, 25 / 60 = the full ring kept near the camera.
    "sunray_a": "MC2_TREE_SUN_RAY=0",
    "sunray_b": "MC2_TREE_SUN_RAY=1",
    "sunray_c": "MC2_TREE_SUN_RAY=2",
    "sunray_b25": "MC2_TREE_SUN_RAY=251",
    "sunray_c25": "MC2_TREE_SUN_RAY=252",
    "sunray_c60": "MC2_TREE_SUN_RAY=602",
}
# Option toggles: the player options the game reads (render_options.h), so the toy and the game take the same switch.
OPTION_TOGGLES = {
    "rt_sun_off": "RtSunShadows=false",          # terrain loses the ray-query sun visibility (the non-RT fragment variant is selected)
    "trees_on": "UpdatedTrees=true",             # remastered trees (install default is false)
    "rt_tree_off": "RtTreeShadows=false",
    "ground_ao_off": "GroundAo=false",
    "aniso0": "TexAnisoTerrain=0",
    "water_refl_off": "WaterReflections=0",
    "water_detail_off": "WaterDetail=0",
    "post_off": "PostCAS=false,SpatialAA=0",
}
# Shader variants the terrain island loads (vulkan_terrain_island_island.cpp): output name -> (Slang source, defines). The _rt / _live files
# include terrain_tier1_baked.frag.slang, so one patched copy of it covers all four.
TERRAIN_VARIANTS = {
    "terrain_tier1_baked.frag.spv": ("terrain_tier1_baked.frag.slang", []),
    "terrain_tier1_baked_rt.frag.spv": ("terrain_tier1_baked_rt.frag.slang", []),
    "terrain_tier1_live.frag.spv": ("terrain_tier1_live.frag.slang", []),
    "terrain_tier1_live_rt.frag.spv": ("terrain_tier1_live_rt.frag.slang", []),
}

# the headline per-pass numbers: the scope that IS the pass (a group sums nested scopes twice, so the headline is one scope)
HEADLINE = {"terrain": "VKIsl.Terrain.Patches", "water": "VKIsl.Water", "props": "VKIsl.Props", "mech": "VKIsl.Mech"}


def parse_log(text, skip_windows, min_frame=0):
    """{scope: [window mean ms]} plus span list; windows with dropped/overflow timestamps and the first skip_windows are ignored."""
    scopes, windows = {}, 0
    for line in text.splitlines():
        if TAG not in line:
            continue
        head, sep, tail = line.partition("|")
        f = dict(re.findall(r"(\w+)=([\d.]+)", head))
        if not sep or "n" not in f or "span_ms" not in f:
            continue
        windows += 1
        if windows <= skip_windows or int(f.get("frame", 0)) < min_frame or int(f.get("dropped", 0)) or int(f.get("overflow", 0)):
            continue
        scopes.setdefault("Frame.span", []).append(float(f["span_ms"]))
        for name, val in re.findall(r"(\S+?)=([\d.]+)\(x[\d.]+\)", tail):
            scopes.setdefault(name, []).append(float(val))
    return scopes


# --- how long a game run plays -----------------------------------------------------------------------------------------------------------
AIM = 2             # a run is planned for AIM x --windows windows and reports the first that many
MARGIN = 1.15
SHORTEST_S = 10     # the engine holds the exit until 10 s of sim anyway (gos_smoke.cpp kMinSimSeconds)
REMEMBER_S = 12 * 3600
LENGTHS = "run-length.json"
SUN_BAKED = "[RT_TERRAIN_SUN v1] bake_complete"


def settled_windows(text, skip_windows, min_frame):
    """[(seconds after mission_ready it was there, log line)] of the windows that count: parse_log's rules, full windows only (the last one is cut off by
    the exit), and none from before the first terrain sun bake ended. Until then (about 430 frames) the terrain pass traces every pixel: 18 ms, not 1."""
    out, seen, clock, baked, cut = [], 0, 0.0, False, False
    for line in text.splitlines():
        if "[TIMING v1] event=mission_ready" in line:
            clock = 0.0
        elif line.startswith("[HEARTBEAT]"):
            clock += int((re.search(r"elapsed_ms=(\d+)", line) or [0, 0])[1]) / 1000
        elif SUN_BAKED in line and not baked:
            out, baked, cut = [], True, True      # the window that is being filled now is part bake: cut
        elif TAG in line:
            seen += 1
            n = re.search(r" n=(\d+)", line)
            if seen > skip_windows and not cut and n and int(n[1]) >= WINDOW_FRAMES and parse_log(line, 0, min_frame):
                out.append((clock + 1, line))     # a heartbeat a second: the window arrived before the next one
            cut = False
    return out


def seconds_needed(arrivals, played, full, aim):
    """Seconds the next run at this pose should play, from when this run's windows arrived."""
    if not arrivals:
        return full
    need = arrivals[aim - 1] * MARGIN if len(arrivals) >= aim else played * MARGIN * aim / len(arrivals)
    return min(full, max(SHORTEST_S, math.ceil(need)))


def _lengths(path):
    try:
        doc = json.loads(Path(path).read_text(encoding="utf-8"))
        return {k: [(float(t), int(s)) for t, s in v if 0 <= time.time() - t < REMEMBER_S] for k, v in doc.items()}
    except (OSError, ValueError, TypeError, AttributeError):
        return {}                                 # none yet, or damaged: the next run plays the full length


def planned_length(path, key, full):
    """What the last four runs with this key needed at most (they may be the two arms of an A/B); None = not known, play the full length."""
    needs = [s for _, s in _lengths(path).get(key, [])]
    return min(full, max(needs)) if needs else None


def remember_length(path, key, need):
    doc = _lengths(path)
    doc[key] = (doc.get(key, []) + [(int(time.time()), need)])[-4:]
    tmp = Path(path).with_suffix(f".{os.getpid()}.tmp")
    try:
        tmp.write_text(json.dumps(doc), encoding="utf-8")
        os.replace(tmp, path)
    except OSError as ex:                         # another measure.py has it open: that run's length is not remembered, nothing else
        tmp.unlink(missing_ok=True)
        print(f"[measure] run length not remembered: {ex}", file=sys.stderr, flush=True)


def parse_tree_groups(text, min_frame=0):
    """[TREE_LOD_GROUP v1] lines after min_frame -> {base: (instances per LOD, triangles per LOD)} of the LAST frame logged (the parked camera is still)."""
    last = {}
    for m in re.finditer(r"\[TREE_LOD_GROUP v1\] frame=(\d+) base=(\d+) inst=((?:\d+ ){4}\d+) tris=((?:\d+ ){4}\d+)", text):
        if int(m[1]) >= min_frame:
            last[m[2]] = (int(m[1]), [int(v) for v in m[3].split()], [int(v) for v in m[4].split()])
    return last


# per-pass tree scopes the census reports: the engine's own scopes, each one's tree cost = (base) - (MC2_TREE_HIDE=jacaranda)
CENSUS_SCOPES = ("VKIsl.Props", "VKIsl.Props.Opaque", "VKIsl.Props.Core", "VKIsl.Props.Core.Depth", "VKIsl.Props.Late", "VKIsl.Props.Fringe", "VKIsl.Shadow.Bake",
                 "VKIsl.Shadow.BakeDirty", "VKIsl.Shadow.Dyn", "VKIsl.Terrain.Patches", "Frame.span")


def census_row(base_runs, hide_runs):
    """Tree ms per scope over paired runs: median of (base median - hidden median) per run pair, with the run-to-run spread as a percentage of the median."""
    rows = {}
    for sc in CENSUS_SCOPES:
        pairs = []
        for b, h in zip(base_runs, hide_runs):
            bs, hs = b["scopes"].get(sc), h["scopes"].get(sc)
            if bs and hs:
                pairs.append(bs["median"] - hs["median"])
        if pairs:
            med = statistics.median(pairs)
            rows[sc] = {"tree_ms": round(med, 4), "runs": [round(v, 4) for v in pairs],
                        "spread_pct": round(100 * (max(pairs) - min(pairs)) / abs(med), 2) if med else None}
    return rows


def px_height(height_wu, dist_wu, vfov_deg, res_h):
    """On-screen height (px) of an object height_wu tall at dist_wu from the camera (pinhole, vertical fov): the P of the 886 census table."""
    return height_wu / dist_wu * res_h / (2 * math.tan(math.radians(vfov_deg) / 2))


def dist_for_px(height_wu, px, vfov_deg, res_h):
    """World distance at which an object height_wu tall is px tall on screen (inverse of px_height)."""
    return height_wu * res_h / (2 * px * math.tan(math.radians(vfov_deg) / 2))


def stats(vals):
    if not vals:
        return None
    med = statistics.median(vals)
    return {"median": round(med, 4), "min": round(min(vals), 4), "max": round(max(vals), 4),
            "mad": round(statistics.median([abs(v - med) for v in vals]), 4), "n": len(vals)}


def summarize(scopes):
    out = {"scopes": {k: stats(v) for k, v in sorted(scopes.items())}}
    groups = {}
    for gname, head in HEADLINE.items():
        if head in scopes:
            groups[gname] = stats(scopes[head])
    shadow = [k for k in scopes if k.startswith("VKIsl.Shadow") or k in ("VKIsl.Post.Shadow", "VKIsl.Post.ShadowResolve")]
    post = [k for k in scopes if k.startswith("VKIsl.Post.") and k not in shadow or k.startswith("VKIsl.AA.") or k == "VKIsl.Present.Composite"]
    for gname, names in (("shadow", shadow), ("post", post)):
        n = min((len(scopes[k]) for k in names), default=0)
        if n:
            groups[gname] = stats([sum(scopes[k][i] for k in names) for i in range(n)])
    if "Frame.span" in scopes:
        groups["total"] = stats(scopes["Frame.span"])
    out["groups"] = groups
    return out


def check_toggle_sources(root=ROOT):
    """Every SHADER_TOGGLES pattern must match exactly once in the current sources; returns [(toggle, file, count)] of the ones that do not."""
    bad = []
    for name, patches in SHADER_TOGGLES.items():
        for f, pat, _ in patches:
            n = len(re.findall(pat, (Path(root) / "shaders" / "vulkan" / f).read_text(encoding="utf-8")))
            if n != 1:
                bad.append((name, f, n))
    return bad


# --- variants --------------------------------------------------------------------------------------------------------------------------
def _tree_digest(h, root, skip=()):
    for f in sorted(p for p in Path(root).rglob("*") if p.is_file() and not p.name.endswith(skip)):
        h.update(f.relative_to(root).as_posix().encode() + b"\0" + hashlib.sha1(f.read_bytes()).digest())


def _variant_key(shader_patches, base_spv, tools):
    """Cache key over every compilation input: the patches, the Slang sources, the base SPIR-V contents, the variant table and the compiler tools
    (path, size, mtime). A path alone is not an identity: the shaders get rebuilt at the same path."""
    h = hashlib.sha1(repr((shader_patches, sorted(TERRAIN_VARIANTS.items()), [str(t) for t in tools])).encode())
    for t in tools:
        try:
            st = Path(str(t)).stat()
            h.update(f"{st.st_size}:{st.st_mtime_ns}".encode())
        except OSError:
            pass
    _tree_digest(h, ROOT / "shaders" / "vulkan", (".spv",))
    _tree_digest(h, ROOT / "shaders" / "include")
    _tree_digest(h, base_spv)
    return h.hexdigest()[:16]


def variant_dir(base_spv,toggles, extra_patches, scratch):
    """SPIR-V directory for a toggle set: a private copy of base_spv with the patched terrain fragment variants recompiled. Returns (dir, env, options)."""
    shader_patches, options, env = [], [], {}
    for t in toggles:
        if t in ("base", "baseline", ""):
            continue
        if t in SHADER_TOGGLES:
            shader_patches += [(t, *p) for p in SHADER_TOGGLES[t]]
        elif t in OPTION_TOGGLES:
            options.append(OPTION_TOGGLES[t])
        elif t in ENV_TOGGLES:
            k, _, v = ENV_TOGGLES[t].partition("=")
            env[k] = v
        elif t.startswith("opt:"):
            options.append(t[4:])
        elif t.startswith("ENV:"):
            k, _, v = t[4:].partition("=")
            env[k] = v
        else:
            raise SystemExit(f"unknown toggle {t!r}; shader: {sorted(SHADER_TOGGLES)}, option: {sorted(OPTION_TOGGLES)}, env: {sorted(ENV_TOGGLES)}, or opt:Key=Value / ENV:NAME=VALUE")
    for spec in extra_patches:
        f, _, rest = spec.partition(":")
        old, _, new = rest.partition("=>")
        shader_patches.append(("--patch", f, re.escape(old), new.replace("\\", "\\\\")))
    if not shader_patches:
        return None, env, options
    slangc = slang_compile.find_slangc()
    spirv_cross = shader_common.find_tool("spirv-cross")
    spirv_opt = str(SDK / "spirv-opt")
    key = _variant_key(shader_patches, base_spv, (slangc, spirv_cross, spirv_opt))
    out = Path(scratch) / "variants" / key
    if (out / ".done").exists():
        return out / "spv", env, options
    shutil.rmtree(out, ignore_errors=True)
    src = out / "shaders"
    shutil.copytree(ROOT / "shaders" / "vulkan", src / "vulkan", ignore=shutil.ignore_patterns("*.spv", "*.tune.spv"))
    shutil.copytree(ROOT / "shaders" / "include", src / "include")
    shutil.copytree(Path(base_spv), out / "spv")
    for tname, f, pat, rep in shader_patches:
        p = src / "vulkan" / f
        text = p.read_text(encoding="utf-8")
        new, n = re.subn(pat, rep, text)
        if n != 1:
            raise SystemExit(f"toggle {tname!r}: pattern matched {n} times (need exactly 1) in {f}: {pat}")
        p.write_text(new, encoding="utf-8", newline="")
    for spv, (srcname, defs) in TERRAIN_VARIANTS.items():
        # the build's own Slang bake (slang_compile.py: slangc flags, reflection/ABI validation, spirv-opt) on the private copy
        ok, diag = slang_compile.bake(src / "vulkan" / srcname, out / "spv" / spv, defines=tuple(defs), exe=slangc, cross=spirv_cross, spirv_opt=spirv_opt)
        if not ok:
            raise SystemExit(f"slang bake failed for {srcname} (slangc {slangc}):\n" + diag[-3000:])
    (out / ".done").write_text("ok")
    return out / "spv", env, options


def gpu_env(gpu):
    return {"xtx": "7900", "2070": "2070"}.get(gpu, gpu)   # MC2_VK_DEVICE name fragment (the toy has no run_smoke)


# --- one run ---------------------------------------------------------------------------------------------------------------------------
def run_toy(a, pose, toggles, scratch, tag):
    p = POSES[pose]
    if p.get("pilot") or p.get("game_only"):
        raise SystemExit(f"pose {pose!r} is a pilot-mode / jacaranda-cluster pose: --target game only")
    spv, tenv, topts = variant_dir(Path(a.spv_dir), toggles, a.patch or [], scratch)
    # Cost-equivalent size: the game's terrain pass costs ~1.6x the toy's per pixel at the same size (2070 SUPER, 1080p: detail_off -2.07 ms game vs
    # -1.30 toy; hex_off -1.22 vs -0.81; the same ratio at three poses), so the toy draws TOY_PIXEL_SCALE x the pixels. docs/toy-scene-perf.md.
    k = a.toy_pixel_scale ** 0.5
    w, h = (int(round(v * k / 2)) * 2 for v in a.res)
    cx = round(MAP_HALF_VERTS + p["x"] / STEP)
    cy = round(MAP_HALF_VERTS - p["y"] / STEP)
    frames = 120 * (a.skip_windows + a.windows) + 2
    cmd = [str(a.exe), "--headless", "--no-ui", "--frames", str(frames), "--res", f"{w}x{h}", "--hfov", str(a.hfov), "--patch", str(a.patch_side),
           "--crop", str(a.crop), "--center", f"{cx},{cy}", "--camera", f"{p['yaw']},{p['elev']},{p['dist']}", "--scene", a.scene, "--preset", a.preset,
           "--time", "0", "--tag", tag]
    cmd += a.toy_args or []
    env = dict(os.environ)
    env["MC2_VULKAN_SPV_DIR"] = str(spv if spv else a.spv_dir)
    env["MC2_VK_DEVICE"] = gpu_env(a.gpu)
    opts = list(topts)
    if opts:
        env["MC2_OPTIONS_OVERRIDE"] = ",".join(opts)
    env.update(tenv)
    t0 = time.time()
    r = subprocess.run(cmd, cwd=a.cwd, env=env, capture_output=True, text=True, errors="replace", timeout=a.timeout, **console_child.child_kwargs(redirected=True))
    wall = time.time() - t0
    log = r.stdout + "\n" + r.stderr
    (Path(scratch) / f"{tag}.log").write_text(log, encoding="utf-8")
    if r.returncode:
        raise SystemExit(f"toy exited {r.returncode}; tail:\n" + log[-2000:])
    if pose == "shore_low" and a.scene == "patch" and "scene=patch terrain=mc2_01 " not in log:
        raise SystemExit(f"shore_low: mission terrain did not load. Check --cwd and --patch-side; see {Path(scratch) / (tag + '.log')}")
    dev = re.search(r'\[BENCH_DEVICE v1\] device="([^"]+)"', log)
    scopes = parse_log(log, a.skip_windows)
    res = summarize(scopes)
    res.update(wall_s=round(wall, 2), device=dev.group(1) if dev else "?", cmd=" ".join(cmd))
    return res


def run_game(a, pose, toggles, scratch, tag):
    """One accepted game run: as short as the pose allows (module docstring), at a.duration when nothing is known or the short one fell short."""
    fixed, least = getattr(a, "fixed_length", False), getattr(a, "windows", 7)
    book, key = Path(scratch) / LENGTHS, f"{a.mission} {a.res[0]}x{a.res[1]} {a.gpu} {pose}"
    short = None if fixed else planned_length(book, key, a.duration)
    res, arrivals = play_game(a, pose, toggles, scratch, tag, short or a.duration)
    if short and short < a.duration and len(arrivals) < least:
        print(f"[{tag}] {len(arrivals)} windows in {short} s, {least} needed: again at {a.duration} s", flush=True)
        res, arrivals = play_game(a, pose, toggles, scratch, tag, a.duration)
        res["length"]["too_short_s"] = short
    if len(arrivals) < least:
        print(f"[{tag}] WARN: only {len(arrivals)} windows in {res['length']['played_s']} s, {least} wanted", flush=True)
    if not fixed:
        remember_length(book, key, seconds_needed(arrivals, res["length"]["played_s"], a.duration, AIM * least))
    return res


def play_game(a, pose, toggles, scratch, tag, seconds):
    """Play `seconds` and read the log. Returns (result, arrival seconds of the windows that counted)."""
    p = POSES[pose]
    spv, tenv, topts = variant_dir(Path(a.install) / "shaders" / "vulkan", toggles, a.patch or [], scratch)
    w, h = a.res
    d = Path(scratch) / re.sub(r'[^A-Za-z0-9_.+=-]', '_', tag)  # an ENV:/opt: toggle name has ':' (not a Windows path char)
    shutil.rmtree(d, ignore_errors=True)
    d.mkdir(parents=True)
    park_frame = a.park_frame
    # A pilot pose arms the park with a dummy pose: the pilot rig owns the camera while a mech is possessed (scripts/run_pilot_sequence.py).
    park = f"0,0,0,30,500@{park_frame}" if p.get("pilot") else f"{p['x']},{p['y']},{p['yaw']},{p['elev']},{p['dist']}@{park_frame}"
    env = dict(os.environ, MC2_SMOKE_ARTIFACT_ROOT=str(d), MC2_CAMERA_PARK=park,
               MC2_WIDTH=str(w), MC2_HEIGHT=str(h))
    env.setdefault("MC2_DIAG_TAGS", "TREE_LOD_STATS")
    env.setdefault("MC2_GAME_CLASS", "timing")   # what the launch queue and its history call this run
    if spv:
        env["MC2_VULKAN_SPV_DIR"] = str(spv)
    if topts:
        env["MC2_OPTIONS_OVERRIDE"] = ",".join(topts)
    env.update(tenv)
    if p.get("pilot"):
        script = d / "pilot.script"
        script.write_text(PILOT_SCRIPTS[p["pilot"]], encoding="utf-8")
        env.update(MC2_PILOT_MODE="1", MC2_INPUT_SCRIPT=str(script))
    exe = Path(a.install) / "mc2.exe"
    cmd = [sys.executable, str(ROOT / "scripts" / "run_smoke.py"), "--mission", a.mission, "--duration", str(seconds), "--keep-logs", "--exe", str(exe),
           "--gpu", a.gpu]   # size: ambient MC2_WIDTH/HEIGHT (run_smoke keeps an explicit pair)
    if getattr(a, "ref_commit", None):
        cmd += ["--ref-commit", a.ref_commit]
    t0 = time.time() - 1
    r = subprocess.run(cmd, env=env, cwd=ROOT, capture_output=True, text=True, errors="replace", timeout=a.timeout, **console_child.child_kwargs(redirected=True))
    wall = time.time() - t0
    (d / "run_smoke.out").write_text(r.stdout + r.stderr, encoding="utf-8")
    if r.returncode:
        raise SystemExit(f"game run_smoke exited {r.returncode}: its samples are not accepted; tail:\n" + (r.stdout + r.stderr)[-2000:])
    log = "\n".join(q.read_text(encoding="utf-8", errors="replace") for q in sorted(d.rglob("*.log")) if q.stat().st_mtime >= t0)
    park = re.search(r"\[CAMERA_PARK v1\] frame=(\d+)", log)
    if not park:
        raise SystemExit("no [CAMERA_PARK v1] line: the park pose did not apply; tail:\n" + (r.stdout + r.stderr)[-2000:])
    windows = settled_windows(log, a.skip_windows, int(park[1]) + a.settle)
    used = windows if getattr(a, "fixed_length", False) else windows[:AIM * getattr(a, "windows", 7)]
    res = summarize(parse_log("\n".join(line for _, line in used), 0))
    res.update(wall_s=round(wall, 2), rc=r.returncode, cmd=" ".join(cmd), length={"played_s": seconds, "windows": len(windows), "used": len(used)},
               tree_groups={k: {"frame": v[0], "inst": v[1], "tris": v[2]} for k, v in parse_tree_groups(log, int(park[1]) + a.settle).items() if any(v[1])})
    return res, [t for t, _ in windows]


def run_one(a, pose, toggles, scratch, tag):
    return (run_game if a.target == "game" else run_toy)(a, pose, toggles, scratch, tag)


def headline(res):
    g = res["groups"]
    return {k: g[k]["median"] for k in ("terrain", "water", "props", "mech", "shadow", "post", "total") if k in g}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--target", choices=("toy", "game"), default="toy")
    ap.add_argument("--exe", default=str(ROOT / "build64-ninja" / "tools" / "toy_scene" / "mc2_toy_scene.exe"))
    ap.add_argument("--cwd", default=None, help="toy working directory: an install with data/ (default: the lane install named by MC2_TOY_CWD)")
    ap.add_argument("--spv-dir", default=str(ROOT / "build64-ninja" / "shaders" / "vulkan"), help="the SPIR-V the build produced (the base of every variant)")
    ap.add_argument("--install", help="game install (target game)")
    ap.add_argument("--mission", default="mc2_01")
    ap.add_argument("--gpu", default="xtx", help="xtx | 2070 | a name fragment MC2_VK_DEVICE matches")
    ap.add_argument("--res", default="1920x1080", help="the GAME size the numbers stand for (the toy draws --toy-pixel-scale x the pixels)")
    ap.add_argument("--toy-pixel-scale", type=float, default=1.6, help="toy pixel count / game pixel count (calibration against the game's terrain cost)")
    ap.add_argument("--poses", default=DEFAULT_POSES)
    ap.add_argument("--windows", type=int, default=7, help="toy: measured windows of 120 frames per run; game: the fewest a run may have")
    ap.add_argument("--skip-windows", type=int, default=3, help="warm-up windows dropped (the terrain colormap cook imports asynchronously)")
    ap.add_argument("--toggle", action="append", default=[], help="repeat; each --toggle is ONE variant (join several with +: hex_off+aniso0)")
    ap.add_argument("--tree-census", action="store_true", help="per pose: --repeat paired runs of base and MC2_TREE_HIDE=jacaranda; the per-scope difference is the tree cost per pass")
    ap.add_argument("--ab", nargs=2, metavar=("A", "B"), help="two toggle sets (+ joined, 'base' = none); runs A B A B ... back to back")
    ap.add_argument("--repeat", type=int, default=3, help="--ab rounds")
    ap.add_argument("--patch", action="append", help="FILE:OLD=>NEW ad-hoc source patch applied to every run")
    ap.add_argument("--scene", default="patch")
    ap.add_argument("--preset", default="day")
    ap.add_argument("--hfov", type=float, default=65.0)
    ap.add_argument("--patch-side", type=int, default=65, help="toy terrain patch, vertices per side (128 wu each)")
    ap.add_argument("--crop", type=int, default=2048, help="toy colormap crop, texels per side")
    ap.add_argument("--toy-args", nargs=argparse.REMAINDER, help="rest of the command line goes to the toy")
    ap.add_argument("--park-frame", type=int, default=60)
    ap.add_argument("--settle", type=int, default=200)
    ap.add_argument("--duration", type=int, default=30, help="game seconds of the first run at a pose, and the most any run plays")
    ap.add_argument("--fixed-length", action="store_true", help="every game run plays --duration and reports all its windows")
    ap.add_argument("--ref-commit", help="commit the exe was built from, when that is not this tree's HEAD (run_smoke --ref-commit)")
    ap.add_argument("--timeout", type=int, default=900)
    ap.add_argument("--out", help="JSON output path (default: stdout only)")
    ap.add_argument("--scratch", default=os.environ.get("MC2_LANE_SCRATCH", SCRATCH_ROOT + "/toy-measure"))
    ap.add_argument("--watch", action="store_true")
    a = ap.parse_args()
    a.exe = str(Path(a.exe).resolve()); a.spv_dir = str(Path(a.spv_dir).resolve())
    a.res = tuple(int(v) for v in a.res.lower().split("x"))
    a.res = (a.res[0], a.res[1])
    if a.cwd is None:
        a.cwd = os.environ.get("MC2_TOY_CWD") or (a.install if a.install else "D:/mc2-installs/pc-lane-03")  # drive-path: ok PC lane install default, overridden by --install / MC2_TOY_CWD
    if a.watch:
        return watch(a)
    scratch = Path(a.scratch) / "measure"
    scratch.mkdir(parents=True, exist_ok=True)
    poses = a.poses.split(",")
    for p in poses:
        if p not in POSES:
            raise SystemExit(f"unknown pose {p!r}; known: {sorted(POSES)}")
    result = {"target": a.target, "gpu": a.gpu, "res": f"{a.res[0]}x{a.res[1]}", "poses": {}}
    if a.tree_census:
        for pose in poses:
            base_runs, hide_runs = [], []
            for rnd in range(a.repeat):
                base_runs.append(run_one(a, pose, ["base"], scratch, f"{pose}_cbase{rnd}"))
                hide_runs.append(run_one(a, pose, ["hide_jacaranda"], scratch, f"{pose}_chide{rnd}"))
            result["poses"][pose] = {"tree_ms": census_row(base_runs, hide_runs), "tree_groups": [r.get("tree_groups") for r in base_runs],
                                     "base_runs": base_runs, "hide_runs": hide_runs}
            print(f"[census {pose}] " + " ".join(f"{k.replace('VKIsl.', '')}={v['tree_ms']}(+-{v['spread_pct']}%)" for k, v in result["poses"][pose]["tree_ms"].items()), flush=True)
    elif a.ab:
        sets = [s.split("+") for s in a.ab]
        for pose in poses:
            samples, lengths = {0: [], 1: []}, []
            for rnd in range(a.repeat):
                for i, ts in enumerate(sets):
                    res = run_one(a, pose, ts, scratch, f"{pose}_ab{i}_{rnd}")
                    lengths.append(res.get("length"))
                    samples[i].append(res["groups"]["terrain"]["median"] if "terrain" in res["groups"] else res["groups"]["total"]["median"])
                    samples.setdefault("full", []).append((i, headline(res)))
            ma, mb = statistics.median(samples[0]), statistics.median(samples[1])
            noise = max(max(samples[0]) - min(samples[0]), max(samples[1]) - min(samples[1])) / 2
            result["poses"][pose] = {"A": a.ab[0], "B": a.ab[1], "terrain_A_ms": round(ma, 4), "terrain_B_ms": round(mb, 4), "delta_ms": round(mb - ma, 4),
                                     "delta_pct": round(100 * (mb - ma) / ma, 2) if ma else None, "noise_ms": round(noise, 4),
                                     "significant": abs(mb - ma) > 2 * noise, "runs_A": samples[0], "runs_B": samples[1], "lengths": lengths}
            print(f"[ab] {pose}: terrain A={ma:.3f} B={mb:.3f} delta={mb - ma:+.3f} ms ({result['poses'][pose]['delta_pct']}%) +-{noise:.3f} "
                  f"{'SIGNIFICANT' if result['poses'][pose]['significant'] else 'within noise'}", flush=True)
    else:
        sets = [["base"]] + [t.split("+") for t in a.toggle]
        for pose in poses:
            result["poses"][pose] = {}
            for ts in sets:
                name = "+".join(ts)
                res = run_one(a, pose, ts, scratch, f"{pose}_{name}")
                result["poses"][pose][name] = res
                print(f"[{pose} {name}] " + " ".join(f"{k}={v}" for k, v in headline(res).items()) + f"  wall={res['wall_s']}s"
                      + (" played={played_s}s windows={used}/{windows}".format(**res["length"]) if "length" in res else ""), flush=True)
    text = json.dumps(result, indent=1)
    if a.out:
        Path(a.out).parent.mkdir(parents=True, exist_ok=True)
        Path(a.out).write_text(text, encoding="utf-8")
    else:
        print(text)


def watch(a):
    """Keep ONE toy open (hot reload) and print the pass numbers after every shader save: the 'edit a line, see the ms' loop."""
    p = POSES[a.poses.split(",")[0]]
    cx, cy = round(MAP_HALF_VERTS + p["x"] / STEP), round(MAP_HALF_VERTS - p["y"] / STEP)
    w, h = (int(round(v * a.toy_pixel_scale ** 0.5 / 2)) * 2 for v in a.res)
    cmd = [str(a.exe), "--headless", "--no-ui", "--frames", "100000", "--res", f"{w}x{h}", "--hfov", str(a.hfov), "--patch", str(a.patch_side), "--crop", str(a.crop),
           "--center", f"{cx},{cy}", "--camera", f"{p['yaw']},{p['elev']},{p['dist']}", "--scene", a.scene, "--preset", a.preset, "--time", "0", "--watch-src", str(ROOT / "shaders" / "vulkan")]
    env = dict(os.environ, MC2_VULKAN_SPV_DIR=a.spv_dir, MC2_VK_DEVICE=gpu_env(a.gpu))
    env["PATH"] = str(SDK) + os.pathsep + env.get("PATH", "")   # the toy's shader reload spawns glslangValidator / spirv-opt from PATH
    proc = subprocess.Popen(cmd, cwd=a.cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", **console_child.child_kwargs(redirected=True))
    print("[watch] toy running; edit shaders/vulkan/terrain_tier1_baked.frag.slang (or an include) and save; Ctrl+C to stop", flush=True)
    t_event, windows, last = None, [], {}
    try:
        for line in proc.stdout:
            if "toy_scene watch" in line:
                t_event = time.time()
                windows = []
                print(line.strip(), flush=True)
            if TAG in line:
                sc = parse_log(line, 0)
                windows.append(sc)
                tp = sc.get("VKIsl.Terrain.Patches", [None])[0]
                tag = f" (+{time.time() - t_event:.1f}s after the save)" if t_event else ""
                print(f"[watch] terrain.patches={tp} span={sc.get('Frame.span', [None])[0]}{tag}", flush=True)
    finally:
        proc.terminate()


if __name__ == "__main__":
    main()
