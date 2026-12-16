#include "LbmCommon.slang"

[[vk::binding(0, 0)]] StructuredBuffer<float> populations;
[[vk::binding(1, 0)]] RWStructuredBuffer<float2> velocity;
[[vk::binding(2, 0)]] StructuredBuffer<uint> solid;

[shader("compute")]
[numthreads(32, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= wind.extent))
        return;
    uint index = id.y * wind.extent.x + id.x;
    uint slot = addressOf(id.xy);
    if (solid[slot] != 0) {
        velocity[index] = float2(0);
        return;
    }
    float density = 0.f;
    float2 momentum = float2(0);
    [unroll] for (uint q = 0; q < 9; ++q) {
        float f = populations[slot + q * planeSize()];
        density += f;
        momentum += f * float2(direction[q]);
    }
    // Recover the prescribed background within FP32 moment error. In particular
    // a uniform 30 px/s flow must stay on the material dead-zone boundary.
    // Only the host snapshot is corrected, never the evolving populations.
    float2 lattice = momentum / density;
    velocity[index] = select(abs(lattice - wind.ambient) <= 1.e-6f, wind.background, lattice / wind.seconds);
}
