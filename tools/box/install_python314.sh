#!/bin/bash
# Install Python 3.14 on the box SIDE BY SIDE with the system python3 (vast.ai/jupyter/supervisor keep using it).
# WHY: tools/mc2pak.py and tools/assets/pack_assets.py need 3.14 (ZIP Zstandard, compression.zstd); box rows that import them
# (scripts/tests/test_pack_assets.py, the contract rows, deploy_payload packing) fail on the stock 3.12 as infra reds.
# Result: /workspace/toolchains/python/cpython-3.14-*/ (uv-managed, with pytest numpy pillow), symlinked as /usr/local/bin/python3.14,
# the name scripts/deploy_payload.py (_mc2pak_python) and scripts/box_contracts.sh look for. python3 is never replaced.
# Idempotent; run by deploy.sh apply (non-fatal there) and by hand: bash install_python314.sh
set -euo pipefail
TCP=/workspace/toolchains/python
if ! python3.14 -c 'from zipfile import ZIP_ZSTANDARD' 2>/dev/null; then
    [ "$(df --output=pcent /workspace | tail -1 | tr -dc '0-9')" -lt 70 ]
    command -v uv >/dev/null || python3 -m pip install -q --break-system-packages uv
    mkdir -p "$TCP"
    UV_PYTHON_INSTALL_DIR=$TCP uv python install 3.14
    bin=$(ls -d "$TCP"/cpython-3.14-*/bin/python3.14 | head -1)
    ln -sfn "$bin" /usr/local/bin/python3.14.new.$$ && mv -Tf /usr/local/bin/python3.14.new.$$ /usr/local/bin/python3.14
fi
python3.14 -c 'import numpy, PIL, pytest' 2>/dev/null || python3.14 -m pip install -q --root-user-action=ignore pytest numpy pillow
python3.14 -c 'import sys, numpy, PIL, pytest; from zipfile import ZIP_ZSTANDARD; from compression import zstd; print("[python314]", sys.version.split()[0], "ok")'
