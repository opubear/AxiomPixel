#include "LbmCommon.slang"

[[vk::binding(0, 0)]] StructuredBuffer<float> source;
[[vk::binding(1, 0)]] RWStructuredBuffer<float> destination;
[[vk::binding(2, 0)]] StructuredBuffer<uint> solid;

uint findDirection(int2 d) {
    [unroll] for (uint q = 0; q < 9; ++q)
        if (all(direction[q] == d))
            return q;
    return 0;
}

void closeCorner(uint2 local, uint slot) {
    uint2 inner = select(local == 0, uint2(1), wind.extent - 2);
    uint neighbor = addressOf(inner);
    float density = 0.f, oldDensity = 0.f;
    float2 momentum = float2(0);
    if (solid[neighbor] == 0) {
        [unroll] for (uint q = 0; q < 9; ++q) {
            density += destination[neighbor + q * planeSize()];
            float f = source[neighbor + q * planeSize()];
            oldDensity += f;
            momentum += float2(direction[q]) * f;
        }
    }
    bool inflow = any((local == 0) == (wind.ambient >= 0.f));
    float2 velocity = inflow ? wind.ambient : (oldDensity > 0.f ? limitSpeed(momentum / oldDensity) : float2(0));
    if (!(density > 0.f && finitePopulation(density)))
        density = 1.f;
    [unroll] for (uint q = 0; q < 9; ++q)
        destination[slot + q * planeSize()] = equilibrium(q, density, velocity);
}

// Group rows enumerate left, right, top and bottom. Vertical sides own
// corners, whose interior neighbors are disjoint from every boundary write.
[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint side = id.y;
    uint p = id.x;
    uint length = side < 2 ? wind.extent.y : wind.extent.x;
    if (p >= length)
        return;
    bool corner = p == 0 || p == length - 1;
    if (corner && side >= 2)
        return;

    uint2 local = uint2(side == 0 ? 0 : (side == 1 ? wind.extent.x - 1 : p),
                        side == 2 ? 0 : (side == 3 ? wind.extent.y - 1 : p));
    uint slot = addressOf(local);
    if (solid[slot] != 0)
        return;
    if (corner) {
        closeCorner(local, slot);
        return;
    }

    // Zou-He reconstruction in the local inward normal / tangent basis.
    int2 normal = side == 0 ? int2(1, 0) : side == 1 ? int2(-1, 0) : side == 2 ? int2(0, 1) : int2(0, -1);
    int2 tangent = int2(-normal.y, normal.x);
    uint e = findDirection(normal), w = opposite[e];
    uint n = findDirection(tangent), s = opposite[n];
    uint ne = findDirection(normal + tangent), sw = opposite[ne];
    uint se = findDirection(normal - tangent), nw = opposite[se];
    float f[9];
    [unroll] for (uint q = 0; q < 9; ++q)
        f[q] = destination[slot + q * planeSize()];
    float known = f[0] + f[n] + f[s] + 2.f * (f[w] + f[nw] + f[sw]);
    bool inflow = (side % 2 == 0) == (wind.ambient[side / 2] >= 0.f);
    float un = inflow ? dot(wind.ambient, float2(normal)) : 1.f - known;
    float ut = dot(wind.ambient, float2(tangent));
    float density = inflow ? known / (1.f - un) : 1.f;
    f[e] = f[w] + (2.f / 3.f) * density * un;
    f[ne] = f[sw] + .5f * (f[s] - f[n]) + density * un / 6.f + .5f * density * ut;
    f[se] = f[nw] + .5f * (f[n] - f[s]) + density * un / 6.f - .5f * density * ut;

    bool valid = density > 0.f && finitePopulation(density) && abs(un) <= .2f;
    [unroll] for (uint q = 0; q < 9; ++q)
        valid = valid && f[q] >= 0.f && finitePopulation(f[q]);
    [unroll] for (uint q = 0; q < 9; ++q)
        destination[slot + q * planeSize()] = valid ? f[q] : equilibrium(q, 1.f, wind.ambient);
}
