# Ray tracing uses catalogue for MC2 Vulkan (2026-11-27)

Read-only pre-work. Repo `A:/Games/mc2-main`, branch `claude/play-1113` (0327316de). Owner hardware: RX 7900 XTX (RDNA3), driver 26.11.2, Vulkan only.
Nothing was built or run. Every cost number below is an ESTIMATE from public RDNA3 behavior and our measured TLAS/BLAS numbers; none is measured on MC2 except where marked "measured".

**Measured 2026-11-28 (rt-tlas-diet-1, base 84b78688f, RX 7900 XTX, smoke-lite and 1080p A/B captures):**
- Sun-eligible props: mc2_01 276 of 276, mc2_10 620 of 622 (the 11-26 figures of 124/276 and 187/622 are stale; only 2 untextured-packet props stay 0x01-only). Sway trees are already removed before the TLAS.
- The sun ray now traces a static fast-trace TLAS (mask 0x04, rebuilt on prop membership change only) and a movers-only TLAS (mask 0x02, rebuilt per frame: 3 to 10 instances). `RT.TLAS.Build` per frame: mc2_01 0.045 to 0.014 ms, mc2_10 about 0.055 to 0.024 ms; `RT.BLAS.Build` unchanged (0.012-0.025 ms). Shadows pixel-identical (FLIP 0.0000) at mc2_01 owner low-wide, mc2_10 top and oblique, and a low-angle mech-focus pose.
- Per-frame TLAS cost no longer scales with static instance count (it was 276-620 instances copied and rebuilt per frame).

Inputs: `rt-accel-structure-research-1127.md` (what we build), `raster-frontier-research-1127.md` (overlap), `A:/Games/mc2-ops/studies/external-rt-ranking-1120.txt` (owner-pasted ranking), `GameOS/gameos/vk_rt_scene.h`, `shaders/vulkan/include/rt_sun_shadow.glsl`, `docs/rt-scene-contract.md`.

## 0. Ground rules for reading this catalogue

**What exists today (facts from the repo):**
- One consumer: `Consumer::SunShadows` (plus `SelfTest`). Inline `rayQueryEXT`, `TerminateOnFirstHit`, tMax 512, instance mask 0x0E (mover 0x02 + opaque prop set 0x04 + alpha-cut set 0x08, `rt-alpha-set-1`).
- Static props: one BLAS per prop type, fast-trace, 257-476 instances. Two disjoint instance-mask sets: every geometry OPAQUE (0x04) and the alpha-cut set (0x08: a type with NON-OPAQUE mixed triangles), the only one that returns candidates to the shader alpha loop (`sunCutoutKeeps`).
- Mechs and vehicles: one refit BLAS per actor, refit every drawn frame, rebuild every 120 refits. Measured `RT.TLAS.Build` 0.089 ms + `RT.BLAS.Build` 0.019 ms.
- NOT in the acceleration structure: trees (sway), terrain (tiles exist in code but `terrain_tiles=0`), water, vegetation cards, decals, overlays.
- Mover material rows are untextured (no albedo), so movers answer visibility only, not shading. Hit shading needs material rows for movers.
- Called from 7 raster fragment shaders, so overdraw multiplies rays.

**Hardware limits that shape everything (XTX):**
- Inline ray query: yes. RT pipelines: yes, with `VK_EXT_ray_tracing_invocation_reorder` (SER) and `VK_KHR_ray_tracing_position_fetch` exposed.
- No hardware OMM, no MLAS (RDNA4 only), no NV cluster/partitioned AS.
- RDNA3 does box/triangle tests in hardware but traversal runs in shader code, so divergent secondary rays (reflections, GI) are expensive; coherent shadow rays toward one direction (sun) are cheap.
- Rule of thumb used for estimates: coherent shadow ray about 0.3-1 Grays/s effective on this scene class; incoherent hit-and-shade ray several times more costly. At 4K (8.3 M pixels) one ray per pixel is therefore roughly 0.3-1.0 ms for shadow-class rays and 1.5-4 ms for incoherent shading rays. These are rough.

**Owner policy filters applied to every row:**
- Perf first: under 1 ms CPU and under 1 ms GPU. Anything above about 0.3 ms GPU needs a render-scale or per-pixel-ray-reuse story.
- Never trade looks: a feature cannot ship as a degraded approximation to save cost; it ships fully or waits.
- Temporal accumulation only with no visible ghosting; mechs NEVER temporal. So any denoiser that accumulates over frames is banned on mechs and on anything that moves quickly under a swinging camera. Spatial-only denoise and "ray per pixel, no history" are policy-safe.
- Heavy visuals ship ON plus a player option (on/off, high/low), not an `MC2_*` gate.
- Camera is NOT top-down: 360 deg azimuth, 10-90 deg elevation, low-angle cinematic. At 10-20 deg, view rays and sun rays travel long distances across terrain and props, so horizon-distance ray lengths and terrain-in-the-AS matter more than a top-down game would need. Reflection and GI features must be judged at low angles.

**Prerequisites key (used in every row):**
- **TD** = `rt-tlas-diet-1` (drop dead instances, static fast-trace TLAS plus small mover TLAS).
- **CC** = `rt-cutout-classify-1` (software opacity micromaps: split cutout triangles into opaque/transparent/mixed).
- **TT** = terrain tiles in the acceleration structure (build once at load, fast-trace, about 30-45 MB estimated).
- **SB** = tree sway BLAS buckets (K sway-phase BLAS variants per tree type) or per-instance refit.
- **MM** = mover material rows with albedo/normal/emissive (needed whenever a ray result is shaded rather than just tested).
- **LL** = a light list into the ray shader (the existing prism light grid, `light_lists.comp.slang`, is reusable).
- **RGP** = measured per-pass ray attribution first (orchestrator weekly RGP slot).

**Tier meaning:** next = start within the next lane wave; later = after the next-tier items land and perf headroom is measured; someday = real value but large or gated by hardware; no = recommend against.

