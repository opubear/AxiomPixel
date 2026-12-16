#include "LbmCommon.slang"

[[vk::binding(0, 0)]] StructuredBuffer<uint> edits;
[[vk::binding(1, 0)]] RWStructuredBuffer<float> populations;
[[vk::binding(2, 0)]] RWStructuredBuffer<uint> solid;

[shader("compute")]
[numthreads(256, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    bool impulse = wind.radius > 0;
    if (id.x >= (impulse ? planeSize() : wind.editCount))
        return;

    uint edit = impulse ? 0 : edits[id.x];
    uint index = impulse ? id.x : edit >> 2;
    uint2 local = uint2(index % wind.extent.x, index / wind.extent.x);
    uint slot = addressOf(local);
    float density = 1.f;
    float2 velocity = float2(0);
    if (impulse) {
        if (solid[slot] != 0)
            return;
        float2 distance = float2(local) + .5f - wind.center;
        if (wind.periodic != 0)
            distance -= round(distance / float2(wind.extent)) * float2(wind.extent);
        distance /= wind.radius;
        float weight = 1.f - dot(distance, distance);
        if (weight <= 0.f)
            return;

        density = 0.f;
        [unroll] for (uint q = 0; q < 9; ++q) {
            float f = populations[slot + q * planeSize()];
            density += f;
            velocity += f * float2(direction[q]);
        }
        velocity = limitSpeed(velocity / density + wind.delta * (weight * weight));
    } else {
        solid[slot] = edit & 1u;
        if ((edit & 3u) == 2u) {
            float2 angle = (float2(local.yx) + .5f) * (6.28318530718f / float2(wind.extent.yx));
            velocity = wind.ambient + wind.gust * sin(angle + float2(wind.phase, -wind.phase));
        }
    }
    [unroll] for (uint q = 0; q < 9; ++q)
        populations[slot + q * planeSize()] = equilibrium(q, density, velocity);
}
