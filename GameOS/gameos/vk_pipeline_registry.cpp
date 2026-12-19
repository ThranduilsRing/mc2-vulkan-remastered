#include "vk_pipeline_registry.h"

namespace mc2vk::pipereg {
std::vector<warm::RegistryRecipe> enumerateAll(const Environment& env, const warm::ShaderFn& shaders) {
    std::vector<warm::RegistryRecipe> out;
    enumerateTerrain(env, shaders, out);   // explicit, deterministic order: the order the game first needs the islands
    enumerateProps(env, shaders, out);
    enumerateSky(env, shaders, out);
    enumerateWater(env, shaders, out);
    enumerateImpactDecals(env, shaders, out);
    enumerateFog(env, shaders, out);
    enumerateAtmosphere(env, shaders, out);
    enumerateHzb(env, shaders, out);
    return out;
}
}
