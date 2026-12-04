# In-game editor parity with EditRel

Baseline `86410147b`. **Ported** means the equivalent authoring workflow is available in the game executable. **Partial** means some controls or workflows are available. **Missing** means EditRel still owns that workflow. This is a source audit.

## Tools and workflows

| EditRel feature | Status | In-game coverage or remaining work |
| --- | --- | --- |
| Launcher and existing mission picker | Ported | Main-menu mission editor entry and mission selection. |
| New mission, map generator, empty terrain, size and fractal settings | Missing | The game editor opens an existing mission. |
| Save, Quick Save, Save As and exit | Ported | Saves the document's mission pair, can fork it under a new name and prompts on exit with edits. |
| Import and export height map | Missing | No heightmap file workflow. |
| Undo, redo and history panel | Partial | Undo and redo are available. No history list or jump. |
| Selection, scene outliner and inspector | Partial | Pick and locate individual objects, edit transform and delete. No marquee, multi-edit or slope, altitude and terrain filters. |
| Camera pan, orbit, zoom, orthographic view and mission camera settings | Partial | Perspective navigation and saving current zoom to the document. Orthographic view and other authoring controls are missing. Runtime startup zoom is deferred. |
| Grid and passability | Ported | Both overlays are available. |
| Tactical map and refresh | Missing | No editor tactical-map workflow. |
| Unit and building catalog, asset browser and thumbnails | Missing | Object duplication uses an existing building. There is no catalog chooser. |
| Place, scatter and stamp objects | Partial | Existing buildings can be duplicated. Catalog placement, unit placement, scatter and stamps are missing. |
| Building and unit properties | Partial | Transform and deletion are available. Damage, variant, pilot, squad, colors, repairability and other settings are missing. |
| Object alignment, lances, groups and player defaults | Missing | No authoring controls. |
| Building links, unlink, damage and repair brushes | Missing | No equivalent tools. |
| Mine and drop-zone brushes | Missing | No equivalent tools. |
| Navigation markers, waypoint layers, patrol routes and AI/Brain/Orders | Missing | No navigation or order authoring. |
| Terrain raise, lower and base tile paint | Ported | Brush edits use document undo and mission save. |
| Flatten, assign elevation, drag smoothing, amplitude, refractalize | Missing | No equivalent brushes or operations. |
| Road, rough, runway, bridge and damaged overlay brushes | Missing | No overlay picker or paint mode. |
| Base, detail and water textures, tiling and burn-in reload | Missing | No equivalent authoring tools. |
| Forest creation and list editing, foliage generate, regenerate, clear and toggle | Missing | No equivalent authoring tools. |
| Mission settings, briefing, results text and multiplayer settings | Missing | No equivalent authoring panels. |
| Team objectives, summaries, templates and payloads | Partial | Add/delete and edit objective fields and conditions, retarget objects and pick area centers. Templates, ordering, resource text, presentation models and action authoring remain. |
| Campaign editor, groups, mission entries and summary | Missing | No campaign authoring UI. |
| Lighting, sun, ambient, fog, water, sky 1–21 and time of day | Missing | Graphics Options exposes runtime visual settings. There are no mission authoring controls for these values or the time-of-day sidecar. |
| Mod Project, dependency picker, package build and publishing | Missing | Can load and save within the active mod. No project or packaging workflow. |
| Playtest launch, stop, results, telemetry and gameplay debugger | Partial | The game can load the edited mission through its regular mission flow. EditRel's playtest controls and diagnostics are missing. |
| Mission checklist and validation | Missing | Document commands validate individual edits. No checklist or mission-wide report. |
| Command palette, editor task status, debug view and watchdog | Partial | There are local status messages and an editor Debug panel. No palette or equivalent EditRel task and watchdog UI. |

## MFC resource dialogs

Resource identifiers are from `editor/resource.rc`. Native file pickers are included with their calling workflows above.

