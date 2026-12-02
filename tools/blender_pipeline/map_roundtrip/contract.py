"""MC2 mission edit contract shared by Blender and headless authoring tools."""

import math
import ntpath
import re
from dataclasses import dataclass
from pathlib import Path, PureWindowsPath

import numpy as np


@dataclass(frozen=True)
class Placement:
    """A linked instance or empty. The source record index preserves team, damage and parent."""

    record_index: int
    obj_type_num: int
    xyz_wu: tuple[float, float, float]
    rotation_deg: float


@dataclass
class MapEdit:
    """Version 1 scene payload. Row zero is north, elevations are absolute MC2 world units.

    Blender axes are east/north/up at 0.1 Blender units per world unit.
    terrain_type and texture_data are lossless uint32 vertex layers. The high word
    of texture_data carries the overlay handle, including roads and bridges.
    """

    mission: str
    base_pak_sha256: str
    base_fit_sha256: str
    sim_height_wu: np.ndarray
    visual_height_wu: np.ndarray
    terrain_type: np.ndarray
    texture_data: np.ndarray
    water_elevation_wu: float
    placements: tuple[Placement, ...]
    schema: str = "mc2-map-edit/1"

    def validate(self, *, source_side: int, height_range_wu: tuple[float, float],
                 object_types: set[int], record_count: int) -> None:
        """Reject edits incompatible with the source grid, elevation envelope or object catalog."""
        if self.schema != "mc2-map-edit/1":
            raise ValueError("unknown map edit schema")
        for digest in (self.base_pak_sha256, self.base_fit_sha256):
            if not re.fullmatch(r"[0-9a-f]{64}", digest):
                raise ValueError("invalid source digest")
        visual_side = (source_side - 1) * 4 + 1
        low, high = height_range_wu
        if source_side < 2 or not (math.isfinite(low) and math.isfinite(high) and low <= high):
            raise ValueError("invalid source bounds")
        for grid, side in ((self.sim_height_wu, source_side), (self.visual_height_wu, visual_side)):
            if grid.shape != (side, side):
                raise ValueError(f"expected {side}x{side} height grid")
            if not np.isfinite(grid).all() or grid.min() < low or grid.max() > high:
                raise ValueError("height outside source bounds")
        for grid in (self.terrain_type, self.texture_data):
            if grid.shape != (source_side, source_side) or grid.dtype != np.dtype("<u4"):
                raise ValueError("invalid uint32 terrain layer")
        if not math.isfinite(self.water_elevation_wu):
            raise ValueError("non-finite water elevation")
        indices = sorted(p.record_index for p in self.placements)
        if indices != list(range(record_count)):
            raise ValueError("missing, duplicate or unknown placement record")
        for p in self.placements:
            if p.obj_type_num not in object_types:
                raise ValueError("unknown MC2 object type")
            if len(p.xyz_wu) != 3 or not all(map(math.isfinite, (*p.xyz_wu, p.rotation_deg))):
                raise ValueError("invalid placement transform")


def _external_output(install: Path, output: Path) -> None:
    if output.resolve().is_relative_to(install.resolve()) or output.exists():
        raise ValueError("choose a new output outside the source install")


def write_scene(edit: MapEdit, blend: Path) -> None:
    """Create a .blend containing the editable layers, placement IDs and source digests."""
    raise NotImplementedError("map-blender-roundtrip: write scene with headless Blender")


def read_scene(blend: Path) -> MapEdit:
    """Recover the saved MC2 layers and placement transforms for validated mod import."""
    raise NotImplementedError("map-blender-roundtrip: read saved scene")


def export_from_mc2(install: Path, mission: str, blend: Path) -> Path:
    """Return a new editable .blend for a mission in the effective source install."""
    if not re.fullmatch(r"[A-Za-z0-9_-]+", mission) or blend.suffix.lower() != ".blend":
        raise ValueError("expected a mission stem and .blend output")
    _external_output(install, blend)
    raise NotImplementedError("map-blender-roundtrip: export editable scene")


def import_to_mc2(install: Path, blend: Path, package: Path) -> Path:
    """Return a new validated mc2-package/1 directory for the saved scene.

    The source PAK and FIT must match the scene digests. Gameplay edits require
    rebuilt movement data before publication. A visual-only edit preserves the PAK.
    """
    if blend.suffix.lower() != ".blend" or not re.fullmatch(r"[a-z0-9][a-z0-9._-]*", package.name):
        raise ValueError("expected a .blend input and a mod package ID as destination name")
    # Blender versions with embedded Python < 3.13 use the pathlib spelling.
    reserved = (ntpath.isreserved(package.name) if hasattr(ntpath, "isreserved")
                else PureWindowsPath(package.name).is_reserved())
    if package.name.endswith(".") or reserved:
        raise ValueError("invalid mod package directory")
    _external_output(install, package)
    raise NotImplementedError("map-blender-roundtrip: import mod and validate movement data")
