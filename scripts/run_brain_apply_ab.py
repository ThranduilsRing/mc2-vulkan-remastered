"""Run brain apply assertions under the TechBrain policy."""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import paths
import proc


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--harness-exe", default="build64-brain-harness/RelWithDebInfo/" + paths.executable("brain_dispatch_harness"))
    parser.add_argument("--manifest-path", default="tests/fixtures/brain_runtime/manifest.json")
    parser.add_argument("--fixture-dir", default="tests/fixtures/brain_runtime")
    args = parser.parse_args()
    exe = root / args.harness_exe
    if not exe.is_file():
        parser.error(f"Harness exe not found: {exe}")
    result = proc.run([str(exe), "--manifest", args.manifest_path, "--fixture-dir", args.fixture_dir, "--apply-mode"], cwd=root)
    print("PASS: brain apply harness green" if result.returncode == 0 else "FAIL: harness failed")
    return result.returncode


if __name__ == "__main__":
    raise SystemExit(main())