| Dialog | Status | In-game equivalent |
| --- | --- | --- |
| `IDD_FILEOPEN`, `IDD_MISSION_PICKER` | Ported | Mission selection. |
| `IDD_NEW_SINGLEPLAYER` | Partial | Mission selection is available. EditRel launcher actions such as starting a new map remain. |
| `IDR_EDITOR_MENU` (dialog and menu), `IDR_POPUP` | Partial | Tools, Object and Inspector provide a subset of the commands. |
| `MBOK` | Partial | Editor status and confirmation dialogs cover current workflows. |
| `IDD_HEIGHT_DLG`, `IDD_VALUE`, `IDD_FRACTAL`, `IDD_MAPSIZE` | Missing | Map height, assign-height, fractal and size dialogs. |
| `IDD_LIGHT`, `IDD_TERRAINS`, `IDD_WAVES`, `IDD_FOG`, `IDD_TILING_FACTORS_DIALOG` | Missing | Light, base texture, water, fog and texture tiling dialogs. |
| `IDD_OBJECTIVES`, `IDD_OBJECTIVE` | Partial | Team objective and condition authoring. |
| `IDD_TARGET_AREA`, `IDD_POINTER_SELECT_OBJECT` | Partial | Map center pick and selected-object retargeting for supported conditions. |
| `IDD_OBJECTIVE_TEMPLATE` | Missing | Objective template selection. |
| `IDD_FLAG_IS_SET_DIALOG` | Partial | Supported condition fields can be edited inline. |
| `IDD_VIEW_CONDITION_OR_ACTION` | Partial | Condition trees are shown. Action details remain. |
| `IDD_TEXT_MESSAGE`, `IDD_USER_TEXT_EDIT_DIALOG`, `IDD_RESOURCE_STRING_SELECTION` | Partial | Some plain text fields are inline. Message actions, dedicated text and resource-string selection remain. |
| `IDD_BUILDINGSETTINGS`, `IDD_UNITSETTINGS` | Partial | Inspector transforms. Settings listed above remain. |
| `IDD_CHOOSE_UNIT`, `IDD_CHOOSE_BUILDING` | Missing | No catalog chooser at this baseline. |
| `IDD_TACMAP` | Missing | Tactical map. |
| `IDD_MISSION_SETTINGS`, `IDD_PLAYER_SETTINGS` | Missing | Mission configuration and per-player defaults. |
| `IDD_CAMPAIGN`, `IDD_GROUP`, `IDD_MISSION_DIALOG` | Missing | Campaign structure, campaign groups and campaign mission properties. |
| `IDD_SELECT_TERRAIN_TYPE`, `IDD_SELECT_SLOPE_DIALOG` | Missing | Terrain-type and slope selection. The paint palette is a separate workflow. |
| `IDD_FOREST_DLG`, `IDD_FOREST_LIST` | Missing | Forest parameters and forest instance list. |

## Porting order

Catalog-based placement and object properties come first, followed by lances and alignment, navigation and patrol authoring, mission and briefing settings, and lighting and time-of-day. The tables continue to distinguish the starting coverage from work landed below.

The in-game Place Tool adds searchable catalog selection, player and variant defaults, and placement on terrain. It uses the shared placement policy and mission document. Asset thumbnails, scatter, stamps and the remaining property fields stay on the backlog.

The Inspector adds alignment for units and alignable buildings, with neutral alignment available for buildings. It writes the mission document and reloads the edited scene after a team change. Lance and group authoring and player defaults remain.

The Inspector's Object Properties controls author damage, catalog type within the same family and runtime class, unit variant, warrior profile, squad number, paint colors, and self-repair. Type changes keep the placement and reset the variant for units. Warrior profile changes apply to the shared warrior record when multiple parts reference it. Squad number and self-repair are mission authoring fields used by EditRel. Cross-family type changes and multi-object editing remain open.

Units can be assigned to a lance under their existing commander. An assignment fills the first free mate slot and can create the next consecutive lance. The editor retains other units' mate slots and carries resolved objective references along when a unit changes lance.

The catalog places navigation markers, and the Inspector edits their activation radius. The Patrol Path controls place and display a unit's waypoints, reorder or remove points, and set stance and looping.

Mission Settings edits title, briefing and results text, their resource string IDs, mission limits, author and media fields, and multiplayer defaults. Player defaults, the broader AI and Brain tools, and lighting and time of day remain.
