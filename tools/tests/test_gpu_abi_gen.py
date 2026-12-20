"""Regression coverage for private native Slang ABI declarations."""
import importlib.util
from pathlib import Path
import unittest
from unittest.mock import patch

SPEC = importlib.util.spec_from_file_location(
    "gpu_abi_gen", Path(__file__).resolve().parents[1] / "gpu_abi_gen.py")
abi = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(abi)


class SlangRedeclarations(unittest.TestCase):
    def scan(self, filename, text, generated=()):
        root = abi.ROOT
        shader_dir = str(Path(root) / "shaders")
        with patch.object(abi.os, "walk", return_value=[(shader_dir, [], [filename])]), \
                patch.object(abi, "_read", return_value=text):
            return abi.find_redeclarations(root, generated)

    def test_private_slang_object_lights(self):
        self.assertEqual(
            self.scan("private.slang", "struct ObjectLights { float wrong; };"),
            [("shaders/private.slang", "ObjectLights")])

    def test_private_slang_uniform_block_struct(self):
        self.assertEqual(
            self.scan("private.slang", "struct TerrainFrameUBO { float wrong; };"),
            [("shaders/private.slang", "TerrainFrameUBO")])

    def test_generated_slang_is_exempt(self):
        self.assertEqual(self.scan(
            "generated.slang", "struct TerrainFrameUBO { float wrong; };",
            [("shaders/generated.slang", "")]), [])

    def test_glsl_uniform_block_still_detected(self):
        self.assertEqual(
            self.scan("private.glsl", "uniform TerrainFrameUBO { float wrong; };"),
            [("shaders/private.glsl", "TerrainFrameUBO")])


if __name__ == "__main__":
    unittest.main()
