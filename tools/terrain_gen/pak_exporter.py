# tools/terrain_gen/pak_exporter.py
from __future__ import annotations
import struct
from io import BytesIO
from pathlib import Path
from PIL import Image
import math
import numpy as np

from terrain_gen.terrain_recipe import TerrainRecipe
from terrain_gen.material_classifier import TerrainMasks

# PostcompVertex: 3 floats normal + float elevation + uint32 textureData +
#                 uint32 localRGBLight + uint32 terrainType + 4 bytes flags
_VERTEX = struct.Struct('<3f f I I I 4B')
_NEUTRAL_LIGHT = 0x00CCCCCC  # aRGB: moderate warm-white pre-baked lighting
_MAGIC = 0xFEEDFACE

_VERTEX_DTYPE = np.dtype([
    ("normal",        "<f4", (3,)),
    ("elevation",     "<f4"),
    ("textureData",   "<u4"),
    ("localRGBLight", "<u4"),
    ("terrainType",   "<u4"),
    ("selected",      "u1"),
    ("water",         "u1"),
    ("shadow",        "u1"),
    ("highlighted",   "u1"),
])

assert _VERTEX_DTYPE.itemsize == _VERTEX.size


class PakExporter:
    def _normals_array(self, height: np.ndarray, max_elevation: float) -> np.ndarray:
        """Vectorized finite-difference normals for all vertices (Y-up, MC2 convention).

        height in [0,1]; elevation = height * max_elevation world units.
        Horizontal vertex spacing = 128 wu (worldUnitsPerVertex).
        Returns array shape (N, N, 3) of normal vectors.
        """
        h = np.asarray(height, dtype=np.float32)
        scale = np.float32(max_elevation / 256.0)

        dx = np.empty_like(h, dtype=np.float32)
        dz = np.empty_like(h, dtype=np.float32)

        # Interior: centered difference (h[x+1] - h[x-1]) / 2
        # Edges: clamp to same edge cell (one-sided difference)
        dx[:, 1:-1] = (h[:, 2:] - h[:, :-2]) * scale
        dx[:, 0]    = (h[:, 1] - h[:, 0]) * scale
        dx[:, -1]   = (h[:, -1] - h[:, -2]) * scale

        dz[1:-1, :] = (h[2:, :] - h[:-2, :]) * scale
        dz[0, :]    = (h[1, :] - h[0, :]) * scale
        dz[-1, :]   = (h[-1, :] - h[-2, :]) * scale

        n = np.empty((*h.shape, 3), dtype=np.float32)
        n[..., 0] = -dx
        n[..., 1] = 1.0
        n[..., 2] = -dz

        length = np.sqrt(np.maximum(np.sum(n * n, axis=2), np.float32(1e-16)))
        n /= length[..., None]
        return n

    def build_packet0(
        self,
        height: np.ndarray,
        masks: TerrainMasks,
        recipe: TerrainRecipe,
    ) -> bytes:
        """Build raw PostcompVertex[] bytes for Packet 0 (row-major, y outer loop)."""
        N = recipe.size
        h_p = recipe.height

        if height.shape != (N, N):
            raise ValueError(f"height shape {height.shape} does not match recipe size {N}")
        if masks.terrain_type.shape != (N, N):
            raise ValueError(f"terrain_type shape {masks.terrain_type.shape} does not match recipe size {N}")

        out = np.zeros((N, N), dtype=_VERTEX_DTYPE)

        out["normal"] = self._normals_array(height, h_p.max_elevation)
        out["elevation"] = (
            height.astype(np.float32) * np.float32(h_p.max_elevation)
            + np.float32(h_p.min_elevation)
        ).astype("<f4")

        out["textureData"] = np.uint32(0)
        out["localRGBLight"] = np.uint32(_NEUTRAL_LIGHT)
        out["terrainType"] = masks.terrain_type.astype("<u4", copy=False)

        return out.tobytes(order="C")

    def _normal(self, height: np.ndarray, x: int, y: int, max_elevation: float) -> tuple[float, float, float]:
        """
        Finite-difference surface normal (Y-up, MC2 convention).
        height in [0,1]; elevation = height * max_elevation world units.
        Horizontal vertex spacing = 128 wu (worldUnitsPerVertex).
        dx = (elev_right - elev_left) / (2 * 128)
           = ((h_right - h_left) * max_elevation) / 256
        """
        N  = height.shape[0]
        hl = height[y, max(x-1, 0)]
        hr = height[y, min(x+1, N-1)]
        hu = height[max(y-1, 0), x]
        hd = height[min(y+1, N-1), x]
        dx = ((hr - hl) * max_elevation) / 256.0
        dz = ((hd - hu) * max_elevation) / 256.0
        nx, ny, nz = -dx, 1.0, -dz
        length = math.sqrt(nx*nx + ny*ny + nz*nz)
        if length > 1e-8:
            nx /= length; ny /= length; nz /= length
        return nx, ny, nz

    def patch_pak(self, template_path: str, out_path: str, packet0_data: bytes,
                  preview: Image.Image | None = None) -> None:
        write_terrain_pak(template_path, Path(out_path), packet0_data, preview, same_size=True)


def write_terrain_pak(template: str, out_pak: Path, pkt0: bytes, preview: Image.Image | None,
                      *, clear_objects: bool = False, same_size: bool = False) -> None:
    """Replace terrain and thumbnail and rebuild the template seek table."""
    raw = Path(template).read_bytes()
    magic, first = struct.unpack_from('<II', raw, 0)
    if magic != _MAGIC:
        raise ValueError(f"Not a PacketFile (magic={magic:#010x}, expected={_MAGIC:#010x})")
    n = first // 4 - 2
    if n < 2:
        raise ValueError(f"PacketFile needs at least 2 seek entries, got {n}")
    ent = [struct.unpack_from('<I', raw, 8 + 4 * i)[0] for i in range(n)]
    packets = []
    for i in range(n):
        t = (ent[i] >> 29) & 7
        off = ent[i] & ((1 << 29) - 1)
        end = (ent[i + 1] & ((1 << 29) - 1)) if i + 1 < n else len(raw)
        packets.append([t, raw[off:end]])
    if same_size and len(pkt0) != len(packets[0][1]):
        raise ValueError(f"Packet 0 size mismatch: template={len(packets[0][1])}, new data={len(pkt0)}")
    packets[0] = [0, pkt0]  # RAW, even if the template used zlib.
    if clear_objects and n > 1:
        packets[1] = [0, struct.pack('<i', 0)]                # terrain objects: count=0 (RAW)
    if n > 3 and preview is not None:
        image = BytesIO()
        preview.convert("RGB").resize((128, 128), Image.Resampling.BOX).save(image, format="TGA")
        packets[3] = [0, image.getvalue()]
    # Re-serialize with a fresh seek table because the new packets can resize.
    new_first = 8 + n * 4
    entries, body, off = [], bytearray(), new_first
    for (t, d) in packets:
        entries.append(((t & 7) << 29) | (off & ((1 << 29) - 1)))
        body += d
        off += len(d)
    hdr = struct.pack('<II', magic, new_first) + b''.join(struct.pack('<I', e) for e in entries)
    out_pak.write_bytes(hdr + bytes(body))
