#pragma once
#include "ForceGarden.h"
#include "Runtime/Gameplay/Actors/Body.h"
#include "Runtime/Gameplay/FormulaBridge/FormulaBridge.h"

namespace pixel {
// Install authored terrain once when creating the garden. A restore reuses saved terrain.
void InitializeForceGarden(World &world, FormulaBridge &formulas, ForceGardenState &garden, const Body &player);
GardenSample SampleGarden(const World &world, const ForceGardenState &garden, int64_t x, uint32_t growth);
void StepForceGarden(World &world, FormulaBridge &formulas, ForceGardenState &garden,
                    std::vector<FormulaEffectRecord> &effects);
} // namespace pixel
