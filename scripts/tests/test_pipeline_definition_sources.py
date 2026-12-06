"""The pipeline-cache fingerprint hashes cmake/pipeline_definition_sources.txt; a source that builds pipelines but is not listed would let a pipeline-state change keep a stale cache."""
import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
LIST = ROOT / "cmake" / "pipeline_definition_sources.txt"
BUILDERS = re.compile(r"vkCreateGraphicsPipelines|vkCreateComputePipelines|infra::graphics\s*\(|infra::compute\s*\(|VkGraphicsPipelineCreateInfo|VkComputePipelineCreateInfo")


def listed():
    out = []
    for line in LIST.read_text(encoding="utf-8").splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            out.append(line)
    return out


class PipelineDefinitionSources(unittest.TestCase):
    def test_listed_files_exist(self):
        for rel in listed():
            self.assertTrue((ROOT / rel).is_file(), rel)

    def test_every_pipeline_builder_is_listed(self):
        have = set(listed())
        missing = []
        for path in (ROOT / "GameOS" / "gameos").glob("*.cpp"):
            rel = path.relative_to(ROOT).as_posix()
            if rel not in have and BUILDERS.search(path.read_text(encoding="utf-8", errors="replace")):
                missing.append(rel)
        self.assertEqual(missing, [], "add these to cmake/pipeline_definition_sources.txt")


if __name__ == "__main__":
    unittest.main()
