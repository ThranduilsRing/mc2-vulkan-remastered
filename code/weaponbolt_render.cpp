// WeaponBolt: bolt rendering and the VK VFX immediate-draw gates it reads.
// Declared in the class headers; shared names in weaponbolt_internal.h.
#include <cmath>  // before any other include: which sqrt/pow overload a call binds must not depend on include order
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include "weaponbolt_internal.h"
#include "Gates/gate.h"
#include "../RenderCore/axis_convert.h"
#include "cmponent.h"
#include "component_rules.h"
#include "../GameOS/gameos/beam_lights.h"
#include "../GameOS/gameos/beam_vfx.h"
#include "../GameOS/gameos/ppc_arcs.h"
#include <array>
#include <optional>
#include <cstdio>
#include <cstdlib>
#include "../GameOS/gameos/gos_particle_bridge.h"
#include "../GameOS/gameos/gos_mech_killswitch.h"   // gos_GetTerrainMVPMat4
#include "../GameOS/gameos/gos_postprocess.h"      // getGosPostProcess
#include "../GameOS/gameos/vulkan_vfx_island.h"
#include "../Gates/render_options.h"
#include "access_flash.h"
#include "beam_clip.h"
#include "missile_model.h"
#include "missile_salvo_gpu.h"
#include "fx_packet_derive.h"
#include "../GameOS/gameos/gos_particle_bridge.h"
#include "../mclib/terrain.h"
#include "mc2fmt.h"
#include "../GameOS/gameos/hitch_stats.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "../GameOS/gameos/gos_frame_context.h"
#include "../mclib/particles/spec_library.h"
#include <cstdlib>
#include <unordered_set>
#include <string>

// VK-FIELD-VFX-2 (2026-07-11): under the field VK umbrella the DEFAULT bolt path
// (drawOldWay==false -> mc2::renderSubmissions().addVertices) DEFERS the bolt geometry into
// the texture-manager render list, which renderLists() flushes into the (discarded)
// GL scene backbuffer under VK-only present -> weapon fire VANISHES. The round-1
// objmgr IsHUD wrap is INERT for this path because addVertices only memcpys verts
// (no IsHUD capture) and the flush runs OUTSIDE the IsHUD scope. Fix: when the VK VFX
// route is armed, take the IMMEDIATE gos_DrawTriangles path instead (the exact
// mechanism the selection brackets / health bars use, PROVEN visible) so the bolt
// verts are issued while objmgr has gos_State_IsHUD=1 -> composited into the VK HUD
// tail.
// G7b K3: the sim-written fields render reads (flags, positions, beam geometry, target hot spot, owner facing) are
// copied here at the render extract, while the sim is quiescent.
void WeaponBolt::extractFxPacket (mc2::render_view::RenderList& list)
{
	mc2::render_view::FxPacket& view = list.fx.emplace_back();
	view.kind = mc2::render_view::FxPacket::Kind::Bolt;
	view.position = hasVisualOrigin ? visualOrigin : position;
	view.watchId = getWatchID(false);
	view.salvoId = salvoId; view.salvoPlace = salvoPlace; view.salvoSize = salvoSize;
	view.shooterWatchId = static_cast<uint32_t>(ownerWID);
	const auto* type = static_cast<WeaponBoltTypePtr>(getObjectType());
	gosFX::Effect* const fx[5] = {gosEffect.get(), muzzleEffect.get(), hitEffect.get(), missEffect.get(), waterMissEffect.get()};
	for (int i = 0; i < 5; i++)
	{
		view.effects[i] = list.retain(fx[i]);
		if (fx[i] && fx[i]->IsExecuted())
			view.flags |= mc2::render_view::EffectLive0 << i;
	}
	if (getFlag(OBJECT_FLAG_JUSTCREATED) || isTargeted())	//can we be seen by the enemy?
		return;
	view.flags |= mc2::render_view::Visible;
	if (hitTarget)
		view.flags |= mc2::render_view::HitTarget;
	view.aux[0] = visualPosition;
	if (targetPosition)
	{
		view.aux[2] = *targetPosition;
		view.aux[1] = impactPoint(ObjectManager->getByWatchID(targetWID));
	}
	// Draw with the same flight heading as Execute, not GameObject's base facing.
	const bool missile = isMissileMaster();
	view.value[0] = targetPosition ? -world_angle_between(visualPosition, missile ? view.aux[1] : *targetPosition) : rotation;
	GameObjectPtr myOwner = ObjectManager->getByWatchID(ownerWID);
	view.value[1] = myOwner ? myOwner->getRotation() : 0.0f;
	for (int i = 0; i < 4; i++)
	{
		view.bolt.laserVertices[i] = hasVisualOrigin ? drawVertices[i] : laserVertices[i];
		view.bolt.laserSide[i] = hasVisualOrigin ? drawSide[i] : laserSide[i];
	}
	view.bolt.ppcArcs = gpu_trail_kind == mc2::particles::GpuTrailKind::PpcBolt;
	view.bolt.startUV = startUV;
	view.bolt.uvRepeat = type->uvRepeat;
	view.bolt.unitLength = type->unitLength;
	view.bolt.frontRGB = type->frontRGB;
	view.bolt.middleRGB = type->middleRGB;
	view.bolt.backRGB = type->backRGB;
	view.bolt.midEdgeRGB = type->midEdgeRGB;
	view.bolt.boltAlpha = type->boltAlpha;
	view.bolt.edgeAlpha = type->edgeAlpha;
	view.bolt.isBeam = type->isBeam;
	if (type->isBeam)	// stock sprites draw as a procedural tube in the VFX island; mod sprites keep the classic textured ribbon
	{
		view.bolt.beamPayload = mc2::fx_packet::beamPayload(type->textureName.get() ? std::string_view(type->textureName.get()) : std::string_view(),
			startUV, type->unitLength, type->uvRepeat, view.bolt.laserVertices[0]);
	}
	const int masterId = weaponShot.masterId;
	view.bolt.energyLight = type->isBeam ||
		(masterId >= 0 && masterId < MasterComponent::numComponents &&
		 MasterComponent::masterList[masterId].getForm() == COMPONENT_FORM_WEAPON_ENERGY);
	view.bolt.lightRemaining = hitTarget ? 0.0f :
		(type->isBeam ? timeLeft : mc2::beam_lights::kImpactDuration);
	// A laser reaches its endpoint immediately; PPC reaches it on arrival.
	view.bolt.impactLightRemaining = type->isBeam
		? mc2::beam_lights::kImpactDuration - (type->beamDuration - timeLeft)
		: (hitTarget ? mc2::beam_lights::kImpactDuration - (type->afterHitTime - hitLeft) : 0.0f);
	view.bolt.gosTextureHandle = gosTextureHandle;
	view.bolt.mcTextureHandle = mcTextureHandle;
	view.flags |= mc2::render_view::BoltGeometry;

	// Render-only salvo look: one stock missile model per rocket, derived from this bolt (see missile_model_core.h).
	// The model loads here (main thread); an unknown launcher or a missing model keeps the classic bolt.
	if (missile && targetPosition && !type->isBeam && mc2::missile_model::enabled() &&
		masterId < MasterComponent::numComponents)
	{
		auto& master = MasterComponent::masterList[masterId];
		const auto kind = mc2::missile_model::kindForMissileWeapon(master.getName());
		if (kind != mc2::missile_model::Kind::None && mc2::missile_model::load(kind))
		{
			const long count = mc2::missile_model::rocketCountForName(master.getName());
			// A missile bolt travels at twice the type's velocity: its flight time paces the ripple fire.
			// The packet carries where it left the launcher: the live hard point moves on with the firing unit.
			view.missileLaunch = glm::dot(launchPoint, launchPoint) > 0.0f ? launchPoint + launchDrawOffset : view.position;
			view.missileFlight = mc2::fx_packet::missileFlightSeconds(view.missileLaunch, view.aux[2], type->velocity);
			view.missileLanded = hitTarget ? std::max(type->afterHitTime - hitLeft, 0.0f) : 0.0f;
			view.missileKind = static_cast<int8_t>(kind);
			view.missileCount = static_cast<uint8_t>(std::clamp<long>(count, 1, mc2::missile_model::kMaxRockets));
			view.flags |= mc2::render_view::MissileModels;
		}
	}
}

