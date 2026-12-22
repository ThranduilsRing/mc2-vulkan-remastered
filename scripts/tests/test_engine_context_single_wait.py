"""PERF-03.4 / audit-cpu-astra-1212 item 5: a call site that checks engineVulkanContextValid() and then calls getOrCreateEngineVulkanContext()
waits on the present seal and takes the present mutex twice. engineVulkanContextIfValid() waits once. This census fails on any new pair."""
from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PAIR = re.compile(r"engineVulkanContextValid\(\)[^;{}]*getOrCreateEngineVulkanContext\(\)")


def _sources():
    for sub in ("GameOS", "code", "mclib", "RenderCore", "Platform"):
        base = ROOT / sub
        if base.is_dir():
            yield from (p for p in base.rglob("*") if p.suffix in (".cpp", ".h", ".hpp"))


def test_no_validity_then_acquire_pair():
    hits = []
    for path in _sources():
        text = path.read_text(encoding="utf-8", errors="replace")
        for line_no, line in enumerate(text.splitlines(), 1):
            if PAIR.search(line) and not line.lstrip().startswith("//"):
                hits.append(f"{path.relative_to(ROOT)}:{line_no}")
    assert not hits, "use engineVulkanContextIfValid() (one seal wait) instead of the Valid()+getOrCreate pair: " + ", ".join(hits)


def test_single_wait_accessor_waits_once_and_asserts_render_ownership():
    src = (ROOT / "GameOS" / "gameos" / "vulkan_context.cpp").read_text(encoding="utf-8")
    body = src[src.index("VulkanContext* engineVulkanContextIfValid("):]
    body = body[:body.index("\n}\n")]
    assert body.count("waitSealed(") == 1
    assert "assertOwner(mc2::overlap::Owner::Render" in body and "valid()" in body
