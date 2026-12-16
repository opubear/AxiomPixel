#pragma once
#include "Runtime/Simulation/World/Environment/Wind/LbmCompute.h"
#include <memory>

class DynamicRHI;

namespace pixel::render {
std::unique_ptr<LbmCompute> CreateLbmDevice(DynamicRHI &rhi);
} // namespace pixel::render
