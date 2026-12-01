# Toy scene skeleton

`mc2_toy_scene` is a default-build developer target, with no install rule or
release ZIP entry. It owns an SDL3 window and the existing `mc2_tool_vk` Vulkan
device/swapchain/ImGui shell. It does not link the game, simulation, or GameOS.
Its orbit view supports 1–90 degree elevation independently of the game camera.
The sun and camera are passed to `ToySceneHost::draw`; no scene consumes them yet.

Stub inventory (TODO identifiers refer to the big62 study's ranked findings):

| Boundary | Current stub | Follow-up |
| --- | --- | --- |
| `load(Terrain)` P0 | false, no terrain | big62-standalone-a P1 scene host: decode a stock mission patch |
| `load(Mech)` P1 | false, no TGL | same finding: isolated appearance registration |
| `load(Prop)` P2 | false, no prop | same finding: production static geometry registration |
| `load(Water)` P3 | false, no water | same finding: production water resources and pass order |
| `draw(SceneView)` | no-op | big62-modules P1.3: inject Vulkan submission binding |
| `reloadShaders()` | explicit unsupported status | big62-standalone-a P0: validate complete variant group before swapping |

No sim dependencies are dragged into this target, so no dummy Mission,
ObjectManager, objectives, teams, save state, networking or tick globals exist.
The interface is the insertion point for a future production scene host.
`--headless --frames 3 --screenshot <path.png>` requests a hidden Vulkan window
and shell capture without an install. It still needs SDL/Vulkan and a display
surface. `startup_shell_ms` measures the first submitted shell frame only;
`scene_ready=false` prevents interpreting it as complete mission startup time.
