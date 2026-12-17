// Stock missile models for salvo presentation: loads the stock mech-lab component .ase + .tga once and hands out the cut mesh.
#pragma once
#include "missile_model_core.h"
#include "../mclib/dstd.h"
#include <functional>
#include <optional>

namespace mc2::missile_model {
struct Loaded { Mesh mesh; bool ok = false; };
// Main thread only (call from extract). nullopt while the stock model is missing: the caller keeps the classic look.
std::optional<std::reference_wrapper<const Loaded>> load(Kind kind);
// Player option (options.cfg MissileModels; MC2_OPTIONS_OVERRIDE="MissileModels=0" for dev).
bool enabled();
// rocketsPerBolt(name, MC2_MISSILE_SALVO_PER_BOLT) (missile_model_core.h): 1 with the gate on, the legacy rack size per
// bolt with it off (default; the shipped look until the owner OKs the change). Game (weaponbolt_render) and toy (toy_fx).
int rocketsPerBolt(std::string_view weaponName);
}
