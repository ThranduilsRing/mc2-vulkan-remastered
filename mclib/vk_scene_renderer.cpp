#include "vk_scene_renderer.h"
// mc2::VkSceneRenderer::renderLists orchestrator, the RENDERLISTS cost spans.
// The phases it runs live in txmmgr_render_{phases,passes,overlays}.cpp; shared names in vk_scene_renderer_internal.h.
#include "vk_scene_renderer_internal.h"
#include "mc2fmt.h"
#include "effect_resources.h"
#include "../GameOS/gameos/hitch_stats.h"
#include "../GameOS/gameos/vulkan_ground_last.h"
#include "../GameOS/gameos/vulkan_vfx_island.h"  // mission-unload sprite descriptor pool chain reset

static bool isAllConcreteTerrainBatch(const gos_VERTEX* vertices, DWORD totalVertices)
{
	if (!vertices || totalVertices == 0)
		return false;

	for (DWORD vi = 0; vi < totalVertices; ++vi)
	{
		if ((vertices[vi].frgb & 0x000000ff) != 3)
			return false;
	}

	return true;
}

// Draws all textures with isTerrain set that are solid first,
// then draws all alpha with isTerrain set.
void mc2::VkSceneRenderer::vkLegacySubmitNode (RenderSubmissions& submissions, long i, uint32_t pass, uint32_t alphaTest)
{
		DWORD totalVertices = submissions.masterVertexNodes[i].numVertices;
		if (submissions.masterVertexNodes[i].currentVertex != (submissions.masterVertexNodes[i].vertices + submissions.masterVertexNodes[i].numVertices))
			totalVertices = static_cast<DWORD>((submissions.masterVertexNodes[i].currentVertex - submissions.masterVertexNodes[i].vertices));
		if (totalVertices)
		{
			Mc2LegacyMlrDraw d{};
			d.vertices = submissions.masterVertexNodes[i].vertices;
			d.vertexCount = totalVertices;
			d.texNode = static_cast<uint32_t>(submissions.masterVertexNodes[i].textureIndex);
			const DWORD gosTex = tex_resolve(submissions.masterVertexNodes[i].textureIndex);
			d.gosTexHandle = (gosTex == 0xffffffffu) ? 0u : static_cast<uint32_t>(gosTex);
			d.pass = pass;
			d.alphaTest = alphaTest;
			const auto& node = submissions.masterVertexNodes[i];
			const uint32_t source = pass == MC2_LEGACY_PASS_SHADOW ? MC2_LEGACY_BLOB :
				(node.flags & MC2_ISSPOTLGT) ? MC2_LEGACY_CONE : (node.flags & MC2_ISEFFECTS) ? MC2_LEGACY_EFFECT :
				pass == MC2_LEGACY_PASS_ALPHA ? MC2_LEGACY_ALPHA : MC2_LEGACY_SHAPE;
			uint32_t remaining = totalVertices;
			for (uint32_t c = 0; c < 3; ++c) {
				const uint32_t count = source == MC2_LEGACY_SHAPE || source == MC2_LEGACY_ALPHA ? std::min(remaining, node.vehicleVertices[c]) : 0;
				d.sourceVertices[c] = count; remaining -= count;
			}
			d.sourceVertices[source] += remaining;
			mc2_vk_legacy_shape_submit(&d);
		}
		submissions.masterVertexNodes[i].currentVertex = submissions.masterVertexNodes[i].vertices;
}

void mc2::VkSceneRenderer::vkLegacyRun (RenderSubmissions& submissions)
{
		// fog_color_ is what gosRenderer would have latched from gos_State_Fog (set in the
		// renderLists preamble: eye->currentLighting().fogColor when fog is on, else 0). The additive loops
		// clear fog themselves (the island ADD pass ignores this).
		Mc2LegacyMlrFrame ff{};
		const vec4 fcv = uint32_to_vec4(useFog ? static_cast<uint32_t>(eye->currentLighting().fogColor) : 0u);
		ff.fogColor[0] = fcv.x; ff.fogColor[1] = fcv.y; ff.fogColor[2] = fcv.z; ff.fogColor[3] = fcv.w;
		if (gosPostProcess* ppVkLeg = getGosPostProcess())
			(void)mc2_vk_legacy_shape_island_run(ppVkLeg->getWidth(), ppVkLeg->getHeight(), &ff);
}

