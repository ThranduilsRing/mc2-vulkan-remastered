// WeaponBolt: bolt rendering and the VK VFX immediate-draw gates it reads.
// Declared in the class headers; shared names in weaponbolt_internal.h.
#include <cmath>  // before any other include: which sqrt/pow overload a call binds must not depend on include order
#include "weaponbolt_internal.h"
#include "../RenderCore/axis_convert.h"
#include "cmponent.h"
#include "../GameOS/gameos/beam_lights.h"
#include "beam_clip.h"
#include "missile_model.h"
#include "../GameOS/gameos/gos_particle_bridge.h"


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

	{ static int s_n = 0; if (s_n < 12) { ++s_n; const int mid = weaponShot.masterId;
		const char* nm = (mid >= 0 && mid < MasterComponent::numComponents) ? MasterComponent::masterList[mid].getName() : "-";
		const auto k = mc2::missile_model::kindForComponentName(nm);
		std::fprintf(stderr, "[MISSILE_MODEL] extract master=%d name=%s missile=%d target=%d beam=%d enabled=%d kind=%d load=%d\n", mid, nm,
			missile ? 1 : 0, targetPosition ? 1 : 0, type->isBeam ? 1 : 0, mc2::missile_model::enabled() ? 1 : 0, int(k),
			k != mc2::missile_model::Kind::None ? (mc2::missile_model::load(k) ? 1 : 0) : -1); fflush(stderr); } }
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

		{ static int s_e = 0; if (s_e < 30 && view.missileKind >= 0) { ++s_e;
			std::fprintf(stderr, "[MISSILE_MODEL] pre-draw flag=%d hit=%d kind=%d count=%d\n", view.has(mc2::render_view::MissileModels) ? 1 : 0,
				hitTarget ? 1 : 0, int(view.missileKind), int(view.missileCount)); fflush(stderr); } }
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
				in.count = view.missileCount;
				mm::Rocket rockets[mm::kMaxRockets];
				const int n = mm::salvoRockets(in, rockets, mm::kMaxRockets);
				glm::vec3 camRender = eye->getCameraOrigin(), cam;
				renderToMc2(cam, camRender);
				const glm::vec3 sun = eye->sunDirection();
				const glm::vec3 key = glm::normalize(glm::vec3(sun.x, sun.y, std::max(std::fabs(sun.z), 0.5f)));
				const float chordLen = std::max(glm::length(in.target - in.launch), 1.0f);
				const glm::vec3 up(0.0f, 0.0f, 1.0f);
				{ static int s_c = 0; if (s_c < 3) { ++s_c; const auto a = eye->getPosition(), b = eye->getCameraOrigin(), c = eye->cameraOriginGL();
					std::fprintf(stderr, "[MISSILE_MODEL] cam getPosition=(%.0f %.0f %.0f) getCameraOrigin=(%.0f %.0f %.0f) originGL=(%.0f %.0f %.0f)\n",
						a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z); fflush(stderr); } }
				{ static int s_d = 0; if (s_d < 40) { ++s_d;
					std::fprintf(stderr, "[MISSILE_MODEL] draw n=%d p=%.3f chord=%.0f r0=(%.0f %.0f %.0f) cam=(%.0f %.0f %.0f) len=%.1f tris=%zu\n", n,
						mm::salvoProgress(in), chordLen, rockets[0].pos.x, rockets[0].pos.y, rockets[0].pos.z, cam.x, cam.y, cam.z,
						loaded->mesh.length, loaded->mesh.tris.size() / 3); fflush(stderr); } }

				// The VFX island takes MC2-world triangles (depth tested, fogged): one enqueue per blend recipe.
				static std::vector<float> pos, col, uvs;
				static std::vector<unsigned short> idx;
				const auto addVertex = [&](const glm::vec3& p, float r, float g, float b, float a) {
					pos.insert(pos.end(), {p.x, p.y, p.z});
					col.insert(col.end(), {r, g, b, a});
					uvs.insert(uvs.end(), {0.0f, 0.0f});
					return static_cast<unsigned short>(pos.size() / 3 - 1);
				};
				const auto room = [&](size_t verts) { return pos.size() / 3 + verts < 60000; };
				// Immediate triangles (the path the classic bolt uses): one render-state set per blend recipe (0 alpha, 2 additive, 3 opaque).
				const auto submit = [&](int blend) {
					if (!idx.empty())
					{
						gos_SetRenderState(gos_State_Texture, 0);
						gos_SetRenderState(gos_State_AlphaMode, blend == 3 ? gos_Alpha_OneZero : (blend == 2 ? gos_Alpha_OneOne : gos_Alpha_AlphaInvAlpha));
						gos_SetRenderState(gos_State_ShadeMode, gos_ShadeGouraud);
						gos_SetRenderState(gos_State_MonoEnable, 0);
						gos_SetRenderState(gos_State_Perspective, 1);
						gos_SetRenderState(gos_State_Clipping, 2);
						gos_SetRenderState(gos_State_AlphaTest, 0);
						gos_SetRenderState(gos_State_Specular, 0);
						gos_SetRenderState(gos_State_Dither, 1);
						gos_SetRenderState(gos_State_TextureMapBlend, gos_BlendModulateAlpha);
						gos_SetRenderState(gos_State_Filter, gos_FilterBiLinear);
						gos_SetRenderState(gos_State_TextureAddress, gos_TextureClamp);
						const auto packed = [&](unsigned short i) {
							const auto u8 = [](float f) { return static_cast<DWORD>(std::clamp(f, 0.0f, 1.0f) * 255.0f + 0.5f); };
							const float* c = &col[i * 4u];
							return (u8(c[3]) << 24) | (u8(c[0]) << 16) | (u8(c[1]) << 8) | u8(c[2]);
						};
						for (size_t t = 0; t + 2 < idx.size(); t += 3)
						{
							std::array<mc2::beam::Vertex, 3> v;
							for (int k = 0; k < 3; ++k)
							{
								const unsigned short i = idx[t + k];
								v[k] = vertex(glm::vec3(pos[i * 3u], pos[i * 3u + 1], pos[i * 3u + 2]), 0, 0, packed(i));
							}
							drawTriangle(v, false);
						}
					}
					pos.clear(); col.clear(); uvs.clear(); idx.clear();
				};
				const auto tri = [&](unsigned short a, unsigned short b, unsigned short c) { idx.insert(idx.end(), {a, b, c}); };

				// 1) smoke ribbon per rocket: its own earlier path positions, no stored history (alpha blend)
				const float stepFraction = 11.0f / chordLen;
				constexpr int kS = mm::kSmokeSamples;
				for (int r = 0; r < n && room(2 * (kS + 1)); ++r)
				{
					glm::vec3 pts[kS + 1];
					for (int k = 0; k <= kS; ++k)
						pts[k] = mm::smokeAt(in, rockets[r].index, rockets[r].launched, k + 2, stepFraction);
					unsigned short prevA = 0, prevB = 0; bool havePrev = false;
					for (int k = 0; k <= kS; ++k)
					{
						const glm::vec3 seg = pts[std::max(k - 1, 0)] - pts[std::min(k + 1, kS)];
						glm::vec3 side = glm::cross(seg, cam - pts[k]);
						if (glm::length(side) < 1e-4f) { havePrev = false; continue; }
						side = glm::normalize(side);
						const float w = 1.8f + 1.3f * k;
						const float al = 0.62f * std::pow(1.0f - static_cast<float>(k) / (kS + 1), 1.4f);
						const auto va = addVertex(pts[k] - side * w, 0.84f, 0.83f, 0.80f, al);
						const auto vb = addVertex(pts[k] + side * w, 0.84f, 0.83f, 0.80f, al);
						if (havePrev) { tri(prevA, prevB, va); tri(prevB, vb, va); }
						prevA = va; prevB = vb; havePrev = true;
					}
				}
				submit(0);

				// 2) the rocket meshes: stock texture albedo baked into vertex colours, lit by the scene sun (opaque, depth write)
				for (int r = 0; r < n && room(loaded->mesh.tris.size()); ++r)
				{
					const glm::vec3 f = rockets[r].dir;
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
							const float lit = std::min(1.0f, 0.42f + 0.62f * std::max(0.0f, glm::dot(nw, key)));
							ids[k] = addVertex(toWorld(tv[k].pos), tv[k].albedo.r * lit, tv[k].albedo.g * lit, tv[k].albedo.b * lit, 1.0f);
						}
						tri(ids[0], ids[1], ids[2]);
					}
				}
				submit(3);

				// 3) exhaust glow at each tail: additive fan, bright core inside a warm halo (feeds bloom)
				for (int r = 0; r < n && room(24); ++r)
				{
					const glm::vec3 tail = rockets[r].pos - rockets[r].dir * (loaded->mesh.length * 0.5f);
					const glm::vec3 toCam = glm::normalize(cam - tail + glm::vec3(1e-4f));
					glm::vec3 right = glm::cross(toCam, up);
					right = glm::length(right) < 1e-4f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::normalize(right);
					const glm::vec3 upv = glm::cross(right, toCam);
					const float flick = 0.85f + 0.3f * mm::hash01(in.seed * 977u + rockets[r].index);
					const glm::vec3 behind = -rockets[r].dir;
					const auto glow = [&](float radius, float stretch, float cr, float cg, float cb) {
						constexpr int kSeg = 10;
						const auto centre = addVertex(tail + behind * stretch, cr, cg, cb, 1.0f);
						unsigned short first = 0, prev = 0;
						for (int sgm = 0; sgm < kSeg; ++sgm)
						{
							const float a = 6.2831853f * static_cast<float>(sgm) / kSeg;
							const auto cur = addVertex(tail + (right * std::cos(a) + upv * std::sin(a)) * radius, 0.0f, 0.0f, 0.0f, 1.0f);
							if (sgm == 0) first = cur; else tri(centre, prev, cur);
							prev = cur;
						}
						tri(centre, prev, first);
					};
					glow(26.0f * flick, 18.0f, 1.0f, 0.47f, 0.16f);
					glow(11.0f * flick, 8.0f, 1.0f, 0.92f, 0.67f);
				}
				submit(2);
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
