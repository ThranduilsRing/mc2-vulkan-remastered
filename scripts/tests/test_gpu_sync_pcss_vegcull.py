"""GPU ordering pins for the shadow-bake PCSS penumbra pass and the vegetation cull prefix.

1. PCSS pass 0 writes every penumbra texel; the indirect filterPenumbra dispatch overwrites them.
   Write-after-write needs SHADER_WRITE in the barrier's destination access mask.
2. vegetation_cull assigns region chunks by local invocation index (lid). Vulkan does not
   guarantee lid == SubgroupId * SubgroupSize + lane, so the exclusive prefix over the chunk sums
   must be ordered by lid as well, not by subgroup rank.
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
BAKE = ROOT / "GameOS/gameos/vulkan_shadow_bake.cpp"
CULL = ROOT / "shaders/vulkan/vegetation_cull.comp.slang"


def _pcss_filter_barrier():
    src = BAKE.read_text()
    start = src.index("pcss_.bind(cb, computeSet, offs0);")
    end = src.index("vkCmdDispatchIndirect(", start)
    calls = re.findall(r"cmdBarrier\((.*?)\);", src[start:end], re.S)
    assert len(calls) == 1, calls
    args = [a.strip() for a in calls[0].split(",")]
    assert len(args) == 5, args
    return args


def test_pcss_penumbra_filter_barrier_orders_write_after_write():
    _, src_stage, src_access, dst_stage, dst_access = _pcss_filter_barrier()
    assert "VK_ACCESS_SHADER_WRITE_BIT" in src_access
    assert "VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT" in dst_stage
    assert "VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT" in dst_stage
    assert "VK_ACCESS_INDIRECT_COMMAND_READ_BIT" in dst_access
    assert "VK_ACCESS_SHADER_READ_BIT" in dst_access
    assert "VK_ACCESS_SHADER_WRITE_BIT" in dst_access  # WAW: the filter overwrites pass-0 texels


def _cull_prefix(counts, lid_to_rank):
    """Emulate the cull shader's last-workgroup prefix as written in the current source.

    lid_to_rank maps each of the 64 invocations to its (subgroupId, lane) linear rank; a
    conforming driver may use any bijection. Returns offsets[] (uncapped)."""
    shader = CULL.read_text()
    regions = len(counts)
    per = (regions + 63) // 64
    sums, starts = [], []
    for lid in range(64):
        start = min(lid * per, regions)
        stop = min(start + per, regions)
        starts.append((start, stop))
        sums.append(sum(counts[start:stop]))
    if "InclusiveScan" in shader:
        # Subgroup-rank ordered scan (one subgroup of 64 suffices to show the defect).
        by_rank = sorted(range(64), key=lambda lid: lid_to_rank[lid])
        run_of, acc = {}, 0
        for lid in by_rank:
            run_of[lid] = acc
            acc += sums[lid]
    else:
        assert "s_sub[lid] = sum;" in shader, "prefix must be indexed by lid"
        run_of, acc = {}, 0
        for lid in range(64):
            run_of[lid] = acc
            acc += sums[lid]
    offsets = [None] * regions
    for lid in range(64):
        run = run_of[lid]
        start, stop = starts[lid]
        for i in range(start, stop):
            offsets[i] = run
            run += counts[i]
    return offsets


def _expected(counts):
    out, acc = [], 0
    for c in counts:
        out.append(acc)
        acc += c
    return out


def test_vegetation_cull_prefix_is_lid_ordered_under_permuted_subgroup_mapping():
    swapped = list(range(64))
    swapped[0], swapped[1] = 1, 0
    assert _cull_prefix([1, 1], swapped) == [0, 1]
    reversed_map = list(range(63, -1, -1))
    counts = [(i * 7) % 5 for i in range(200)]
    assert _cull_prefix(counts, reversed_map) == _expected(counts)
    assert _cull_prefix(counts, list(range(64))) == _expected(counts)


def test_vegetation_cull_prefix_does_not_use_subgroup_order():
    shader = CULL.read_text()
    body = shader[shader.index("if (s_last == 0u) return;"):]
    assert "InclusiveScan" not in body
    assert "vegSubgroupId()" not in body
