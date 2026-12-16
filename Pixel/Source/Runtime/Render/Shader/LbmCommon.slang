// All velocities used inside the lattice are in cells per substep.
struct LbmParameters {
    uint2 extent;
    uint2 offset;
    float2 ambient;
    float tau;
    float blend;
    float gust;
    float phase;
    float seconds;
    uint periodic;
    float2 center;
    float2 delta;
    float radius;
    uint editCount;
    float2 background; // Original pixels/s, before conversion to lattice units.
};
[[vk::push_constant]] LbmParameters wind;

static const int2 direction[9] = {
    int2(0, 0), int2(1, 0), int2(0, 1), int2(-1, 0), int2(0, -1),
    int2(1, 1), int2(-1, 1), int2(-1, -1), int2(1, -1)
};
static const uint opposite[9] = {0, 3, 4, 1, 2, 7, 8, 5, 6};

uint planeSize() { return wind.extent.x * wind.extent.y; }

// The caller resolves physical boundaries before mapping to ring storage.
// Input is inside the window, so one subtraction suffices on either axis.
uint addressOf(uint2 local) {
    uint2 p = local + wind.offset;
    p = select(p >= wind.extent, p - wind.extent, p);
    return p.y * wind.extent.x + p.x;
}

float equilibrium(uint q, float density, float2 velocity) {
    float cu = dot(float2(direction[q]), velocity);
    float weight = q == 0 ? 4.f / 9.f : (q < 5 ? 1.f / 9.f : 1.f / 36.f);
    return weight * density * (1.f + 3.f * cu + 4.5f * cu * cu - 1.5f * dot(velocity, velocity));
}

// Test the IEEE exponent directly. Slang's isfinite helper and Metal's
// built-in overload otherwise collide when MoltenVK translates the shader.
bool finitePopulation(float value) {
    return (asuint(value) & 0x7f800000u) != 0x7f800000u;
}

float2 limitSpeed(float2 v) {
    return v * min(1.f, .2f * rsqrt(max(1.e-14f, dot(v, v))));
}
