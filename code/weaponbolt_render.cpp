// WeaponBolt: bolt rendering and the VK VFX immediate-draw gates it reads.
// Declared in the class headers; shared names in weaponbolt_internal.h.
#include <cmath>  // before any other include: which sqrt/pow overload a call binds must not depend on include order
#include <algorithm>
#include <cstdio>
#include "weaponbolt_internal.h"
#include "../RenderCore/axis_convert.h"
#include "cmponent.h"
#include "../GameOS/gameos/beam_lights.h"
#include "beam_clip.h"
#include "missile_model.h"
#include "../GameOS/gameos/gos_particle_bridge.h"
extern "C" { extern int g_mmDiagMissile; }   // TEMP diag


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
static glm::vec3 boltTargetHotSpot (const glm::vec3& raw, GameObjectWatchID targetWID, int32_t targetHotSpot)
{
	glm::vec3 hotSpot = raw;
	GameObjectPtr target = ObjectManager->getByWatchID(targetWID);
	if (target)
	{
		if (!target->isMech())
		{
			hotSpot = target->getPositionFromHS(targetHotSpot);
		}
		else
		{
			if (targetHotSpot)
				hotSpot = target->appearance->getHitNodeLeft();
			else
				hotSpot = target->appearance->getHitNodeRight();
		}
	}
	return hotSpot;
}

void WeaponBolt::extractFxPacket (mc2::render_view::RenderList& list)
{
	mc2::render_view::FxPacket& view = list.fx.emplace_back();
	view.kind = mc2::render_view::FxPacket::Kind::Bolt;
	view.position = position;
	view.watchId = getWatchID(false);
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
		view.aux[1] = boltTargetHotSpot(*targetPosition, targetWID, targetHotSpot);
	}
	// Draw with the same flight heading as Execute, not GameObject's base facing.
	const bool missile = weaponShot.masterId >= 0 &&
		MasterComponent::masterList[weaponShot.masterId].getForm() == COMPONENT_FORM_WEAPON_MISSILE;
	view.value[0] = targetPosition ? -world_angle_between(visualPosition, missile ? view.aux[1] : *targetPosition) : rotation;
	GameObjectPtr myOwner = ObjectManager->getByWatchID(ownerWID);
	view.value[1] = myOwner ? myOwner->getRotation() : 0.0f;
	for (int i = 0; i < 4; i++)
	{
		view.bolt.laserVertices[i] = laserVertices[i];
		view.bolt.laserSide[i] = laserSide[i];
	}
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
		const auto kind = mc2::missile_model::kindForComponentName(master.getName());
		if (kind != mc2::missile_model::Kind::None && mc2::missile_model::load(kind))
		{
			const long count = mc2::missile_model::rocketCountForName(master.getName());
			// A missile bolt travels at twice the type's velocity: its flight time paces the ripple fire.
			view.missileFlight = std::clamp(glm::length(view.aux[1] - position) / std::max(2.0f * type->velocity, 1.0f), 0.3f, 20.0f);
			view.missileKind = static_cast<int8_t>(kind);
			view.missileCount = static_cast<uint8_t>(std::clamp<long>(count, 1, mc2::missile_model::kMaxRockets));
			view.flags |= mc2::render_view::MissileModels;
		}
	}
}

