// Shadow quality selection shared by every shadow producer and receiver.
#pragma once
#include <algorithm>
#include <cstdio>
#include <cstdint>
#include "Gates/render_options.h"
#include "mc2fmt.h"
#include "vk_render_infra.h"
namespace mc2shadow {
struct ShadowQuality {
    int level, maskCap, mapSide, windowSide;
    float maskTarget;
};
constexpr ShadowQuality qualityForLevel(int level) {
    if (level==0) return {0,4096,2048,2048,1.0f};
    if (level==1) return {1,8192,4096,4096,2.0f};
    // High. Mech shadows are ray traced on RT devices (vk_rt_scene movers): the raster mover map is the non-RT fallback at 4096.
    return {2,12288,4096,4096,1.5f};
}
constexpr ShadowQuality qualityForLimit(int level, int limit) {
    while(level>0 && qualityForLevel(level).maskCap>limit) --level;
    auto q=qualityForLevel(level);
    q.maskCap=(std::min)(q.maskCap,limit);
    q.mapSide=(std::min)(q.mapSide,limit);
    q.windowSide=(std::min)(q.windowSide,limit);
    return q;
}

// PERF-09 shadows: Options shadow quality applies live between Medium (1) and High (2). Low (0) also flips lowCost()/leanShadows(),
// which scene formats, vegetation, fog, prop texture slots and the residency budgets read once at init, so any change to or from Low
// still applies after a restart.
enum class LiveShadowDecision { None, Apply, NeedsRestart };
constexpr LiveShadowDecision liveShadowDecision(int appliedOption, int requestedOption) {
    if (appliedOption==requestedOption) return LiveShadowDecision::None;
    if (appliedOption==0 || requestedOption==0) return LiveShadowDecision::NeedsRestart;
    return LiveShadowDecision::Apply;
}

namespace detail {
inline ShadowQuality resolveShadowQuality(int requested) {
    int level=requested;
#ifdef MC2_VULKAN   // the no-Vulkan unit-test tree has no device limits or budget
    level=qualityForLimit(level,static_cast<int>(mc2vk::infra::imageLimit())).level;
    // Reserve room for the complete shadow family, including bake scratch and old/new overlap.
    while(level>0 && !mc2vk::infra::admit(level==2 ? 384ull*1024*1024 : 192ull*1024*1024)) --level;
    if(level!=requested)
        mc2::fmt::print_err("[VK_RESIDENCY v1] refused=shadow_family quality={:d} fallback=quality_{:d} reason=budget_or_device_limits\n",mc2::fmt::as_i32(requested),mc2::fmt::as_i32(level));
    return qualityForLimit(level,static_cast<int>(mc2vk::infra::imageLimit()));
#else
    return qualityForLevel(level);
#endif
}
struct ShadowQualityState {
    int option;              // the Options value the current quality was resolved from
    ShadowQuality value;
    uint32_t generation;     // bumped by each live apply
};
inline ShadowQualityState& shadowQualityState() {
    // Options are published before renderer startup. Image dimensions stay fixed until adoptShadowQuality() and are part of cook keys.
    static ShadowQualityState state=[] {
        const int option=mc2::options::current().shadowQuality;
        mc2::options::g_appliedShadowQuality=option;
        mc2::options::g_appliedBaseQuality=mc2::options::current().baseQuality;
        return ShadowQualityState{option,resolveShadowQuality(option),0};
    }();
    return state;
}
}

inline const ShadowQuality& shadowQuality() { return detail::shadowQualityState().value; }
inline int shadowQualityOption() { return detail::shadowQualityState().option; }
inline uint32_t shadowQualityGeneration() { return detail::shadowQualityState().generation; }

// Re-resolves the quality for `option`. Render owner only, and only after every object sized by the old quality is retired
// (the shadow island: apply_live_shadow_quality in vulkan_shadow_island_live.cpp); readers of shadowQuality() see the new value next.
inline const ShadowQuality& adoptShadowQuality(int option) {
    auto& state=detail::shadowQualityState();
    state.option=option;
    mc2::options::g_appliedShadowQuality=option;
    state.value=detail::resolveShadowQuality(option);
    ++state.generation;
    return state.value;
}
}
