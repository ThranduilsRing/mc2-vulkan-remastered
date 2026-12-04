"""Blender sidebar for exporting an MC2 mission and packaging edits to a saved scene."""

bl_info = {
    "name": "MC2 Mission Round Trip", "author": "MC2", "version": (0, 1, 0),
    "blender": (3, 6, 0), "location": "View3D > Sidebar > MC2", "category": "Import-Export",
}


def register():
    from . import panel
    panel.register()


def unregister():
    from . import panel
    panel.unregister()
