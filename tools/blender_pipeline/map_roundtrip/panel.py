"""MC2 map controls for the saved .blend shared with the headless CLI."""

from pathlib import Path

import bpy
from bpy.props import PointerProperty, StringProperty

from .contract import export_from_mc2, import_to_mc2


class MC2MapPaths(bpy.types.PropertyGroup):
    install: StringProperty(name="Source install", subtype="DIR_PATH")
    mission: StringProperty(name="Mission stem")
    blend: StringProperty(name="Saved scene", subtype="FILE_PATH")
    package: StringProperty(name="New mod package", subtype="DIR_PATH")


class MC2_OT_map_export(bpy.types.Operator):
    bl_idname = "mc2.map_export"
    bl_label = "Export from MC2"

    def execute(self, context):
        paths = context.scene.mc2_map_paths
        try:
            if not paths.install or not paths.blend:
                raise ValueError("choose a source install and a new scene file")
            export_from_mc2(Path(bpy.path.abspath(paths.install)), paths.mission,
                            Path(bpy.path.abspath(paths.blend)))
        except (ValueError, OSError, NotImplementedError) as exc:
            self.report({"ERROR"}, str(exc))
            return {"CANCELLED"}
        return {"FINISHED"}


class MC2_OT_map_import(bpy.types.Operator):
    bl_idname = "mc2.map_import"
    bl_label = "Import to MC2"

    def execute(self, context):
        paths = context.scene.mc2_map_paths
        try:
            if not all((paths.install, paths.blend, paths.package)):
                raise ValueError("choose source install, saved scene and new mod package")
            import_to_mc2(*(Path(bpy.path.abspath(p)) for p in (paths.install, paths.blend, paths.package)))
        except (ValueError, OSError, NotImplementedError) as exc:
            self.report({"ERROR"}, str(exc))
            return {"CANCELLED"}
        return {"FINISHED"}


class MC2_PT_map(bpy.types.Panel):
    bl_label = "MC2 Mission"
    bl_idname = "MC2_PT_map_roundtrip"
    bl_space_type = "VIEW_3D"
    bl_region_type = "UI"
    bl_category = "MC2"

    def draw(self, context):
        paths = context.scene.mc2_map_paths
        for field in ("install", "mission", "blend", "package"):
            self.layout.prop(paths, field)
        self.layout.operator("mc2.map_export")
        self.layout.operator("mc2.map_import")


classes = (MC2MapPaths, MC2_OT_map_export, MC2_OT_map_import, MC2_PT_map)


def register():
    for cls in classes:
        bpy.utils.register_class(cls)
    bpy.types.Scene.mc2_map_paths = PointerProperty(type=MC2MapPaths)


def unregister():
    del bpy.types.Scene.mc2_map_paths
    for cls in reversed(classes):
        bpy.utils.unregister_class(cls)
