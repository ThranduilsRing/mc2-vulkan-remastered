"""The compiled CAS path must reach cubic reconstruction at reduced scale.

GLSL/glslang keeps casFilter -> reconstructedColor -> upscaleColor/gradeColor
as calls (9 taps, each reaching both reconstructions). Slang inlines the whole
chain into main, so the same invariant is checked on the inlined shape: every
one of the 9 CAS taps (plus the direct reconstructedColor call) must carry its
own 9-fetch cubic upscale, i.e. >= 90 implicit samples and >= 9 source-size
queries. A grade-only routing collapses to ~20 samples and fails here.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import console_child


def test_compiled_cas_reconstructs_every_tap(tmp_path):
    slang_src = ROOT / "shaders/vulkan/postprocess_visual.frag.slang"
    spv = tmp_path / "post.spv"
    if slang_src.is_file():
        # Converted (SLANG-CONVERT): compile via the shared Slang wrapper (fully inlined).
        sys.path.insert(0, str(ROOT / "tools/shader_offline_build"))
        import slang_compile
        ok, diag = slang_compile.bake(slang_src, spv)
        assert ok, diag
        sdk = Path(os.environ.get("VULKAN_SDK", "")) / "Bin"
        disassembler = shutil.which("spirv-dis") or str(sdk / "spirv-dis.exe")
        text = subprocess.check_output([disassembler, str(spv)], text=True,
                                       **console_child.child_kwargs(redirected=True))
        samples = text.count("OpImageSampleImplicitLod")
        queries = text.count("OpImageQuerySizeLod")
        # 9 CAS taps x 9 cubic fetches + direct path 9 fetches = 90 minimum.
        assert samples >= 90, f"CAS taps lost cubic reconstruction: {samples} samples (want >= 90)"
        assert queries >= 9, f"upscaleColor lost its source-size query: {queries} (want >= 9)"
        return
    sdk = Path(os.environ.get("VULKAN_SDK", "")) / "Bin"
    compiler = shutil.which("glslangValidator") or str(sdk / "glslangValidator.exe")
    disassembler = shutil.which("spirv-dis") or str(sdk / "spirv-dis.exe")
    sys.path.insert(0, str(ROOT / "tools/shader_offline_build"))
    import glsl_compile
    ok, diagnostic = glsl_compile.compile_glsl(compiler, ROOT / "shaders/vulkan/postprocess_visual.frag", spv, ["-V"])
    assert ok, diagnostic
    text = subprocess.check_output([disassembler, str(spv)], text=True,
                                   **console_child.child_kwargs(redirected=True))
    functions = {}
    for name, body in re.findall(r"(%\w+) = OpFunction .*?\n(.*?)OpFunctionEnd", text, re.S):
        functions[name] = re.findall(r"OpFunctionCall %\w+ (%\w+)", body)
    cas = next(calls for name, calls in functions.items() if name.startswith("%casFilter_"))
    assert len(cas) == 9
    for tap in cas:
        assert tap.startswith("%reconstructedColor_")
        assert any(call.startswith("%upscaleColor_") for call in functions[tap])
        assert any(call.startswith("%gradeColor_") for call in functions[tap])
