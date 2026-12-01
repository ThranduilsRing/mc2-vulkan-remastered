# One game executable: Mission Editor strategy

The game owns the SDL/Vulkan renderer, camera and input. The MFC Mission Editor
is the behavioral reference; its frame, GameOS copy and render loop are not ports.
All modes reuse the game's terrain/chunk/material path and the shared GuiRuntime.

1. Enter from the main menu or `mc2 --editor -mission <stem>`. Enable shared
   docking before GUI initialization; pause simulation and expose the document's
   selection and undoable transforms/deletion in Inspector and Scene Outliner.
   Use existing camera methods, shared ImGuizmo, and shared graphics controls.
   Connect placements to the game's object lifetime system. Save remains labelled
   “Save (Mission Editor.exe still required)” until loader round trips are proved.
   Keep EditRel building and usable throughout this migration.
2. Port feature groups with parity first. Inventory editor additions since June
   2026 from git history before porting: preserve red patrol/guard routes and
   drawing, team changes, debug views and beauty tuning. Check each against the
   MFC behavior. Groups: height/tile/texture/water tools; object placement,
   stamping/brushes/teams/routes; objectives/triggers/ABL/environment; tacmap.
3. Prove stock FIT/PAK save/load round trips against Mission Editor.exe output.
   The engine-free document already writes these formats; presence of a writer
   alone does not prove game/editor interoperability or complete sidecar coverage.
4. Audit every MFC menu/dialog: port, replace, or obtain owner approval to drop.
5. Consolidate SDL and ImGui capture into one input path.
6. Build editor logic into mc2 on Linux; remove MFC, EditorGameOS,
   EditorGosRender, gameos_editor, Win-only libraries and editor compile splits
   only after parity. Portable document/shell sources remain reusable.
7. Move smoke/gates/deploy/run-editor.bat to the single executable.
8. After parity, add higher-resolution heightmaps and their storage/loader/
   renderer/save support, then undoable smooth/flatten/raise/lower/noise/erosion.

Phase 1 does not claim terrain authoring or full MFC control parity. It must prove
normal game startup, paused editor startup, a document edit reflected in the game
view, docked Inspector activation, Delete/Undo, and a low-angle airfield capture.
