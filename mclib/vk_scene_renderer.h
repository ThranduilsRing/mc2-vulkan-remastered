// Native Vulkan scene pass executor. Geometry staging belongs to the submission queue.
#pragma once
#include <cstdint>
namespace mc2 { class RenderSubmissions; }
namespace mc2 {
class VkSceneRenderer {
public:
    static bool active();
    static void start();
    static void shutdown();
    static void reset();
    static void beginFrame();
		//Sends down the triangle lists
		static void renderLists (RenderSubmissions& submissions);
		// Only the legacy additive overlay batch (the lamp cone glow): flush the queued cone triangles, then run the overlay pass. For
		// hosts that draw terrain, props and mechs themselves (the toy scene).
		static void renderLegacyGlow ();

	private:
		// Passes run in the order defined by vk_scene_renderer.cpp.
		static void renderListsPreamble (RenderSubmissions& submissions);
		static void renderListsSceneDataUpload (RenderSubmissions& submissions);
		static void renderListsPostObjectsStateRestore (RenderSubmissions& submissions);
		static void renderListsStaticPropRegistryFlush (RenderSubmissions& submissions);
		static void renderListsDynamicShadowPass (RenderSubmissions& submissions);
		static void renderListsTerrainSolid (RenderSubmissions& submissions);
		static void renderListsGpuStaticProps (RenderSubmissions& submissions);
		static void renderListsOverlayBatches (RenderSubmissions& submissions);
		static void renderListsOverlaysOld (RenderSubmissions& submissions);
		// VK legacy-shape island queue / run (built with the Vulkan renderer).
		static void vkLegacySubmitNode (RenderSubmissions& submissions, long i, uint32_t pass, uint32_t alphaTest);
		static void vkLegacyRun (RenderSubmissions& submissions);
};
}