void WeaponBolt::drawPacket (const mc2::render_view::FxPacket& view, const mc2::render_view::RenderList& list)
{
	auto* const gosEffect = list.effect(view.effects[0]);
	auto* const muzzleEffect = list.effect(view.effects[1]);
	auto* const hitEffect = list.effect(view.effects[2]);
	auto* const missEffect = list.effect(view.effects[3]);
	auto* const waterMissEffect = list.effect(view.effects[4]);
	if (view.has(mc2::render_view::Visible))
	{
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
		if (view.has(mc2::render_view::MissileModels) && !hitTarget)
		{
			const auto* loaded = mc2::missile_model::load(static_cast<mc2::missile_model::Kind>(view.missileKind));
			if (loaded)
			{
				namespace mm = mc2::missile_model;
				modelsDrawn = true;
				mm::SalvoInput in;
				in.seed = view.watchId; in.launch = position; in.target = view.aux[1]; in.current = laserPosition;
				// One salvo is several bolts fired together: they ripple as one, in watch id order.
				int siblings = 0, before = 0;
				for (const auto& other : list.fx)
					if (other.kind == mc2::render_view::FxPacket::Kind::Bolt && other.has(mc2::render_view::MissileModels) &&
						other.missileKind == view.missileKind && other.aux[2] == view.aux[2])
					{
						++siblings;
						if (other.watchId < view.watchId) before += other.missileCount;
					}
				in.count = std::min(siblings, mm::kMaxRockets) * std::max<int>(view.missileCount, 1);
				in.count = std::min(in.count, mm::kMaxRockets);
				in.first = std::min(before, in.count - 1);
				in.flight = view.missileFlight;
				mm::Rocket rockets[mm::kMaxRockets];
				const int n = mm::salvoRockets(in, rockets, mm::kMaxRockets);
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
				const auto addVertex = [&](const glm::vec3& p, float r, float g, float b, float a) {
					glm::vec3 render;
					mc2ToRender(render, p);
					pos.insert(pos.end(), {render.x, render.y, render.z});
					col.insert(col.end(), {r, g, b, a});
					uvs.insert(uvs.end(), {0.0f, 0.0f});
					return static_cast<unsigned short>(pos.size() / 3 - 1);
				};
				const auto room = [&](size_t verts) { return pos.size() / 3 + verts < 60000; };
				size_t mmDiagVerts[3] = {};   // TEMP diag
				const auto tri = [&](unsigned short a, unsigned short b, unsigned short c) { idx.insert(idx.end(), {a, b, c}); };
				// Island blend recipes: 0 alpha, 2 additive (ONE/ONE), 3 opaque with depth write.
				const auto submit = [&](int blend) {
					static const bool mmAlpha = std::getenv("MC2_MMDIAG_ALPHA") != nullptr;   // TEMP diag
					if (mmAlpha) blend = blend == 0 ? 0 : 1;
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

				// 1) smoke ribbon per rocket: its own earlier path, no stored history. Five vertices across with zero alpha at the
				//    edges give soft sides; thin at the nozzle, widening and fading to nothing kSmokeSeconds behind the rocket.
				constexpr int kS = mm::kSmokeSamples;
				constexpr float kAcross[5] = {-1.0f, -0.45f, 0.0f, 0.45f, 1.0f};
				for (int r = 0; r < n && room(5 * (kS + 1)); ++r)
				{
					const float vary = mm::hash01(in.seed * 977u + rockets[r].index);
					const float seconds = mm::kSmokeSeconds * (0.8f + 0.4f * vary);
					const float stepFraction = (seconds / kS) / std::max(rockets[r].flight, 0.1f);
					unsigned short prev[5] = {};
					bool havePrev = false;
					for (int k = 0; k <= kS; ++k)
					{
						const float q = rockets[r].launched - stepFraction * static_cast<float>(k);
						if (q < 0.0f) break;		// not flown yet: the trail ends in the launcher
						const glm::vec3 pt = mm::smokeAt(in, rockets[r].index, rockets[r].launched, k, stepFraction);
						const glm::vec3 seg = mm::rocketAt(in, rockets[r].index, std::min(q + 0.004f, 1.0f)) -
						                     mm::rocketAt(in, rockets[r].index, std::max(q - 0.004f, 0.0f));
						glm::vec3 side = glm::cross(seg, cam - pt);
						if (glm::length(side) < 1e-4f) { havePrev = false; continue; }
						side = glm::normalize(side);
						const float t = static_cast<float>(k) / kS;
						const float w = loaded->mesh.diameter * (0.6f + 4.5f * t) * (0.85f + 0.3f * mm::hash01(in.seed * 53u + rockets[r].index));
						const float al = 0.6f * std::pow(1.0f - t, 1.6f) * (0.85f + 0.3f * vary);
						unsigned short cur[5];
						for (int a = 0; a < 5; ++a)
							cur[a] = addVertex(pt + side * (w * kAcross[a]), 0.84f, 0.83f, 0.81f,
							                    al * (a == 0 || a == 4 ? 0.0f : (a == 2 ? 1.0f : 0.8f)));
						if (havePrev)
							for (int a = 0; a + 1 < 5; ++a) { tri(prev[a], prev[a + 1], cur[a]); tri(prev[a + 1], cur[a + 1], cur[a]); }
						for (int a = 0; a < 5; ++a) prev[a] = cur[a];
						havePrev = true;
					}
				}
				mmDiagVerts[0] = pos.size() / 3; submit(0);

				// 2) the rocket bodies: stock texture albedo and their own form shading baked into vertex colours (the island adds
				//    the scene light, shadows and fog). Opaque with depth write; back faces and sub-pixel bodies are skipped.
				const float half = loaded->mesh.length * 0.5f;
				for (int r = 0; r < n && room(loaded->mesh.tris.size()); ++r)
				{
					const glm::vec3 f = rockets[r].dir;
					if (glm::length(pixelOf(rockets[r].pos + f * half) - pixelOf(rockets[r].pos - f * half)) < 3.0f)
						continue;
					glm::vec3 rr = glm::cross(f, up);
					rr = glm::length(rr) < 1e-4f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::normalize(rr);
					const glm::vec3 uu = glm::cross(rr, f);
					const auto toWorld = [&](const glm::vec3& l) { return rockets[r].pos + f * -l.x + rr * l.y + uu * l.z; };
					const auto toDir = [&](const glm::vec3& l) { return f * -l.x + rr * l.y + uu * l.z; };
					for (size_t t = 0; t + 2 < loaded->mesh.tris.size(); t += 3)
					{
						const auto* tv = &loaded->mesh.tris[t];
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
				mmDiagVerts[1] = pos.size() / 3; submit(3);

				// 3) exhaust flare at each nozzle: a camera-facing disc about the rocket's diameter, a white-orange core inside an
				//    orange rim that falls to zero (three rings), stretched back along the exhaust. Additive, so it feeds bloom.
				constexpr int kSeg = 16;
				for (int r = 0; r < n && room(1 + 3 * kSeg); ++r)
				{
					const glm::vec3 tail = rockets[r].pos - rockets[r].dir * (loaded->mesh.length * 0.6f);
					const glm::vec3 toCam = glm::normalize(cam - tail + glm::vec3(1e-4f));
					glm::vec3 along = rockets[r].dir - toCam * glm::dot(rockets[r].dir, toCam);
					along = glm::length(along) < 1e-4f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::normalize(along);
					const glm::vec3 right = glm::cross(toCam, along);
					const float d = loaded->mesh.diameter * (0.85f + 0.3f * mm::hash01(in.seed * 977u + rockets[r].index * 3u));
					const float radius[3] = {0.55f * d, 1.1f * d, 1.8f * d};
					const float back[3] = {0.8f, 1.3f, 1.8f};
					const float cr[3] = {1.6f, 0.9f, 0.0f}, cg[3] = {1.0f, 0.42f, 0.0f}, cb[3] = {0.55f, 0.10f, 0.0f};
					const auto centre = addVertex(tail, 2.6f, 2.3f, 1.7f, 1.0f);
					unsigned short first[3] = {}, prev[3] = {};
					for (int sgm = 0; sgm < kSeg; ++sgm)
					{
						const float a = 6.2831853f * static_cast<float>(sgm) / kSeg;
						unsigned short cur[3];
						for (int ring = 0; ring < 3; ++ring)
							cur[ring] = addVertex(tail + right * (std::cos(a) * radius[ring]) +
							                      along * ((std::sin(a) * 0.5f - 0.5f) * radius[ring] * back[ring]), cr[ring], cg[ring], cb[ring], 1.0f);
						if (sgm == 0) for (int ring = 0; ring < 3; ++ring) first[ring] = cur[ring];
						else
						{
							tri(centre, prev[0], cur[0]);
							for (int ring = 0; ring + 1 < 3; ++ring)
							{
								tri(prev[ring], cur[ring], cur[ring + 1]); tri(prev[ring], cur[ring + 1], prev[ring + 1]);
							}
						}
						for (int ring = 0; ring < 3; ++ring) prev[ring] = cur[ring];
					}
					tri(centre, prev[0], first[0]);
					for (int ring = 0; ring + 1 < 3; ++ring)
					{
						tri(prev[ring], first[ring], first[ring + 1]); tri(prev[ring], first[ring + 1], prev[ring + 1]);
					}
				}
				mmDiagVerts[2] = pos.size() / 3; submit(2);
				if (n > 0 && g_mmDiagMissile < 40) { ++g_mmDiagMissile; const glm::vec2 c0 = pixelOf(rockets[0].pos), c1 = pixelOf(rockets[0].pos + rockets[0].dir * half); std::fprintf(stderr, "[MMDIAG] draw n=%d flight=%.2f len=%.2f dia=%.2f tris=%zu verts=%zu,%zu,%zu r0=(%.1f,%.1f,%.1f) px0=(%.0f,%.0f) px=%.1f scale=%.3f\n", n, in.flight, loaded->mesh.length, loaded->mesh.diameter, loaded->mesh.tris.size() / 3, mmDiagVerts[0], mmDiagVerts[1], mmDiagVerts[2], rockets[0].pos.x, rockets[0].pos.y, rockets[0].pos.z, c0.x, c0.y, glm::length(c1 - c0), mm::diagScale()); }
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
			const auto left = vertex(laserVertices[0], 0, 0, edge + rvType->midEdgeRGB);
			const auto right = vertex(laserVertices[1], 0, 0, edge + rvType->midEdgeRGB);
			const auto tail = vertex(laserVertices[2], 0, 0, edge + rvType->backRGB);
			const auto center = vertex(laserVertices[3], 0, 0, core + rvType->middleRGB);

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
					gosEffect->Draw(&drawInfo);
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
	 
			if (!MLRVertexLimitReached)
				gosEffect->Draw(&drawInfo);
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
				muzzleEffect->Draw(&drawInfo);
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
				hitEffect->Draw(&drawInfo);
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
				missEffect->Draw(&drawInfo);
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
				waterMissEffect->Draw(&drawInfo);
		}
	}
}
