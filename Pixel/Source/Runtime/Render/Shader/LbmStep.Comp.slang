#include "LbmCommon.slang"

[[vk::binding(0, 0)]] StructuredBuffer<float> source;
[[vk::binding(1, 0)]] RWStructuredBuffer<float> destination;
[[vk::binding(2, 0)]] StructuredBuffer<uint> solid;

[shader("compute")]
[numthreads(32, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= wind.extent))
        return;
    uint slot = addressOf(id.xy);
    if (solid[slot] != 0)
        return;

    float f[9], density = 0.f;
    float2 momentum = float2(0);
    [unroll] for (uint q = 0; q < 9; ++q) {
        f[q] = source[slot + q * planeSize()];
        density += f[q];
        momentum += f[q] * float2(direction[q]);
    }

    float2 velocity = momentum / density;
    float2 targetVelocity = limitSpeed(lerp(velocity, wind.ambient, wind.blend));
    velocity = limitSpeed(velocity);
    float post[9], forced[9];
    bool positive = true;
    [unroll] for (uint q = 0; q < 9; ++q) {
        float eq = equilibrium(q, density, velocity);
        forced[q] = equilibrium(q, density, targetVelocity);
        post[q] = f[q] + (eq - f[q]) / wind.tau + forced[q] - eq;
        positive = positive && post[q] >= 0 && finitePopulation(post[q]);
    }

    // Each (air cell, direction) has a single writer. A wall reflects the
    // outgoing population into the opposite direction in this cell instead.
    [unroll] for (uint q = 0; q < 9; ++q) {
        int2 target = int2(id.xy) + direction[q];
        if (wind.periodic != 0) {
            target = select(target < 0, target + int2(wind.extent), target);
            target = select(target >= int2(wind.extent), target - int2(wind.extent), target);
        }
        if (all(uint2(target) < wind.extent)) {
            uint neighbor = addressOf(uint2(target));
            uint output = solid[neighbor] != 0 ? slot + opposite[q] * planeSize() : neighbor + q * planeSize();
            destination[output] = positive ? post[q] : forced[q];
        }
    }
}