---

## 1. Shadows

### 1.1 Sun shadows: props (SHIPPING, extend coverage)
- **In MC2:** props and buildings cast exact sun shadows onto terrain, water, mechs and other props, including cutout fences and quonset windows.
- **Geometry:** prop BLASes (have). Gap: 53-71% of prop instances carry only mask 0x01 and cannot cast (`sunPropEligible` fails). Question open: should they cast.
- **Query:** inline ray query, TerminateOnFirstHit. AMD fine.
- **Cost:** measured 0.09 ms TLAS build; ray cost unattributed (RGP needed).
- **Prereq:** TD, CC, RGP.
- **Temporal/denoise:** none. Hard shadow edge, no accumulation.
- **Tier:** next (the TD/CC lanes plus the eligibility audit).

### 1.2 Sun shadows: mechs and vehicles (SHIPPING; verify receiver coverage)
- **In MC2:** mechs cast sun shadows on the world via refit BLAS (mask 0x02). Mech self-shadowing (arm over torso, legs on ground) is the visible gap; the raster mover map handles the rest with PCSS.
- **Geometry:** per-actor refit BLAS (have). Self-shadow needs the actor's own BLAS in the query, with a ray-origin bias that avoids self-hit acne.
- **Query:** inline. AMD fine.
- **Cost:** estimate +0.05-0.15 ms if mech receivers are added to the per-pixel path; BLAS cost already paid.
- **Prereq:** none for visibility; TD helps scale to tens of mechs.
- **Temporal:** none. Mechs never temporal, and this needs none.
- **Tier:** later (check first whether raster mover-map PCSS already looks right; RT only if self-shadow is visibly weak).

### 1.3 Sun shadows: trees
- **In MC2:** dense trees cast sun shadows today only through raster; RT shadows skip them, so a tree and a building can disagree at their overlap.
- **Geometry:** tree BLASes with sway. Options: K sway-phase BLAS buckets per type (approximate vs raster sway; owner call), or per-instance refit (exact, cost scales with instances), or static un-swayed BLAS (shadow mismatches sway by a few units).
- **Query:** inline, with a cutout alpha loop; leaf cards are mostly mixed triangles so CC helps little on cards and a lot on trunks.
- **Cost:** estimate 0.1-0.4 ms GPU extra for rays hitting card geometry; AS build 0.2-1 ms for 5-20k instances without TD (this is the TLAS scaling problem in the accel research).
- **Prereq:** TD (mandatory, static trees must not enter the per-frame TLAS), CC, SB.
- **Temporal:** none needed. Hard-shadow noise on leaf cards can flicker when the sway phase quantizes; mitigate by sampling sway phase continuously.
- **Tier:** later (needs TD, CC, SB all landed; large looks payoff in forests).

### 1.4 Terrain self-shadow and terrain-cast shadows (hills, cliffs, ridgelines)
- **In MC2:** a ridge at low sun shadows the valley, and cliffs shadow the base. Today this is a baked world-space shadow mask (terrain cone march, PCSS, BC4) in compute. At 10-20 deg camera and low sun the bake is the look-defining feature.
- **Geometry:** terrain tiles (one BLAS per 2048-unit tile, tile contract already defined). Needed in the same TLAS as props so props shadow behind ridges correctly.
- **Query:** inline. Heightfield BLAS is a bad fit for ray-march-style shortcuts but fine for hardware triangles.
- **Cost:** estimate 0.1-0.3 ms extra per frame if done live; however the existing bake is static. RT would only matter for dynamic terrain (craters, destroyed bridges) or to retire the bake.
- **Prereq:** TT, TD (terrain is static so goes in the static TLAS).
- **Temporal:** none.
- **Tier:** someday. The bake already gives this for static terrain at near-zero per-frame cost. Revisit only if terrain deformation ships or if a load-time RT bake (section 12) replaces the compute bake.

