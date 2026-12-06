[[vk::binding(0, 0)]] Texture2DArray<float4> MonsterAtlas;
struct MonsterParameters {
    float4 Bounds;
    uint4 FrameTexels;
    uint Flip;
};
[vk::push_constant] MonsterParameters Monster;

[shader("fragment")]
float4 main(float4 position : SV_Position) : SV_Target {
    float2 local = position.xy - Monster.Bounds.xy;
    if (any(local < 0) || any(local >= Monster.Bounds.zw)) discard;
    uint2 texel = min(uint2(floor(local * (float2(Monster.FrameTexels.zw) / Monster.Bounds.zw))), Monster.FrameTexels.zw - 1);
    if (Monster.Flip != 0) texel.x = Monster.FrameTexels.z - 1 - texel.x;
    return MonsterAtlas.Load(int4(Monster.FrameTexels.xy + texel, 0, 0));
}