void WeaponBolt::drawPacket (const mc2::render_view::FxPacket& view, const mc2::render_view::RenderList& list)
{
	mc2::render_view::logFxPacket(view);
	auto* const gosEffect = list.effect(view.effects[0]);
	auto* const muzzleEffect = list.effect(view.effects[1]);
	auto* const hitEffect = list.effect(view.effects[2]);
	auto* const missEffect = list.effect(view.effects[3]);
	auto* const waterMissEffect = list.effect(view.effects[4]);
	mc2_hitch2::Scope zBolt("fx.bolt");
	if (view.has(mc2::render_view::Visible))
	{
		// MC2_FX_FORCE_SPAWN fixtures only: the packet's world geometry, a few lines per run, so a toy shot can be placed on the same line.
		{
			static const bool s_fixture = mc2::gate::isSet<"MC2_FX_FORCE_SPAWN">();
			static int s_logged = 0;
			if (s_fixture && s_logged < 400 && (s_logged++ % 40) < 6)
				mc2::fmt::print_out("[FX_FORCE_SPAWN packet] kind=bolt pos={:.1f},{:.1f},{:.1f} tip={:.1f},{:.1f},{:.1f} hit={:.1f},{:.1f},{:.1f} aim={:.1f},{:.1f},{:.1f} heading={:.2f} flags={:#x}\n",
					view.position.x, view.position.y, view.position.z, view.aux[0].x, view.aux[0].y, view.aux[0].z,
					view.aux[1].x, view.aux[1].y, view.aux[1].z, view.aux[2].x, view.aux[2].y, view.aux[2].z, view.value[0], mc2::fmt::as_u32(view.flags));
		}
		// Extract copies under the member names, so the draw body below reads the view.
		const glm::vec3 position = view.position;
		const glm::vec3 laserPosition = view.aux[0];
		const auto& draw = view.bolt;
		auto& laserVertices = draw.laserVertices;
		auto& laserSide = draw.laserSide;
		const float startUV = draw.startUV;
		const auto* rvType = &draw;
		const auto gosTextureHandle = draw.gosTextureHandle;
		const auto mcTextureHandle = draw.mcTextureHandle;
		const bool hitTarget = view.has(mc2::render_view::HitTarget);

		gosFX::Effect::DrawInfo drawInfo;
		drawInfo.m_clipper = theClipper;
		
		MidLevelRenderer::MLRState mlrState;
		mlrState.SetDitherOn();
		mlrState.SetTextureCorrectionOn();
		mlrState.SetZBufferCompareOn();
		mlrState.SetZBufferWriteOn();


		drawInfo.m_state = mlrState;
		drawInfo.m_clippingFlags = 0x0;

		// VK-FIELD-VFX-2: force the immediate gos_DrawTriangles path under the VK VFX
		// umbrella route so the bolt lands in the composited HUD tail (see file-top note).
		const bool useImmediate = true;
		// Draw with the same flight heading as Execute, not GameObject's base facing.
		const float effectHeading = view.value[0];

		const auto vertex = [&](const glm::vec3& world, float u, float v, DWORD color) {
		    glm::vec3 render;
		    mc2ToRender(render, world);
		    Stuff::Vector4D clip;
		    clip.MultiplyPoint(render, eye->getWorldToClip());
		    return mc2::beam::Vertex{mc2::beam::cameraClip({clip.x, clip.y, clip.z, clip.w}, eye->getUsePerspective()), {u, v},
		        {static_cast<float>((color >> 24) & 255), static_cast<float>((color >> 16) & 255),
		         static_cast<float>((color >> 8) & 255), static_cast<float>(color & 255)}};
		};
		const auto drawTriangle = [&](const std::array<mc2::beam::Vertex, 3>& triangle,
		                          bool textured) {
		    const auto polygon = mc2::beam::clipTriangle(triangle);
		    for (int i = 1; i + 1 < polygon.count; ++i) {
		        gos_VERTEX vertices[3]{};
		        const int indices[] = {0, i, i + 1};
		        for (int j = 0; j < 3; ++j) {
		            const auto& p = polygon.vertices[indices[j]];
		            const float rhw = 1.0f / p.clip.w;
		            auto& out = vertices[j];
		            const auto screen = mc2::beam::screenPosition(p.clip, eye->getUsePerspective(),
		                {eye->viewMulX, eye->viewMulY}, {eye->viewAddX, eye->viewAddY});
		            out.x = screen.x; out.y = screen.y;
		            out.z = textured ? p.clip.z * rhw : 0.1f;
		            out.rhw = eye->getUsePerspective() ? rhw : 0.000001f;
		            out.u = p.uv.x; out.v = p.uv.y;
		            out.argb = (static_cast<DWORD>(p.argb.x + 0.5f) << 24) | (static_cast<DWORD>(p.argb.y + 0.5f) << 16) |
		                       (static_cast<DWORD>(p.argb.z + 0.5f) << 8) | static_cast<DWORD>(p.argb.w + 0.5f);
		        }
		        if (useImmediate) gos_DrawTriangles(vertices, 3);
		        else mc2::renderSubmissions().addVertices(textured ? mcTextureHandle : 0xffffffff, vertices,
		            textured ? MC2_ISEFFECTS | MC2_DRAWONEIN : MC2_DRAWALPHA);
		    }
		};

		bool modelsDrawn = false;
		// A hit bolt keeps drawing: the bodies stop (landed) and the trail fades.
		if (mc2::fx_packet::drawsSalvoModels(view.has(mc2::render_view::MissileModels), hitTarget, view.missileLanded))
		{
			const auto loaded = mc2::missile_model::load(static_cast<mc2::missile_model::Kind>(view.missileKind));
			if (loaded)
			{
				namespace mm = mc2::missile_model;
				const mm::Loaded& model = loaded->get();
				modelsDrawn = true;
				// Every bolt of one salvo (same rack, hard point and aim point) would draw the same rockets: only the first of them in
				// list order draws, so nothing is emitted or overdrawn twice; drawingBolts shares the puff budget between the salvos.
				int drawingBolts = 0;
				bool mine = false;
				const auto sameSalvo = [&](const mc2::render_view::FxPacket& a, const mc2::render_view::FxPacket& b) {
					if (a.salvoId || b.salvoId) return a.salvoId && a.salvoId == b.salvoId &&
                            b.kind == mc2::render_view::FxPacket::Kind::Bolt && b.has(mc2::render_view::MissileModels);
					return !b.salvoId && b.kind == mc2::render_view::FxPacket::Kind::Bolt && b.has(mc2::render_view::MissileModels) &&
					       b.missileKind == a.missileKind && b.missileCount == a.missileCount && b.shooterWatchId == a.shooterWatchId && b.position == a.position && b.aux[2] == a.aux[2];
				};
				bool leader = true;
                if (view.salvoId) {
                    leader = mc2::fx_packet::stampedLeader(list.fx.size(), static_cast<size_t>(&view - list.fx.data()), [&](size_t i) {
                        const auto& p = list.fx[i];
                        return p.kind == mc2::render_view::FxPacket::Kind::Bolt && p.has(mc2::render_view::MissileModels) ? p.salvoId : 0u;
                    });
                } else for (const auto& prior : list.fx) {
                    if (&prior == &view) break;
                    if (sameSalvo(view, prior)) { leader = false; break; }
                }
                for (size_t i = 0; leader && i < list.fx.size(); ++i)
				{
					const auto& a = list.fx[i];
					if (a.kind != mc2::render_view::FxPacket::Kind::Bolt || !a.has(mc2::render_view::MissileModels)) continue;
					bool first = true;
					for (size_t k = 0; k < i && first; ++k) first = !sameSalvo(a, list.fx[k]);
					if (!first) continue;
					++drawingBolts;
					mine = mine || (&a == &view);
				}
				if (mine) {
				mm::SalvoInput in;
				in.seed = view.salvoId ? view.salvoId : view.watchId; in.launch = view.missileLaunch; in.aim = view.aux[2]; in.target = view.aux[1]; in.current = laserPosition;
					const auto& opts = mc2::options::current();
					const mm::TrailLook& look = mm::trailLook(opts.missileTrail);
					const mm::FlightStyle flightStyle = mm::flightFor(view.missileKind, opts.missileArc);
					in.apex = std::clamp(flightStyle.apexFrac * glm::length(in.aim - in.launch), flightStyle.apexMin, flightStyle.apexMax);
					in.boost = flightStyle.boost;
					in.fan = flightStyle.fan * look.fan;
				// One salvo is several bolts fired together: they ripple as one, in watch id order.
				// Each simulation bolt of the rack is one rocket; sibling bolts are the same launcher's, aimed at the same point.
				std::vector<mc2::fx_packet::SalvoMember> members;
				if (!view.salvoId) for (const auto& other : list.fx)
					if (other.kind == mc2::render_view::FxPacket::Kind::Bolt && other.has(mc2::render_view::MissileModels))
						members.push_back({other.missileKind, other.aux[2], other.shooterWatchId, other.watchId, other.missileCount, other.salvoId, other.salvoPlace, other.salvoSize});
				const mc2::fx_packet::SalvoMember self{view.missileKind, view.aux[2], view.shooterWatchId, view.watchId, view.missileCount, view.salvoId, view.salvoPlace, view.salvoSize};
				const auto slot = mc2::fx_packet::salvoSlot(self, members.data(), members.size(), mm::kMaxRockets);
				in.count = slot.count;
				in.firstRocket = slot.firstRocket;
				in.flight = view.missileFlight;
				constexpr int kDrawRockets = mc2::components::kMaxRack;   // a stamped rack may exceed one pattern's 24: its extra bolts draw one rocket each
				mm::Rocket rockets[kDrawRockets];
				mm::SalvoInput rocketInputs[kDrawRockets];
                float rocketLanded[kDrawRockets]{};
                int n = 0;
                if (view.salvoId) {
                    for (const auto& other : list.fx) {
                        if (!sameSalvo(view, other) || n == kDrawRockets) continue;
                        auto input = in;
                        input.launch = other.missileLaunch;
                        input.aim = other.aux[2]; input.target = other.aux[1];
                        input.current = other.aux[0];
                        input.flight = other.missileFlight;
                        const auto rocket = mc2::fx_packet::stampedRocket(other.salvoPlace, other.salvoSize, mm::kMaxRockets);
                        input.count = rocket.count; input.firstRocket = rocket.firstRocket; input.seed += static_cast<uint32_t>(rocket.chunk);
                        input.apex = std::clamp(flightStyle.apexFrac * glm::length(input.aim - input.launch), flightStyle.apexMin, flightStyle.apexMax);
                        if (mm::salvoRockets(input, rockets + n, 1)) {
                            rocketInputs[n] = input;
                            rocketLanded[n++] = other.missileLanded;
                        }
                    }
                } else {
                    n = mm::salvoRockets(in, rockets, mm::kMaxRockets);
                    for (int r = 0; r < n; ++r) { rocketInputs[r] = in; rocketLanded[r] = view.missileLanded; }
                }
				glm::vec3 cam;
				renderToMc2(cam, eye->getCameraOrigin());
				const glm::vec3 sun = eye->sunDirection();
				const glm::vec3 key = glm::normalize(glm::vec3(sun.x, sun.y, std::max(std::fabs(sun.z), 0.5f)));
				const glm::vec3 up(0.0f, 0.0f, 1.0f);

				// Triangles for the depth-tested VFX island, in RENDER space. The island's compact path swaps MC2 to render itself and
				// then applies the terrain MVP (the mesh bridge and gosFX packets feed it render space too): MC2 world positions arrive
				// with height and north swapped, kilometres above the terrain, and the whole salvo is drawn off-screen.
				static std::vector<float> pos, col, uvs;
				static std::vector<unsigned short> idx;
				const auto addVertex = [&](const glm::vec3& p, float r, float g, float b, float a, float u = 0.0f, float v = 0.0f) {
					glm::vec3 render;
					mc2ToRender(render, p);
					pos.insert(pos.end(), {render.x, render.y, render.z});
					col.insert(col.end(), {r, g, b, a});
					uvs.insert(uvs.end(), {u, v});
					return static_cast<unsigned short>(pos.size() / 3 - 1);
				};
				const auto room = [&](size_t verts) { return pos.size() / 3 + verts < 60000; };
				const auto tri = [&](unsigned short a, unsigned short b, unsigned short c) { idx.insert(idx.end(), {a, b, c}); };
				// Island blend recipes: 0 alpha, 2 additive (ONE/ONE), 3 opaque with depth write.
				const auto submit = [&](int blend) {
					if (!idx.empty())
						gos_tube_ribbon_enqueue(pos.data(), col.data(), uvs.data(), static_cast<unsigned>(pos.size() / 3),
						                        idx.data(), static_cast<unsigned>(idx.size()), 0, blend);
					pos.clear(); col.clear(); uvs.clear(); idx.clear();
				};
				// Screen pixel of a world point, through the camera the classic bolt uses: a body shorter than a few pixels is not drawn.
				const auto pixelOf = [&](const glm::vec3& world) {
					glm::vec3 render;
					mc2ToRender(render, world);
					Stuff::Vector4D clip;
					clip.MultiplyPoint(render, eye->getWorldToClip());
					const auto c = mc2::beam::cameraClip({clip.x, clip.y, clip.z, clip.w}, eye->getUsePerspective());
					return mc2::beam::screenPosition(c, eye->getUsePerspective(), {eye->viewMulX, eye->viewMulY}, {eye->viewAddX, eye->viewAddY});
				};


				// Seconds since the salvo hit: its trail keeps fading while the bolt lives on.
				const float landed = view.missileLanded;
				const float d = model.mesh.diameter, len = model.mesh.length;
					// Class presentation (missile_model_core.h kStyles): the smoke's width and lifetime scale with the weapon class.
					const mm::Style& style = mm::styleFor(static_cast<mm::Kind>(view.missileKind));
					const float trailD = d * style.trailWidth;
					// Salvo smoke default: lighter than the first cut so a volley's trails stay readable and buildings show through.
					constexpr float kPuffAlpha = 0.38f, kSmokeLifeScale = 0.85f;
				// Puffs this bolt may draw per rocket: a frame budget of 6000 over the bolts that draw a salvo.
				const int rocketsDrawn = drawingBolts * std::max(n, 1);
				const int perRocket = std::clamp(6000 / std::max(rocketsDrawn, 1), 6, 6000);
				if (mine)
				{
					static const bool gpuPreview = mc2::gate::get<"MC2_MISSILE_SALVO_GPU">();
					if (gpuPreview && !view.salvoId) {
						const mm::gpu::SalvoGpuStyle gpuStyle{
							d, trailD, style.smokeSeconds * kSmokeLifeScale * look.smokeScale, look.growth,
							landed, static_cast<uint32_t>(perRocket), 0, 0};
						mc2_vk_vfx_queue_salvo(mm::gpu::pack(in), gpuStyle, &cam.x, &key.x);
					}

					// 1) the rocket bodies: stock texture albedo and their own form shading baked into vertex colours (the island adds
					//    the scene light, shadows and fog). Opaque with depth write; back faces and sub-pixel bodies are skipped.
					const float half = len * 0.5f;
					std::optional<mc2_hitch2::Scope> zPart; zPart.emplace("fx.salvo.body");
						for (int r = 0; r < n && room(model.mesh.tris.size()); ++r)
						{
							if (rocketLanded[r]) continue;
							const glm::vec3 f = rockets[r].dir;
							if (glm::length(pixelOf(rockets[r].pos + f * half) - pixelOf(rockets[r].pos - f * half)) < 3.0f)
								continue;
							glm::vec3 rr = glm::cross(f, up);
							rr = glm::length(rr) < 1e-4f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::normalize(rr);
							const glm::vec3 uu = glm::cross(rr, f);
							const auto toWorld = [&](const glm::vec3& l) { return rockets[r].pos + f * -l.x + rr * l.y + uu * l.z; };
							const auto toDir = [&](const glm::vec3& l) { return f * -l.x + rr * l.y + uu * l.z; };
							for (size_t t = 0; t + 2 < model.mesh.tris.size(); t += 3)
							{
								const auto* tv = &model.mesh.tris[t];
								const glm::vec3 fn = toDir(tv[0].nrm + tv[1].nrm + tv[2].nrm);
								const glm::vec3 centre = toWorld((tv[0].pos + tv[1].pos + tv[2].pos) * (1.0f / 3.0f));
								if (glm::dot(fn, cam - centre) < 0.0f) continue;
								unsigned short ids[3];
								for (int k = 0; k < 3; ++k)
								{
									const glm::vec3 nw = glm::normalize(toDir(tv[k].nrm) + glm::vec3(1e-6f));
									const float lit = 0.62f + 0.5f * std::max(0.0f, glm::dot(nw, key));
									ids[k] = addVertex(toWorld(tv[k].pos), tv[k].albedo.r * lit, tv[k].albedo.g * lit, tv[k].albedo.b * lit, 1.0f);
								}
								tri(ids[0], ids[1], ids[2]);
							}
						}
					submit(3);
					zPart.emplace("fx.salvo.exhaust");

					// 2) exhaust: a white-hot core in an orange glow no wider than the rocket, and a short streak back along the flight. Additive
					//    (it feeds bloom), so it fades by colour. A rocket younger than 0.09 s adds a muzzle bloom at the rack mouth.
					constexpr int kSeg = 8;
					constexpr float kPuffXY[kSeg][2] = {{1.0f, 0.0f}, {0.70710678f, 0.70710678f}, {0.0f, 1.0f}, {-0.70710678f, 0.70710678f},
						{-1.0f, 0.0f}, {-0.70710678f, -0.70710678f}, {0.0f, -1.0f}, {0.70710678f, -0.70710678f}};
					// A camera-facing ring pair: a bright disc of radius r0 that falls to nothing at r1.
					const auto glowDisc = [&](const glm::vec3& p, float r0, float r1, const glm::vec3& core, const glm::vec3& rim) {
						const glm::vec3 toCam = glm::normalize(cam - p + glm::vec3(1e-4f));
						glm::vec3 right = glm::cross(up, toCam);
						right = glm::length(right) < 1e-3f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::normalize(right);
						const glm::vec3 upv = glm::cross(toCam, right);
						const auto centre = addVertex(p, core.x, core.y, core.z, 1.0f);
						unsigned short first[2] = {}, prev[2] = {};
						for (int s = 0; s < kSeg; ++s)
						{
							const glm::vec3 o = right * kPuffXY[s][0] + upv * kPuffXY[s][1];
							const unsigned short cur[2] = {addVertex(p + o * r0, rim.x, rim.y, rim.z, 1.0f), addVertex(p + o * r1, 0.0f, 0.0f, 0.0f, 1.0f)};
							if (s == 0) { first[0] = cur[0]; first[1] = cur[1]; }
							else
							{
								tri(centre, prev[0], cur[0]);
								tri(prev[0], cur[0], cur[1]); tri(prev[0], cur[1], prev[1]);
							}
							prev[0] = cur[0]; prev[1] = cur[1];
						}
						tri(centre, prev[0], first[0]);
						tri(prev[0], first[0], first[1]); tri(prev[0], first[1], prev[1]);
					};
					// A tapered streak from the nozzle back along the exhaust: bright at the nozzle, black (nothing) at the tail and edges.
					const auto streak = [&](const glm::vec3& nozzle, const glm::vec3& dir, float length, float halfWidth, const glm::vec3& colour, float falloff) {
						unsigned short prev[3] = {};
						for (int s = 0; s <= 4; ++s)
						{
							const float t = 0.25f * static_cast<float>(s);
							const glm::vec3 p = nozzle - dir * (length * t);
							glm::vec3 side = glm::cross(dir, cam - p);
							if (glm::length(side) < 1e-3f) break;
							side = glm::normalize(side) * (halfWidth * (1.0f - t));
							const glm::vec3 c = colour * std::pow(1.0f - t, falloff);
							unsigned short cur[3];
							for (int a = 0; a < 3; ++a)
								cur[a] = addVertex(p + side * static_cast<float>(a - 1), a == 1 ? c.x : 0.0f, a == 1 ? c.y : 0.0f, a == 1 ? c.z : 0.0f, 1.0f);
							if (s > 0)
							{
								tri(prev[0], prev[1], cur[0]); tri(prev[1], cur[1], cur[0]);
								tri(prev[1], prev[2], cur[1]); tri(prev[1], cur[2], cur[1]);
							}
							for (int a = 0; a < 3; ++a) prev[a] = cur[a];
						}
					};
					const glm::vec3 hot(2.4f, 2.2f, 1.9f), orange(1.6f, 0.55f, 0.09f);
						for (int r = 0; r < n && room(2 * (1 + 4 * kSeg) + 30); ++r)
						{
							if (rocketLanded[r]) continue;
							const glm::vec3 tail = rockets[r].pos - rockets[r].dir * (len * 0.5f);
							const float flicker = (0.85f + 0.3f * mm::hash01(in.seed * 977u + rockets[r].index * 3u));
							const glm::vec3 rack = mm::rocketAt(rocketInputs[r], rockets[r].index, 0.0f);   // no flame behind the rack it left
							const float flame = mc2::fx_packet::tailFromGun(2.4f * len, tail, tail - rockets[r].dir, rack);
							streak(tail, rockets[r].dir, flame, 0.5f * d, orange * flicker, 1.6f);
							streak(tail, rockets[r].dir, flame / 1.5f, 0.3f * d, hot * flicker, 1.2f);
							glowDisc(tail, 0.26f * d, 0.62f * d, hot * flicker, orange * flicker);
								// The exhaust lights the young smoke around the nozzle: a dim wide warm halo (additive, so it is only visible
								// where the scene is dark; over bright day smoke it vanishes).
								glowDisc(tail, 0.5f * d, 2.6f * d, orange * (0.16f * flicker), orange * (0.08f * flicker));
							const float a = rockets[r].age;
							if (a < 0.09f)
							{
								const float f = (1.0f - a / 0.09f) * mc2::access::flashScale(mc2::options::current().reduceFlashes);
								const glm::vec3 mouth = mm::rocketAt(rocketInputs[r], rockets[r].index, 0.0f) + rockets[r].dir * (1.5f * d);
								glowDisc(mouth, d * (1.3f + 1.6f * a / 0.09f), d * (2.6f + 3.2f * a / 0.09f), hot * f, orange * f);
							}
						}
					submit(2);
					zPart.emplace("fx.salvo.ribbon");

					// 3) smoke trail, no stored history: a thin bright white ribbon over the first 0.06 s of each rocket's own flight, under a
					//    rope of soft puffs (missile_model_core.h) born where the rocket passed and left there: two rocket diameters across at
					//    the nozzle, widening, drifting and fading out over kSmokeSeconds; three more puffs bloom at the rack mouth at launch.
					constexpr int kC = 3;
					constexpr float kAcross[5] = {-1.0f, -0.5f, 0.0f, 0.5f, 1.0f};
					constexpr float kEdge[5] = {0.0f, 0.6f, 1.0f, 0.6f, 0.0f};
					unsigned short ribbonPrev[5] = {};
						for (int r = 0; r < n && room(5 * (kC + 1)); ++r)
							for (int k = 0; k <= kC; ++k)
							{
								if (rocketLanded[r]) break;
								const float t = static_cast<float>(k) / kC;
								const float q = rockets[r].launched - (0.06f * t) / std::max(rockets[r].flight, 0.1f);
								if (q < 0.0f) break;
								const glm::vec3 pt = mm::rocketAt(rocketInputs[r], rockets[r].index, q);
								glm::vec3 side = glm::cross(rockets[r].dir, cam - pt);
								if (glm::length(side) < 1e-4f) break;
								side = glm::normalize(side) * (d * (0.45f - 0.15f * t));
								const float al = 0.8f * (1.0f - t);
								unsigned short cur[5];
								for (int a = 0; a < 5; ++a)
									cur[a] = addVertex(pt + side * kAcross[a], 1.2f, 1.2f, 1.22f, al * kEdge[a]);
								if (k > 0)
									for (int a = 0; a + 1 < 5; ++a) { tri(ribbonPrev[a], ribbonPrev[a + 1], cur[a]); tri(ribbonPrev[a + 1], cur[a + 1], cur[a]); }
								for (int a = 0; a < 5; ++a) ribbonPrev[a] = cur[a];
							}
					// A puff never cuts a hard line into the terrain: it floats just above it and is gone once its centre is a radius under.
					const auto grounded = [&](float radius, glm::vec3& c, float& g) {
						g = land ? land->getTerrainElevation(c) : 0.0f;
						const float fade = std::clamp((c.z - g) / radius + 1.0f, 0.0f, 1.0f);
						c.z = std::max(c.z, g + 0.55f * radius);
						return fade;
					};
					// Camera-facing soft disc: alpha falls to zero at the rim, and a sphere-shaped light term (sun side bright, far side dark)
					// and a bumpy rim give the puff volume from a low angle. Nine vertices, eight triangles. The disc is an ellipse stretched
					// along the wind (its drift on screen) at constant area, and carries local coordinates plus a per-puff seed in its uvs:
					// up close the fragment shader erodes the alpha with noise so the silhouette is torn (vfx_particle.frag, bit 2048).
					const auto puffDisc = [&](const mm::Puff& p, float widen) {
						const float radius = p.radius * widen;
						glm::vec3 c = p.pos + p.drift;
						float g = 0.0f;
						const float fade = grounded(radius, c, g);
						const float alpha = kPuffAlpha * p.alpha * fade;
						const glm::vec3 toCam = cam - c;
						const float dist = glm::length(toCam);
						if (dist < 1e-3f || alpha <= 0.004f) return;
						const glm::vec3 v = toCam / dist;
						glm::vec3 right = glm::cross(up, v);
						right = glm::length(right) < 1e-3f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::normalize(right);
						const glm::vec3 upv = glm::cross(v, right);
						if (!room(9)) return;
						const float age01 = 1.0f - std::pow(std::max(p.alpha, 0.0f), 1.0f / 1.5f);   // since / smoke seconds
						const glm::vec2 wind(glm::dot(p.drift, right), glm::dot(p.drift, upv));
						const float theta = (glm::length(wind) > 1e-3f ? std::atan2(wind.y, wind.x) : 6.2831853f * mm::hash01(p.id * 5u + 1u)) +
							0.6f * (mm::hash01(p.id * 13u + 5u) - 0.5f);
						const float stretch = std::sqrt(1.0f + 0.45f * age01 * (0.5f + mm::hash01(p.id * 17u + 9u)));
						const float ct = std::cos(theta), st = std::sin(theta);
						const glm::vec3 major = (right * ct + upv * st) * stretch, minor = (right * -st + upv * ct) / stretch;
						const glm::vec2 l(glm::dot(key, right), glm::dot(key, upv));
						const glm::vec3 tint = glm::mix(glm::vec3(1.25f, 1.25f, 1.27f), glm::vec3(1.3f, 0.98f, 0.75f), p.warm * 0.8f) * (0.9f + 0.2f * mm::hash01(p.id * 7u + 3u));
						const auto shade = [&](float nl) { return tint * (0.60f + 0.32f * std::max(0.0f, nl)); };
						const glm::vec3 cc = shade(glm::dot(key, v));
						const float seedU = 4.0f * static_cast<float>(p.id & 63u), seedV = 4.0f * static_cast<float>((p.id >> 6) & 63u);
						// One bulk append per disc (PERF-03): up to 6000 discs a frame, and 27 small inserts each was most of the trail's CPU.
						float dp[9 * 3], dc[9 * 4], du[9 * 2];
						const auto put = [&](int i, const glm::vec3& at, const glm::vec3& colour, float a, float u, float w) {
							glm::vec3 render;
							mc2ToRender(render, at);
							dp[i * 3] = render.x; dp[i * 3 + 1] = render.y; dp[i * 3 + 2] = render.z;
							dc[i * 4] = colour.x; dc[i * 4 + 1] = colour.y; dc[i * 4 + 2] = colour.z; dc[i * 4 + 3] = a;
							du[i * 2] = u; du[i * 2 + 1] = w;
						};
						const auto centre = static_cast<unsigned short>(pos.size() / 3);
						put(0, c, cc, alpha, seedU, seedV);
						for (int s = 0; s < kSeg; ++s)
						{
							const float X = kPuffXY[s][0], Y = kPuffXY[s][1];
							const glm::vec3 col = shade((X * ct - Y * st) * l.x + (X * st + Y * ct) * l.y);
							const float lump = 1.0f + 0.3f * (2.0f * mm::hash01(p.id * 31u + static_cast<unsigned>(s)) - 1.0f);
							put(s + 1, c + (major * X + minor * Y) * (radius * lump), col, 0.0f, seedU + X * lump, seedV + Y * lump);
						}
						unsigned short ids[kSeg * 3];
						for (int s = 0; s < kSeg; ++s)
						{
							ids[s * 3] = centre;
							ids[s * 3 + 1] = static_cast<unsigned short>(centre + 1 + s);
							ids[s * 3 + 2] = static_cast<unsigned short>(centre + 1 + (s + 1) % kSeg);
						}
						pos.insert(pos.end(), dp, dp + std::size(dp));
						col.insert(col.end(), dc, dc + std::size(dc));
						uvs.insert(uvs.end(), du, du + std::size(du));
						idx.insert(idx.end(), ids, ids + std::size(ids));
					};
					zPart.emplace("fx.salvo.puffs");
					mm::Puff puffs[3 + mm::kMaxPuffs];
					for (int r = 0; r < n; ++r)
					{
						const int m = rocketLanded[r] ? 0 : mm::muzzlePuffs(rocketInputs[r], rockets[r], rockets[r].age, trailD, puffs, 3);
						const float age = rockets[r].age + rocketLanded[r];
						const float smoke = style.smokeSeconds * kSmokeLifeScale * look.smokeScale;
						int t = mm::trailPuffs(rocketInputs[r], rockets[r], age, trailD, 1, nullptr, mm::kMaxPuffs, smoke, look.growth);
						const int stride = std::max((t + perRocket - 1) / perRocket, 1);   // over budget: every stride-th puff, that much wider
						t = mm::trailPuffs(rocketInputs[r], rockets[r], age, trailD, stride, puffs + m, mm::kMaxPuffs, smoke, look.growth);
						const float widen = 1.0f + 0.5f * static_cast<float>(stride - 1);
						for (int k = m + t - 1; k >= m; --k) puffDisc(puffs[k], widen);   // oldest first
						for (int k = 0; k < m; ++k) puffDisc(puffs[k], 1.0f);
					}
					zPart.emplace("fx.salvo.enqueue");
					submit(0 | 2048);   // 2048: smoke puffs (the shader erodes their edge up close)

				}
                } // elected salvo drawer
			}
		}

		if (modelsDrawn)
		{
		}
		else if (!gosEffect && !hitTarget && !rvType->isBeam)
		{
			// A tip behind the eye can divide to a pixel inside the viewport.
			const DWORD edge = rvType->edgeAlpha << 24;
			const DWORD core = rvType->boltAlpha << 24;
			const auto tip = vertex(laserPosition, 0, 0, edge + rvType->frontRGB);
			const float full = glm::length(laserPosition - laserVertices[2]);
			const float grown = full > 1e-3f ? mc2::fx_packet::tailFromGun(full, laserPosition, laserVertices[2], position) / full : 1.0f;
			const auto behind = [&](const glm::vec3& p) { return laserPosition + (p - laserPosition) * grown; };
			const auto left = vertex(behind(laserVertices[0]), 0, 0, edge + rvType->midEdgeRGB);
			const auto right = vertex(behind(laserVertices[1]), 0, 0, edge + rvType->midEdgeRGB);
			const auto tail = vertex(behind(laserVertices[2]), 0, 0, edge + rvType->backRGB);
			const auto center = vertex(behind(laserVertices[3]), 0, 0, core + rvType->middleRGB);

			if (useImmediate)
			{
				gos_SetRenderState( gos_State_Texture, 0 );

				//--------------------------------
				//Set States for Software Renderer
				if (Environment.Renderer == 3)
				{
					gos_SetRenderState( gos_State_AlphaMode, gos_Alpha_OneZero);
					gos_SetRenderState( gos_State_ShadeMode, gos_ShadeGouraud);
					gos_SetRenderState( gos_State_MonoEnable, 1);
					gos_SetRenderState( gos_State_Perspective, 0);
					gos_SetRenderState( gos_State_Clipping, 0);
					gos_SetRenderState( gos_State_AlphaTest, 0);
					gos_SetRenderState( gos_State_Specular, 0);
					gos_SetRenderState( gos_State_Dither, 0);
					gos_SetRenderState( gos_State_TextureMapBlend, gos_BlendModulateAlpha);
					gos_SetRenderState( gos_State_Filter, gos_FilterNone);
					gos_SetRenderState( gos_State_TextureAddress, gos_TextureClamp );
				}
				else
				{
					gos_SetRenderState( gos_State_AlphaMode, gos_Alpha_OneZero);
					gos_SetRenderState( gos_State_ShadeMode, gos_ShadeGouraud);
					gos_SetRenderState( gos_State_MonoEnable, 0);
					gos_SetRenderState( gos_State_Perspective, 1);
					gos_SetRenderState( gos_State_Clipping, 2);
					gos_SetRenderState( gos_State_AlphaTest, 0);
					gos_SetRenderState( gos_State_Specular, 0);
					gos_SetRenderState( gos_State_Dither, 1);
					gos_SetRenderState( gos_State_TextureMapBlend, gos_BlendModulateAlpha);
					gos_SetRenderState( gos_State_Filter, gos_FilterBiLinear);
					gos_SetRenderState( gos_State_TextureAddress, gos_TextureClamp );
				}
			}
			drawTriangle({tip, left, center}, false);
			drawTriangle({tip, right, center}, false);
			drawTriangle({center, left, tail}, false);
			drawTriangle({center, right, tail}, false);
		}
		else if (!hitTarget && rvType->isBeam)
		{
            const float dist = glm::length(view.aux[1] - position);
            const float repeat = rvType->uvRepeat * dist / rvType->unitLength;
            const auto drawBeam = [&](const glm::vec3* ribbon) {
                const auto a = vertex(ribbon[0], startUV, 0, (rvType->edgeAlpha << 24) + rvType->midEdgeRGB);
                const auto b = vertex(ribbon[1], startUV, 0.999999f, (rvType->boltAlpha << 24) + rvType->midEdgeRGB);
                const auto c = vertex(ribbon[2], startUV + repeat, 0, (rvType->edgeAlpha << 24) + rvType->middleRGB);
                const auto d = vertex(ribbon[3], startUV + repeat, 0.999999f, (rvType->boltAlpha << 24) + rvType->middleRGB);
                drawTriangle({a, c, d}, true);
                drawTriangle({a, b, d}, true);
            };

			const bool procedural = rvType->beamPayload != 0 && mc2::options::current().proceduralBeams && mc2_vk_vfx_island_enabled();
			if (procedural)
			{
				// Resolution-independent beam: the VFX island draws it at swapchain resolution, depth-tested, with the
				// cross-section evaluated in vfx_particle.frag (see beam_vfx.h).
				const auto rgb = [](uint32_t c, float* out) {
					out[0] = ((c >> 16) & 255) / 255.0f; out[1] = ((c >> 8) & 255) / 255.0f; out[2] = (c & 255) / 255.0f; };
				float edge[2][2][2][3], startRgb[3], endRgb[3];
				const glm::vec3* ribbons[2] = {laserVertices, laserSide};
				for (int r = 0; r < 2; ++r)
					for (int e = 0; e < 4; ++e)	// ribbon[0],[1] = start edges, [2],[3] = end edges
					{
						const glm::vec3& p = ribbons[r][e];
						float* out = edge[r][e / 2][e % 2];
						out[0] = p.x; out[1] = p.y; out[2] = p.z;
					}
				rgb(rvType->midEdgeRGB, startRgb);
				rgb(rvType->middleRGB, endRgb);
				// One solid round tube: the beam's body (lumps, seams and gaps are shaded in vfx_particle.frag)
				const float radius = 0.5f * glm::length(laserVertices[1] - laserVertices[0]) * mc2::beam_vfx::kTubeRadius;
				static mc2::beam_vfx::Tube tube;
				mc2::beam_vfx::buildTube(tube, edge, startRgb, endRgb, radius);
				if (tube.numVerts)
					gos_tube_ribbon_enqueue(&tube.position[0][0], &tube.color[0][0], &tube.uv[0][0], tube.numVerts, tube.index, tube.numIndices, 0,
						mc2::beam_vfx::blendWord(rvType->beamPayload));
			}
			else
			{
			if (useImmediate)
			{
				gos_SetRenderState( gos_State_Texture, 0 );

				//--------------------------------
				//Set States for Software Renderer
				if (Environment.Renderer == 3)
				{
					gos_SetRenderState( gos_State_AlphaMode, gos_Alpha_OneInvAlpha);
					gos_SetRenderState( gos_State_ShadeMode, gos_ShadeGouraud);
					gos_SetRenderState( gos_State_MonoEnable, 1);
					gos_SetRenderState( gos_State_Perspective, 0);
					gos_SetRenderState( gos_State_Clipping, 1);
					gos_SetRenderState( gos_State_AlphaTest, 0);
					gos_SetRenderState( gos_State_Specular, 0);
					gos_SetRenderState( gos_State_Dither, 0);
					gos_SetRenderState( gos_State_TextureMapBlend, gos_BlendModulateAlpha);
					gos_SetRenderState( gos_State_Filter, gos_FilterNone);
					gos_SetRenderState( gos_State_TextureAddress, gos_TextureWrap );
					gos_SetRenderState( gos_State_ZCompare, 1);
					gos_SetRenderState(	gos_State_ZWrite, 0);
				}
				else
				{
					// VK-FIELD-VFX-3 (look-restore): the VK HUD tail now composites the
					// native effect blend AlphaMode OneInvAlpha(4) as a textured tri-batch
					// (vkHudDrawRepresentable accepts 4 + effect sprites carry an rgba mirror),
					// so the beam renders with its real additive-style blend just like GL.
					// Round-2's AlphaInvAlpha(3) remap is retired — it was the "weird laser".
					gos_SetRenderState( gos_State_AlphaMode, gos_Alpha_OneInvAlpha);
					gos_SetRenderState( gos_State_ShadeMode, gos_ShadeGouraud);
					gos_SetRenderState( gos_State_MonoEnable, 0);
					gos_SetRenderState( gos_State_Perspective, 1);
					gos_SetRenderState( gos_State_Clipping, 1);
					gos_SetRenderState( gos_State_AlphaTest, 0);
					gos_SetRenderState( gos_State_Specular, 0);
					gos_SetRenderState( gos_State_Dither, 1);
					gos_SetRenderState( gos_State_TextureMapBlend, gos_BlendModulateAlpha);
					gos_SetRenderState( gos_State_Filter, gos_FilterBiLinear);
					gos_SetRenderState( gos_State_TextureAddress, gos_TextureWrap );
					gos_SetRenderState( gos_State_ZCompare, 1);
					gos_SetRenderState(	gos_State_ZWrite, 0);
				}
			
				// The beam renders TEXTURED under the VK route too: the beam sprite is a
				// BC7 .ktx2 sidecar, whose RGBA8 mirror flushHUDBatch decodes from the
				// texture's blocks on first use (gosTexture::ensureRgbaMirror), and
				// if that ever fails the tail drops an AlphaMode-4 tri-batch to
				// untextured vertex-coloured (round-3's proven look) instead of
				// declining — the beam can no longer vanish. GL / umbrella-off
				// behaviour unchanged (this is the stock textured state-set).
				if (gosTextureHandle != 0xffffffff)
					gos_SetRenderState( gos_State_Texture,gosTextureHandle);
				else
					gos_SetRenderState( gos_State_Texture,0);

            }
            drawBeam(laserVertices);
            drawBeam(laserSide);
			}


			if (gosEffect)
			{
				glm::vec3 actualPosition;
				glm::vec3 hotSpot = view.aux[1];
	
				mc2ToRender(actualPosition, hotSpot);	//Play the beam hitting effect at the hit location
				
				glm::mat4 	shapeOrigin;
				glm::mat4	localToWorld;
				glm::mat4	localResult;
				
				mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
				mc2::math::buildTranslation(shapeOrigin, actualPosition);
				
				glm::quat effectRot;
				effectRot = mc2::math::quatFromEuler(mc2::math::Euler(0.0f,effectHeading * DEGREES_TO_RADS,0.0f));
				localToWorld = mc2::math::multiply(gosFX::Effect_Against_Motion, effectRot);
				localResult = localToWorld * shapeOrigin;
				
				drawInfo.m_parentToWorld = &localResult;
		 
				if (!MLRVertexLimitReached)
					{ mc2_hitch2::Scope zFx("fx.gosfx"); gosEffect->Draw(&drawInfo); }
			}
		}
		else if (gosEffect)
		{
			glm::vec3 actualPosition;
			mc2ToRender(actualPosition, laserPosition);
			
			glm::mat4 	shapeOrigin;
			glm::mat4	localToWorld;
			glm::mat4	localResult;
			
			mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
			mc2::math::buildTranslation(shapeOrigin, actualPosition);
			
			glm::quat effectRot;
			effectRot = mc2::math::quatFromEuler(mc2::math::Euler(0.0f,effectHeading * DEGREES_TO_RADS,0.0f));
			localToWorld = mc2::math::multiply(gosFX::Effect_Against_Motion, effectRot);
			localResult = localToWorld * shapeOrigin;
			
 			drawInfo.m_parentToWorld = &localResult;
	 
			const bool ppcOwn = rvType->ppcArcs && mc2::options::current().proceduralBeams && mc2_vk_vfx_island_enabled();   // the procedural-beams option: the accepted tube replaces the stock tube trail
			if (!MLRVertexLimitReached && !ppcOwn)
				{ mc2_hitch2::Scope zFx("fx.gosfx"); const mc2::particles::Batcher::AtShooter atShooter; gosEffect->Draw(&drawInfo); }

			// Procedural PPC (ProceduralBeams option): blue-white HDR core and lightning arcs around the bolt, from its own head/tail (no history).
			if (ppcOwn)
			{
				static mc2::ppc_arcs::Mesh mesh;
				const float head[3] = {laserPosition.x, laserPosition.y, laserPosition.z};
				const float tail[3] = {laserVertices[2].x, laserVertices[2].y, laserVertices[2].z};
				const float rgb[3] = {((rvType->middleRGB >> 16) & 255) / 255.0f, ((rvType->middleRGB >> 8) & 255) / 255.0f, (rvType->middleRGB & 255) / 255.0f};
				const float len = glm::length(laserPosition - laserVertices[2]);
				// Tuning as fractions of the bolt length: coreW, arcRadius, arcW, trail.
				static constexpr std::array<float, 4> tune = {0.10f, 0.065f, 0.05f, 2.0f};
				const float trail = std::max(mc2::fx_packet::tailFromGun(tune[3] * len, laserPosition, laserVertices[2], position), 0.1f * len);
				mc2::ppc_arcs::buildCore(mesh, head, tail, tune[0] * len, trail, rgb);
				if (mesh.numVerts)
					gos_tube_ribbon_enqueue(&mesh.position[0][0], &mesh.color[0][0], &mesh.uv[0][0], mesh.numVerts, mesh.index, mesh.numIndices, 0,
						mc2::beam_vfx::blendWord(mc2::beam_vfx::packPayload(mc2::ppc_arcs::kProfileCore, 0.0f, 0.0f, 0.0f)));
				mc2::ppc_arcs::buildArcs(mesh, head, tail, tune[1] * len, trail * 1.1f, tune[2] * len, 0.3f * len, 1u, rgb);
				if (mesh.numVerts)
					gos_tube_ribbon_enqueue(&mesh.position[0][0], &mesh.color[0][0], &mesh.uv[0][0], mesh.numVerts, mesh.index, mesh.numIndices, 0,
						mc2::beam_vfx::blendWord(mc2::beam_vfx::packPayload(mc2::ppc_arcs::kProfileArc, 0.0f, 0.0f, 0.0f)));
			}
		}
		
		if (muzzleEffect)
		{
			glm::vec3 mPosition;
			mc2ToRender(mPosition, position);
			
			glm::mat4 	shapeOrigin;
			glm::mat4	localToWorld;
			glm::mat4	localResult;
			
			mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
			mc2::math::buildTranslation(shapeOrigin, mPosition);
			
			glm::quat effectRot = mc2::math::quatFromEuler(mc2::math::Euler(0.0f, view.value[1] * DEGREES_TO_RADS,0.0f));

			localToWorld = mc2::math::multiply(gosFX::Effect_Into_Motion, effectRot);
			localResult = localToWorld * shapeOrigin;
		
 			drawInfo.m_parentToWorld = &localResult;
	 
			if (!MLRVertexLimitReached)
				{ mc2_hitch2::Scope zFx("fx.gosfx"); const mc2::particles::Batcher::AtShooter atShooter; muzzleEffect->Draw(&drawInfo); }
		}

		if (hitEffect && hitTarget && view.executed(2))
		{
			glm::vec3 hotSpot = view.aux[1];

			glm::vec3 tPosition;
			mc2ToRender(tPosition, hotSpot);
			
			glm::mat4 	shapeOrigin;
			glm::mat4	localToWorld;
			
			mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
			mc2::math::buildTranslation(shapeOrigin, tPosition);
			
			drawInfo.m_parentToWorld = &shapeOrigin;
	 
			if (!MLRVertexLimitReached)
				{ mc2_hitch2::Scope zFx("fx.gosfx"); hitEffect->Draw(&drawInfo); }
		}

		if (missEffect && hitTarget && view.executed(3))
		{
			glm::vec3 hotSpot = view.aux[2];
			
			glm::vec3 tPosition;
			mc2ToRender(tPosition, hotSpot);
			
			glm::mat4 	shapeOrigin;
			glm::mat4	localToWorld;
			
			mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
			mc2::math::buildTranslation(shapeOrigin, tPosition);
			
			drawInfo.m_parentToWorld = &shapeOrigin;
	 
			if (!MLRVertexLimitReached)
				{ mc2_hitch2::Scope zFx("fx.gosfx"); missEffect->Draw(&drawInfo); }
		}

		if (waterMissEffect && hitTarget && view.executed(4))
		{
			glm::vec3 hotSpot = view.aux[2];
			
			glm::vec3 tPosition;
			tPosition.x = -hotSpot.x;
			tPosition.y = Terrain::waterElevation; 
			tPosition.z = hotSpot.y;
			
			glm::mat4 	shapeOrigin;
			glm::mat4	localToWorld;
			
			mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
			mc2::math::buildTranslation(shapeOrigin, tPosition);
			
			drawInfo.m_parentToWorld = &shapeOrigin;
	 
			if (!MLRVertexLimitReached)
				{ mc2_hitch2::Scope zFx("fx.gosfx"); waterMissEffect->Draw(&drawInfo); }
		}
	}
}