void mc2::VkSceneRenderer::renderLists (RenderSubmissions& submissions)
{
	ZoneScopedN("textureManagerRenderLists");

	// LIGHT-CONE-MODELS-1 (B): fill the deferred cone-glow vertices into the
	// MC2_ISSPOTLGT batch. Must run before the ISSPOTLGT consumer loop below
	// and AFTER every legacy addVertices for the frame (all of which happen in
	// the object render pass, before renderLists). See mclib/cone_glow.cpp.
	{ ZoneScopedN("RL.ConeGlow"); mc2_hitch2::Scope hs("rl.coneGlow"); mc2_cone_glow::FlushFrame(); }
	{ ZoneScopedN("RL.renderListsPreamble"); mc2_hitch2::Scope hs("rl.preamble"); renderListsPreamble(submissions); }
	{ ZoneScopedN("RL.renderListsSceneDataUpload"); mc2_hitch2::Scope hs("rl.sceneData"); renderListsSceneDataUpload(submissions); }
	{ ZoneScopedN("RL.renderListsPostObjectsStateRestore"); mc2_hitch2::Scope hs("rl.stateRestore"); renderListsPostObjectsStateRestore(submissions); }
	{ mc2_hitch2::Scope hs("rl.staticPropFlush"); renderListsStaticPropRegistryFlush(submissions); }
	{ ZoneScopedN("RL.renderListsDynamicShadowPass"); mc2_hitch2::Scope hs("rl.dynShadow"); renderListsDynamicShadowPass(submissions); }
	// Terrain samples the current mover map, after its producer has submitted.
	mc2::ground_last::open();   // MC2_GROUND_LAST: drained after the opaque props and plants (renderListsGpuStaticProps), at the latest at close()
	{ ZoneScopedN("RL.TerrainFlush"); mc2_hitch2::Scope hs("rl.terrainFlush"); Terrain::flushDrawCommands(); }
	{ ZoneScopedN("RL.renderListsTerrainSolid"); mc2_hitch2::Scope hs("rl.terrainSolid"); renderListsTerrainSolid(submissions); }
	{ ZoneScopedN("RL.renderListsGpuStaticProps"); mc2_hitch2::Scope hs("rl.gpuStaticProps"); renderListsGpuStaticProps(submissions); }
	mc2::ground_last::close();
	{ ZoneScopedN("RL.renderListsOverlayBatches"); mc2_hitch2::Scope hs("rl.overlayBatches"); renderListsOverlayBatches(submissions); }
	{ ZoneScopedN("RL.renderListsOverlaysOld"); mc2_hitch2::Scope hs("rl.overlaysOld"); renderListsOverlaysOld(submissions); }
}

void mc2::VkSceneRenderer::renderLegacyGlow()
{
	mc2_cone_glow::FlushFrame();
	renderListsOverlaysOld(renderSubmissions());
}

void mc2::VkSceneRenderer::beginFrame()
{
    renderSubmissions().clearArrays();
    vkLights::resetLightData();
}

bool mc2::VkSceneRenderer::active() { return renderSubmissions().active(); }
void mc2::VkSceneRenderer::start()
{
    mc2::textures::startSources();
    renderSubmissions().start();
    vkLights::start();
    initTexResolveTable();
}
void mc2::VkSceneRenderer::shutdown()
{
    mc2::textures::flushSources(true);
    renderSubmissions().clearTextureBins();
    mc2::effects::shutdown();
    renderSubmissions().destroy();
    vkLights::shutdown();
}
void mc2::VkSceneRenderer::reset()
{
    renderSubmissions().clearTextureBins();
    invalidateTexResolveTable();
    mc2_vk_legacy_shape_island_reset();
    mc2_vk_overlay_reset();
    mc2_vk_vfx_island_reset();
}