### 1.5 Local-light shadows: headlights and spotlights (night missions)
- **In MC2:** a mech headlight or searchlight beam stops at walls, buildings throw long shadows across night terrain, and a unit walking through a beam casts a silhouette. Today moving headlamp shadow tiles omit static-world casters (per the 11-20 external review); this is the most visible RT-shaped gap at night.
- **Geometry:** props (have), movers (have), terrain (TT, for beams grazing slopes), trees (SB for forest levels).
- **Query:** inline, one ray per pixel per influencing light, but lights are sparse (selected per tile, the 8-shadow-tile policy generalises to "nearest N shadowed lights").
- **Cost:** estimate 0.15-0.5 ms at 4K for 4-8 shadowed lights in a night scene, scaling with lights touching the pixel (light grid gives the count). Coherent rays toward a point source, so cheap per ray.
- **Prereq:** TD (so lights see movers cheaply), LL, CC (fences and windows), TT for slope accuracy.
- **Temporal:** none required; hard edge or a small stratified penumbra (1 ray per light, jittered cone sampling needs spatial blur only). Avoid temporal accumulation: moving beams would ghost.
- **Tier:** next (the external ranking's number 1, and the foundation reuses the sun shadow shader).

### 1.6 Local-light shadows: muzzle flashes, explosions, burning wrecks (omnidirectional, brief)
- **In MC2:** a PPC bolt or missile blast lights buildings around it, and light spills around obstructions instead of through walls. A burning wreck makes a long-lived orange point light that flickers.
- **Geometry:** props and movers; terrain (TT) for ground-level blasts; wrecks need their post-destruction geometry in the AS (destroyed mech BLAS persists).
- **Query:** inline. Omnidirectional lights have no cone to select against, so there is no raster shadow-atlas path today; RT is the natural method.
- **Cost:** estimate 0.05-0.3 ms depending on simultaneous flashes; flashes live 100-500 ms so cost is bursty. Cap shadowed flashes at 4 to 8 by screen contribution.
- **Prereq:** TD, LL, TT; budget policy (which lights are shadowed).
- **Temporal:** none; short-lived lights make temporal pointless and risky.
- **Tier:** next, bundled with 1.5 (same shader, different light source).

### 1.7 Soft area shadows (penumbra for sun disc, area lights)
- **In MC2:** shadow edges soften with distance from the caster, which sells scale at low-angle cinematic views (a long building shadow with a sharp base and a soft tip).
- **Geometry:** same as hard shadows.
- **Query:** inline, N rays per pixel across the sun disc (about 0.5 deg) or an area light.
- **Cost:** estimate 2-4 rays per pixel is 0.6-3 ms at 4K, which breaks budget. Cheaper: one ray per pixel with blue-noise jitter plus a spatial-only bilateral filter. A hybrid is better: keep the existing PCSS from the mover/static mask for penumbra width, and use one RT ray only to confirm occluder presence.
- **Prereq:** TD, RGP (to learn ray cost first).
- **Temporal risk: HIGH.** Stochastic 1-ray soft shadows need temporal accumulation to look clean; accumulation ghosts on moving mechs and on camera orbits, which violates policy. Spatial-only denoise looks noisy at low ray counts. Treat as policy-blocked unless a spatial-only solution passes review.
- **Tier:** someday (use the existing PCSS in raster instead).

### 1.8 Contact shadows (feet, legs, chassis, rubble, building bases)
- **In MC2:** grounding at the foot of a mech and where props meet terrain; today the raster has a mover contact-shadow knob and no screen-space sun contact shadows.
- **Geometry:** props, movers, terrain (TT; the receiver is terrain).
- **Query:** inline, very short ray (about 0.5-3 world units) toward the sun, TerminateOnFirstHit. Short rays terminate fast, cheap.
- **Cost:** estimate 0.1-0.25 ms at 4K.
- **Prereq:** TD; TT only if terrain is a caster (otherwise terrain receivers use the bake).
- **Temporal:** none (hard short ray). Aliasing at silhouettes controlled by ray bias plus a one-tap blur at most.
- **Tier:** next. Cheapest visible win in the RT family, and screen-space contact shadows cannot see off-screen casters or work at all at low-angle views where the occluder is behind the receiver in depth.

---

## 2. Reflections

### 2.1 Water reflections (mech, building and sky reflection on lakes and rivers)
- **In MC2:** a mech standing in shallow water shows its reflection, shorelines mirror. Water today is a receiver only; reflections come from sky/probe, not from real geometry.
- **Geometry:** props, movers (need MM for shaded hits), terrain (TT, for shoreline and banks), trees (SB; without them forests vanish from the reflection and the water looks wrong at low angles).
- **Query:** RT pipeline preferred (hit shader shades the surface; SER available) or inline with a lightweight in-fragment shade. Incoherent due to wave normals. Position fetch gives triangle normals for hit shading.
- **Cost:** estimate 1-3 ms at 4K full-rate, only on water pixels (typically 10-30% of the screen on water maps), so about 0.3-1 ms on water maps and zero on dry maps. Half-rate reflection plus bilateral upsample is a looks cut; owner-decides.
- **Prereq:** TD, TT, MM, SB; hit shading needs albedo/lighting lookups (an RT material path that reads the prop texture arrays; `uPropTex[]` bindless exists).
- **Temporal risk: MEDIUM-HIGH.** Reflection noise from wave-normal jitter needs filtering. Temporal accumulation on water is explicitly permitted by policy ("water may blend temporally") but a mech's reflection moves, so reprojection must reject motion. Spatial-only is safe.
- **Tier:** later. Visually the biggest showcase but expensive, and screen-space reflection fallback does not exist in the engine, so there is no cheap baseline to improve on.

### 2.2 Wet ground and puddles (after rain, shorelines, oil)
- **In MC2:** puddles on terrain mirror the sky and nearby mechs; wet roads glossy.
- **Geometry:** same as water reflections; puddles also need a puddle mask in the terrain material (raster side).
- **Query:** as 2.1, restricted to puddle pixels (small screen fraction, so cheaper than water).
- **Cost:** estimate 0.1-0.5 ms depending on puddle coverage.
- **Prereq:** same as 2.1 plus a puddle/wetness mask (raster work). Share infrastructure with 2.1.
- **Temporal:** same caution as 2.1.
- **Tier:** someday (ride on 2.1; needs a weather/wetness system that does not exist).

### 2.3 Mech metal and glass (cockpit glass, polished armor)
- **In MC2:** close inspection and cinematic cameras show reflections on glossy armor and cockpit canopies.
- **Geometry:** whole scene; mechs reflect terrain and neighbors.
- **Query:** RT pipeline, rays from mech pixels only (a small screen fraction).
- **Cost:** estimate 0.1-0.4 ms at gameplay zoom (mechs cover little screen), up to 1 ms in a close-up.
- **Prereq:** TD, TT, MM, SB (low priority for a short reflection distance).
- **Temporal: BANNED on mechs.** Mechs never temporal. Must be a spatial-only or fully noise-free result: one clean reflection ray with roughness-limited cone, no history. Rough metal needs several rays or a filtered environment fallback.
- **Tier:** someday.

### 2.4 Window glass on buildings
- **In MC2:** building windows show sky and neighbors; cutout windows in props currently only alpha-test.
- **Geometry:** props with glass flagged; needs a material class "glass" in the material rows.
- **Query:** RT pipeline with transmit-or-reflect decision; inline possible with a fixed-bounce loop.
- **Cost:** estimate 0.1-0.3 ms.
- **Prereq:** TD, CC (separates glass from opaque), a material flag in the content pipeline (art asks).
- **Temporal:** avoidable.
- **Tier:** someday; the content does not mark glass today.

### 2.5 Sky and environment reflection occlusion
- **In MC2:** glossy surfaces stop reflecting bright sky where a building or tree is in the way (specular occlusion).
- **Geometry:** props, trees, terrain.
- **Query:** inline, 1 ray along the reflection vector, visibility only (not shading), TerminateOnFirstHit. Far cheaper than full reflections.
- **Cost:** estimate 0.15-0.4 ms at 4K on glossy pixels.
- **Prereq:** TD, TT (cliffs), SB.
- **Temporal:** none.
- **Tier:** later (cheap half of reflections; consider before 2.1 as a first step).

---

## 3. Ambient occlusion, GI, sky visibility

### 3.1 Cached sky visibility / directional AO (probes or per-vertex/per-texel bake)
- **In MC2:** buildings, cliffs, forests and units sit properly inside ambient light; dense forests and alleys darken. The raster report lists "no AO of any kind" as the biggest lighting-layer gap.
- **Geometry:** static scene: props, terrain (TT mandatory), trees (static pose acceptable for ambient).
- **Query:** compute shader with inline ray queries, run at load or incrementally (a world-space grid or terrain-texel cache), not per pixel per frame.
- **Cost:** estimate load-time bake 0.5-3 s one-time; refresh when props die or spawn: about 0.05-0.2 ms amortised per frame. Per-frame consumption is a texture fetch, so near free.
- **Prereq:** TT, TD (static TLAS), CC (so fences and canopies are not solid). Does not need SB if trees use their static pose.
- **Temporal:** none at runtime; the cache amortises over frames but is not a screen-space history, so no ghosting. Moving mechs are not in the cache (they use probes or contact shadows).
- **Tier:** next. The strongest cost-to-looks ratio, and the external ranking puts it second.

### 3.2 Screen-space-free AO on mechs and movers (dynamic occlusion)
- **In MC2:** a mech standing next to a wall gets darker on the wall side; legs near terrain get grounded.
- **Geometry:** all, with movers included.
- **Query:** inline, 1-4 short hemisphere rays per pixel.
- **Cost:** estimate 0.3-1 ms at 4K for 2 rays per pixel on mech pixels only (small screen fraction, so under 0.2 ms at gameplay zoom).
- **Prereq:** TD, MM not needed (visibility only).
- **Temporal: BANNED on mechs.** Needs a spatial-only filter; with 1-2 rays per pixel noise is visible. Use only if a clean spatial solution is proven; else rely on 1.8 contact shadows plus baked probes.
- **Tier:** someday.

### 3.3 Probe-based diffuse GI (DDGI-style bounce light)
- **In MC2:** red-rock canyon bounce, industrial sodium light spilling off walls, emissive surroundings (lava, burning buildings) tint nearby mechs.
- **Geometry:** whole scene with material albedo and lighting (shaded hits), so MM and an RT material path are mandatory.
- **Query:** RT pipeline for probes (rays per probe, SER helps), probes updated incrementally over frames.
- **Cost:** estimate 0.5-1.5 ms per frame at 8-16 rays per probe on a coarse world grid; amortised update trades latency.
- **Prereq:** TD, TT, CC, MM, SB (partial), probe volume system (new).
- **Temporal: probe update IS temporal** (hysteresis blend). Risk: lights that change fast (explosions) lag by a few frames, and mechs moving through probe space can leave brief lighting trails. Probe lag is not screen-space ghosting, but a bright moving emitter will visibly trail. Need an exclusion for mechs and fast emitters (apply analytic local lights there instead).
- **Tier:** someday (highest looks ceiling in the long run, largest implementation cost; wait for neural/path-trace direction decisions).

### 3.4 Dynamic emissive GI (burning wrecks, lava, plasma)
- **In MC2:** a burning wreck tints nearby terrain and mechs with orange bounce.
- **Geometry/query:** a subset of 3.3 with analytic emissive sources, or the cheaper local light with shadows (1.6).
- **Cost/tier:** covered by 1.6 (local light with RT shadow) at a fraction of the cost; no separate GI needed.
- **Tier:** no (use 1.6).

---

## 4. Foliage translucency

### 4.1 Tree and vegetation light transmission (backlit leaves)
- **In MC2:** at a low-angle camera looking toward the sun through a forest, leaves glow green-gold; thin tree cards transmit light.
- **Geometry:** trees and vegetation cards in the AS (SB); needs thickness or a transmission term.
- **Query:** inline, a shadow ray from the leaf toward the sun measures how much canopy lies in front (a "thickness" estimate), driving a transmission term. Same ray as a tree shadow.
- **Cost:** estimate 0.05-0.2 ms extra once tree shadows (1.3) exist, since it reuses the visibility result; the lighting model change is raster side.
- **Prereq:** 1.3 (TD, CC, SB).
- **Temporal:** none.
- **Tier:** later (rides on 1.3).

### 4.2 Canopy shadow dappling on ground and mechs
- **In MC2:** moving shadow patches under trees as the camera rotates; light shafts break up on mechs walking under trees.
- **Geometry/query:** same as 1.3.
- **Cost/tier:** same as 1.3; appears automatically when tree shadows ship with leaf-card alpha.
- **Tier:** later (bundled with 1.3).

---

## 5. Emissive and weapon lighting, beams and lasers

### 5.1 Emissive light from weapons (shadowed)
- **In MC2:** laser beams, PPC bolts and flamer streams light the world as they travel. Today they use unshadowed analytic lights or fakes (cone glow).
- **Geometry:** props, movers, TT for ground splash.
- **Query:** inline shadow ray from the pixel to the light (same as 1.6), but the lights are lines or short capsules, so sample one point per pixel along the segment.
- **Cost:** estimate 0.05-0.2 ms for up to 4 simultaneous beams.
- **Prereq:** TD, LL, a capsule light type in the light list.
- **Temporal:** none.
- **Tier:** later (bundle with 1.6 when capsule lights exist).

### 5.2 Beam and laser hit tests / occlusion (gameplay visuals)
- **In MC2:** a laser stops at the first thing it hits (building, mech, terrain), with the impact flash at the right place; beams do not pass through walls. The sim already decides hits with CPU geometry; the render needs the same endpoint for the visual.
- **Geometry:** props, movers, terrain, trees.
- **Query:** inline from compute, one ray per active beam, a handful per frame, read back or consumed on GPU.
- **Cost:** negligible GPU (microseconds); CPU readback adds 1 frame latency, so keep the sim authoritative and use the RT result only for VFX endpoint snapping.
- **Prereq:** TD, TT, a small "visual query" API in `vk_rt_scene`.
- **Temporal:** none.
- **Tier:** later. Risk is sim/render disagreement (visual endpoint differs from sim hit); the sim stays authoritative, so low value over the current CPU result.

---

## 6. Refraction

### 6.1 Water refraction (see through shallow water, bed distortion)
- **In MC2:** shallow water shows the riverbed bent by waves, mechs' legs distorted below the surface.
- **Geometry:** the underwater scene (bed terrain TT, props, movers).
- **Query:** pipeline or inline, one transmitted ray per water pixel.
- **Cost:** estimate 0.5-2 ms at 4K on water pixels; the raster already does screen-space refraction of the color buffer, which is nearly free and looks good for shallow water.
- **Prereq:** TD, TT, MM.
- **Temporal:** MEDIUM risk, same as 2.1.
- **Tier:** no (screen-space refraction covers the looks; RT adds cost for tiny gain).

### 6.2 Heat haze (engine exhaust, flamer, burning wrecks)
- **In MC2:** shimmer above hot surfaces.
- **Geometry/query:** none; this is a screen-space distortion with a mask. RT contributes nothing.
- **Tier:** no.

---

## 7. Caustics

### 7.1 Water caustics on the bed and shoreline
- **In MC2:** moving light patterns under shallow water. The terrain shader already has a caustics term (per the raster report, terrain_tier1.frag), which is procedural.
- **Geometry/query:** a real version needs photon-style forward tracing from the sun through the wave height field onto the bed; heavy.
- **Cost:** estimate 0.5-2 ms.
- **Prereq:** TT, water mesh in the AS (does not exist), wave field.
- **Temporal:** HIGH (needs accumulation).
- **Tier:** no (procedural caustics already read as caustics; RT version violates both budget and temporal policy).

---

## 8. Gameplay on the GPU

General caveat for all of section 8: the simulation is CPU-authoritative and deterministic (replays, multiplayer-style lockstep, save games). Anything the sim depends on must not come from GPU RT, whose float results differ across drivers and frames. GPU RT is a valid source only for presentation (fog-of-war tint, minimap shading, VFX endpoints, audio hints) or for non-deterministic debug tools.

### 8.1 Line of sight and sensor queries (does unit A see B)
- **In MC2:** sensor ranges, line-of-sight for weapon firing, detection through hills and buildings.
- **Geometry:** terrain (TT), props, trees (treat as opaque blockers or semi-transparent), movers (optional; mechs rarely block LOS).
- **Query:** inline in compute, batched rays (unit pairs), results read back.
- **Cost:** GPU trivial (100k rays under 0.1 ms); readback latency 1-2 frames; synchronisation cost on the CPU side could outweigh the gain.
- **Prereq:** TT, TD; a batched query API with fences.
- **Determinism risk: HIGH.** The sim already has a heightfield LOS; GPU result would diverge. Not suitable for sim.
- **Tier:** no for the sim. Possible for a "preview" LOS overlay (see 8.5).

### 8.2 Picking (mouse-over / click select)
- **In MC2:** selecting a mech or building under the cursor, including the building's real silhouette instead of a rect.
- **Geometry:** movers, props.
- **Query:** one inline ray per click, CPU readback.
- **Cost:** microseconds GPU; 1-2 frame latency vs immediate CPU pick. The existing pick is rect-based by design (`findMoverByMouse`), tuned for RTS feel.
- **Prereq:** TD, MM not needed.
- **Tier:** no. CPU picking is instant, deterministic and sufficient; per-pixel hit buys little.

### 8.3 Projectile and artillery hit tests
- **In MC2:** ballistic shells and missiles collide with real geometry, impacts land on the true surface.
- **Geometry:** all.
- **Query:** compute, batched.
- **Cost:** trivial.
- **Determinism risk: HIGH.** Hit results drive damage (sim state).
- **Tier:** no for sim; visual-only impact decal placement could use it (tier someday).

### 8.4 Cover and path analysis (where is cover from direction X)
- **In MC2:** AI and player hints: cover quality at a position against a threat direction; path danger maps.
- **Geometry:** terrain, props.
- **Query:** compute batch, thousands of rays at mission load or on map change; offline-style.
- **Cost:** load time under 1 s for a 128-cell map; zero per-frame.
- **Determinism:** run at load into a cached grid and store it in sim data (or save it), which then stays deterministic if every machine computes the same result; floats differ across GPUs, so cache the result in the mission file or run the CPU version in the sim.
- **Prereq:** TT, TD.
- **Tier:** someday (AI design decision first).

### 8.5 Fog of war and minimap visibility
- **In MC2:** the minimap and main view shade areas not currently seen; "seen" is derived from sensor range plus LOS.
- **Geometry:** terrain, props.
- **Query:** compute, per-cell rays from each viewer into a visibility texture; presentation only.
- **Cost:** estimate 0.05-0.3 ms depending on viewers (tens) and grid resolution (256x256 cells); trivial against 1 ms.
- **Determinism:** only if the sim keeps its own seen flags; the GPU map would be visual shading only. Mismatch between shown and actual visibility would mislead the player, so this is risky as a gameplay signal.
- **Tier:** someday.

### 8.6 AI visibility queries at scale
- **In MC2:** many AI units each checking many targets per second. The sim does this on CPU with a LOS cache.
- **Geometry/query:** as 8.1.
- **Cost/determinism:** as 8.1.
- **Tier:** no (determinism and readback latency; CPU LOS is adequate at mission scale of tens of units).

### 8.7 Audio occlusion
- **In MC2:** explosions behind a hill or building sound muffled; footsteps of occluded mechs filtered.
- **Geometry:** terrain, props.
- **Query:** a few rays per active sound source from compute or CPU; low frequency (10-20 Hz), tens of sources.
- **Cost:** negligible GPU; readback latency irrelevant for audio.
- **Determinism:** audio is not sim state, so GPU nondeterminism is harmless.
- **Prereq:** TT, TD, a readback path plus an audio-engine hook (sound system change).
- **Tier:** someday. Best gameplay-adjacent use of RT since determinism is moot, but requires audio engine work.

---

## 9. Editor and dev tools

### 9.1 Bake previews (lighting, AO, shadows in the editor)
- **In MC2:** the mission editor shows the final shadows/AO/sky visibility live as props move, replacing blind guessing.
- **Geometry:** whole scene including editor-placed props; AS rebuild on edit (TD static TLAS rebuild on membership change already happens).
- **Query:** inline.
- **Cost:** irrelevant (editor, not shipped path), but must not regress game frame cost.
- **Prereq:** 3.1, 1.4 (same infrastructure), editor links the RT scene (editor recently fixed `gos_WindowInBackground` link, so the plumbing exists).
- **Temporal:** accumulation is fine in an editor (no gameplay).
- **Tier:** later.

### 9.2 Debug views (ray heat maps, hit visualisation, AS bounds, mask visualisation)
- **In MC2:** per-pixel overlays showing traversal cost, which instances are in the AS, which props are casters (directly answers the 0x01-only question), shadow-ray hit instance IDs.
- **Geometry/query:** the existing diagnostics (`rt_scene_probe`, `rt_smoke`) already return hit info.
- **Cost:** debug only.
- **Prereq:** none; extend `rt_scene_probe`.
- **Tier:** next (small, high leverage: it answers the eligibility question that blocks TD, and it gives the RGP-free ray cost attribution via ray-count heat maps).

---

## 10. Load-time baking

### 10.1 Static shadow mask and sun visibility bake (replace or validate the compute cone-march bake)
- **In MC2:** the world-space baked sun shadow mask for static props/terrain at mission load; today a compute cone march plus PCSS resolve.
- **Geometry:** terrain (TT), props, trees (static pose).
- **Query:** inline from compute, many rays per texel.
- **Cost:** load time 0.2-2 s estimate; zero runtime cost beyond what the bake already pays.
- **Prereq:** TT, TD (static TLAS), CC.
- **Looks:** exact penumbra from a real disc sampled at load (many rays per texel, offline-quality), better than the cone-march approximation, with no runtime cost.
- **Temporal:** none (static).
- **Tier:** later (strict looks upgrade at zero frame cost, but the current bake works).

### 10.2 AO and sky visibility bake (see 3.1)
- Same pipeline as 10.1; one bake pass can write several channels (sun mask, AO, bent normal, sky visibility).
- **Tier:** next (as 3.1).

### 10.3 Lightmaps / baked bounce GI for static props and terrain
- **In MC2:** baked indirect light per prop type/terrain texel; static GI at load.
- **Geometry:** whole static scene with materials (shaded hits), so needs the RT material path.
- **Cost:** load time seconds to minutes depending on quality; runtime a texture fetch. Mods that add new maps would pay a per-load bake, so cache the result next to the mission data.
- **Prereq:** TT, TD, MM-equivalent for static props, UV2 or terrain-texel addressing for prop lightmaps (content change), cache format and mod pipeline decisions.
- **Temporal:** none.
- **Tier:** someday (large pipeline cost; static-only; the probe approach 3.3 or baked sky visibility 3.1 captures most of it).

---

## 11. Path-traced reference, photo mode, cinematic cameras

### 11.1 Path-traced reference renderer (offline ground truth)
- **In MC2:** a dev-only accumulate-until-converged mode that renders the real scene with full GI, soft shadows and reflections. Used to judge how far every approximate raster feature is from the truth, and to tune the cheap approximations.
- **Geometry:** everything, including trees (static pose) and water.
- **Query:** RT pipeline, brute-force path tracing with hit shading (needs MM and a full material evaluator).
- **Cost:** seconds per frame (not realtime); irrelevant to the 1 ms budget because it is a dev/offline tool.
- **Temporal:** accumulation on a frozen camera is safe (no ghosting; it is a still).
- **Prereq:** TD, TT, CC, MM, SB (or static pose), a material evaluator that matches raster PBR.
- **Tier:** someday (large; value is as a judge for the real features, so do it once the shaded-hit path exists for reflections/GI).

### 11.2 Photo mode (high-quality stills: many-ray soft shadows, AO, reflections)
- **In MC2:** the player freezes the game and gets a clean high-quality still with soft shadows, ground-truth AO and sharp reflections, accumulated over a second or two.
- **Geometry/query:** as 11.1, but using the in-game features at high ray counts rather than a full path tracer.
- **Cost:** not a realtime cost; seconds on a frozen frame.
- **Temporal:** accumulation over a frozen frame is safe (nothing moves), which makes the soft shadows (1.7) and reflections (2.x) policy-clean in this mode only.
- **Prereq:** whichever of 1.7, 2.1, 3.3 ship, plus a freeze-frame accumulator.
- **Tier:** someday. A good way to ship the policy-blocked high-quality features (1.7, 2.3, 3.2) without touching the realtime budget; "heavy visuals ship ON with a player option" fits well.

### 11.3 Cinematic cameras (cutscenes, replays) at higher quality
- **In MC2:** mission cutscenes and replays can use more rays per frame (budget is not 1 ms when the player is not playing).
- **Geometry/query:** as photo mode but at frame rate with a bigger budget; a "cinematic quality" preset toggling ray counts.
- **Temporal:** same ghosting policy; mechs never temporal even in cinematics unless frozen.
- **Prereq:** the features above plus a quality-preset system.
- **Tier:** someday.

---

## 12. Other uses found

### 12.1 Cloud and atmospheric shadows from RT
Cloud shadows exist as a raster pass (`cloud_shadow.frag`); there is no geometry in the AS for clouds. **Tier: no.**

### 12.2 Volumetric light shafts and fog occlusion
- **In MC2:** god rays through trees and between buildings, headlight cones in dust at night. Raster report lists "no volumetric light" as a missing layer.
- **Geometry:** props, trees, terrain (all occluders).
- **Query:** inline visibility ray per froxel or per ray-march step toward the light; the froxel grid (about 160x90x64) is 0.9 M cells.
- **Cost:** estimate 0.3-1.0 ms for one ray per froxel for the sun plus a few local lights; froxel grid decouples cost from resolution.
- **Prereq:** TD, TT, SB (shafts through forests need trees), LL.
- **Temporal:** froxel accumulation is the norm and gives a stable volume; ghosting shows as light trails when the camera moves. Mitigate with reprojection rejection and a short history. Risk MEDIUM; fog is a policy-permitted temporal effect ("fog/water/OOB/static atmospheric effects may blend temporally").
- **Tier:** later (the policy allows temporal fog, and the visual payoff at low-angle cinematic cameras is high, while the raster alternative needs shadow maps in the froxels, which we lack).

### 12.3 Decal and overlay visibility (terrain decals, craters) sharing one ray per pixel
- **In MC2:** overlays and decals re-trace almost the same sun ray as the terrain fragment under them (7 call sites). Computing sun visibility once per pixel in a prepass and sharing it is a perf restructure, not a feature. See the accel research section 3.7.
- **Cost:** saves ray cost (likely the largest RT GPU lever); not a new capability.
- **Prereq:** RGP, a depth/normal prepass (terrain depth prepass is already a briefed raster item).
- **Tier:** next as a perf item (see top 5, item 4).

### 12.4 Destructible structures and debris
- **In MC2:** buildings that collapse and mechs that lose limbs need AS membership and geometry updates on destruction; RT shadows must follow. A requirement on any RT feature, not a feature.
- **Prereq:** TD (static TLAS rebuild on membership change already exists); wreck BLAS lifecycle.
- **Tier:** n/a (checklist item for every shadow feature: a destroyed building must stop casting).

### 12.5 Particle and smoke shadows
- **In MC2:** a smoke column shadowing the ground, dust clouds from explosions.
- **Geometry:** particles are camera-facing cards, not suited to BLAS; use a density volume lookup instead of ray geometry.
- **Tier:** no.

### 12.6 Spatial audio reflections / reverb estimation
Beyond 8.7: rays from the listener estimate room size. MC2 is outdoors; marginal. **Tier:** no.

---

## 13. Summary table

| # | Use | Tier | GPU estimate (4K) | Temporal risk | Needs |
|---|---|---|---|---|---|
| 1.1 | Sun shadows, props (extend) | next | within current | none | TD, CC, RGP |
| 1.2 | Sun shadows, mechs self-shadow | later | +0.05-0.15 ms | none | TD |
| 1.3 | Sun shadows, trees | later | +0.1-0.4 ms | none | TD, CC, SB |
| 1.4 | Terrain self-shadow live | someday | +0.1-0.3 ms | none | TT, TD |
| 1.5 | Headlight/spotlight shadows | next | 0.15-0.5 ms | none | TD, LL (CC, TT helpful) |
| 1.6 | Flash/explosion/wreck light shadows | next | 0.05-0.3 ms bursty | none | TD, LL, TT |
| 1.7 | Soft area shadows | someday | 0.6-3 ms | HIGH | TD, RGP |
| 1.8 | Contact shadows | next | 0.1-0.25 ms | none | TD |
| 2.1 | Water reflections | later | 0.3-1 ms (water maps) | MED-HIGH | TD, TT, MM, SB |
| 2.2 | Wet ground / puddles | someday | 0.1-0.5 ms | MED | 2.1, wetness mask |
| 2.3 | Mech metal/glass | someday | 0.1-1 ms | BANNED (mech) | TD, TT, MM |
| 2.4 | Window glass | someday | 0.1-0.3 ms | low | TD, CC, content flag |
| 2.5 | Specular occlusion | later | 0.15-0.4 ms | none | TD, TT |
| 3.1 | Cached sky visibility / AO | next | ~0 runtime, load bake | none | TT, TD, CC |
| 3.2 | Dynamic AO on movers | someday | <0.2 ms | BANNED (mech) | TD |
| 3.3 | Probe GI | someday | 0.5-1.5 ms | MED | TD, TT, CC, MM |
| 3.4 | Emissive GI | no | - | - | use 1.6 |
| 4.1 | Foliage translucency | later | 0.05-0.2 ms | none | 1.3 |
| 5.1 | Weapon light shadowed | later | 0.05-0.2 ms | none | TD, LL |
| 5.2 | Beam hit/occlusion VFX | later | ~0 | none | TD, TT |
| 6.1 | Water refraction | no | 0.5-2 ms | MED | - |
| 6.2 | Heat haze | no | - | - | - |
| 7.1 | Caustics | no | 0.5-2 ms | HIGH | - |
| 8.1-8.3, 8.6 | LOS, pick, projectile, AI vis | no | ~0 | n/a | determinism |
| 8.4 | Cover analysis | someday | load-time | n/a | TT, TD |
| 8.5 | Fog-of-war / minimap | someday | 0.05-0.3 ms | n/a | TT, TD |
| 8.7 | Audio occlusion | someday | ~0 | n/a | audio hook |
| 9.1 | Editor bake preview | later | n/a | n/a | 3.1/1.4 |
| 9.2 | Debug views | next | n/a | n/a | none |
| 10.1 | Static shadow bake via RT | later | load-time | none | TT, TD, CC |
| 10.3 | Lightmaps / baked GI | someday | load-time | none | TT, TD, MM, UV2 |
| 11.1-11.3 | Path-traced ref / photo / cinematic | someday | non-realtime | safe when frozen | MM, shaded path |
| 12.2 | Volumetric light shafts | later | 0.3-1 ms | MED (fog allowed) | TD, TT, SB, LL |
| 12.3 | One-ray-per-pixel sharing | next (perf) | saves cost | none | RGP |

---

## 14. Dependency graph

```mermaid
graph TD
  RGP[RGP ray attribution] --> SHARE[12.3 one ray per pixel sharing]
  RGP --> TD
  TD[rt-tlas-diet-1: drop dead + static/mover split] --> CC
  TD --> CONTACT[1.8 contact shadows]
  TD --> LOCAL[1.5/1.6 local-light shadows]
  LL[light list in ray shader] --> LOCAL
  LL --> WEAPON[5.1 weapon lights]
  TD --> PROPS[1.1 sun props extended]
  CC[rt-cutout-classify-1] --> PROPS
  CC --> TREESUN[1.3 tree sun shadows]
  SB[tree sway BLAS buckets] --> TREESUN
  TD --> TREESUN
  TREESUN --> TRANS[4.1 foliage translucency]
  TREESUN --> SHAFT[12.2 light shafts through forests]
  TT[terrain tiles in AS] --> SKYVIS[3.1 sky visibility / AO bake]
  TD --> SKYVIS
  CC --> SKYVIS
  SKYVIS --> BAKE[10.1 static shadow bake]
  SKYVIS --> EDITOR[9.1 editor bake preview]
  TT --> SPECOCC[2.5 specular occlusion]
  TT --> WATERREF[2.1 water reflections]
  MM[mover + prop material rows for shaded hits] --> WATERREF
  SB --> WATERREF
  WATERREF --> PUDDLE[2.2 puddles]
  MM --> MECHREF[2.3 mech metal]
  MM --> PROBEGI[3.3 probe GI]
  TT --> PROBEGI
  PROBEGI --> LIGHTMAP[10.3 baked GI]
  WATERREF --> PHOTO[11.2 photo mode]
  PROBEGI --> PT[11.1 path-traced reference]
  TT --> FOW[8.5 fog of war presentation]
  DBG[9.2 debug views] --> TD
```

Reading the graph: TD is the root of nearly everything; CC and TT are the second-level roots; MM (shaded hits) is the gate between "visibility" features (shadows, AO, shafts) and "shading" features (reflections, GI, path tracer).

---

## 15. Top 5 next expansions

1. **TD (rt-tlas-diet-1) plus the debug view 9.2, then CC.** Not a new look, but every other row depends on a TLAS that scales. The debug view answers "why do 335 of 472 props not cast" (a possible looks gap, 1.1) and gives ray-count attribution. Estimated gain: 0.05-0.07 ms now and avoids 0.5-2 ms later; CC removes the foliage alpha loop that would sink trees.
2. **Local-light RT shadows for headlights, spotlights, flashes and wrecks (1.5 and 1.6).** The most visible night-mission win (beams stop at walls, explosions light around obstructions), reuses the sun shadow shader and the existing light grid, coherent rays, no temporal. Estimated 0.15-0.5 ms with a cap on shadowed lights. Ship ON with an on/off option.
3. **Cached sky visibility / AO baked at load (3.1 and 10.2), with terrain tiles in the AS (TT).** Fills the biggest missing lighting layer (grounding in forests, cliffs, settlements) at near-zero frame cost; temporal-free by construction. Requires TT, which also unlocks everything terrain-related later.
4. **Contact shadows (1.8).** Cheap short rays with a hard look, no screen-space limits at the low-angle camera, grounds mechs and prop bases. Estimated 0.1-0.25 ms. Pair it with the 12.3 "trace once per pixel and share" restructure so the sun ray and contact ray come from the same prepass (decide after RGP).
5. **Tree sun shadows (1.3) with foliage translucency (4.1) as a follow-on**, after TD and CC land and the owner decides sway-phase bucket mismatch (SB). Highest-visibility gap for forest maps (RT and raster tree shadows disagree today), but gated on the three prerequisites; do not start earlier.

Watch list, not top 5: water reflections (2.1, biggest showcase, needs MM plus TT plus SB and a temporal answer), volumetric shafts (12.2, large payoff at the cinematic camera, fog is policy-allowed temporal), photo mode (11.2, the clean way to ship the policy-blocked soft-shadow and mech-reflection features).

## 16. Open questions for the owner

- Should the 0x01-only props (53-71% of instances) cast RT sun shadows? Perf answer is "drop them", looks answer may be "make them cast".
- Is a sway-phase approximation of tree shadows (K buckets) acceptable, or must RT tree shadows match raster sway exactly (per-instance refit, costlier)?
- Do soft area shadows and mech reflections count as "ship in photo mode only" (accumulation on a frozen frame) given the no-temporal-on-mechs rule?
- Is determinism a hard line for sim-facing queries (LOS, projectile hits, AI)? This catalogue assumes yes and marks those rows "no".

All GPU/CPU numbers are estimates unless marked measured; none was benchmarked on MC2. Verify each with RGP before committing a lane to it.

## 17. Owner answers (2026-11-27)

- Q1 (0x01-only props): default stands. rt-tlas-diet-1 checks what they are and makes them cast if they should (looks first).
- Q2 (tree sway): **our own implementation of the tetrahedral mesh/cage technique AMD released**. A static rest-pose BLAS per tree, with sway applied through a tetrahedral cage deformation during traversal, so RT tree shadows match raster sway without per-frame refit or K buckets. This replaces "SB" (sway buckets) as the tree prerequisite. It overrides the earlier research skip.
- Q3: **no photo mode.** Soft area shadows and mech reflections are STUBBED (placeholders only, nothing built for now).
- Q4: sim determinism is a hard line; GPU rays never feed simulation.
