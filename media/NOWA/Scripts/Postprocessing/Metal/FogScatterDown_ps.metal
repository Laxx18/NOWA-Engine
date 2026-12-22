//-------------------------------
// Fog multi scatter (CompositorEffectFogComponent), pass 1: downsample of the scene colour to quarter resolution.
// See FogScatterDown_ps.hlsl for the description.
//-------------------------------

#include <metal_stdlib>
using namespace metal;

struct PS_INPUT
{
    float2 uv0;
};

static float karisWeight(float3 c)
{
    return 1.0f / (1.0f + dot(c, float3(0.2126f, 0.7152f, 0.0722f)));
}

fragment float4 main_metal
(
    PS_INPUT inPs [[stage_in]],
    texture2d<float> RT [[texture(0)]],
    sampler samplerBilinear [[sampler(0)]]
)
{
    float2 texel = float2(1.0f / (float)RT.get_width(), 1.0f / (float)RT.get_height());

    float3 c0 = RT.sample(samplerBilinear, inPs.uv0 + texel * float2(-1.0f, -1.0f)).rgb;
    float3 c1 = RT.sample(samplerBilinear, inPs.uv0 + texel * float2( 1.0f, -1.0f)).rgb;
    float3 c2 = RT.sample(samplerBilinear, inPs.uv0 + texel * float2(-1.0f,  1.0f)).rgb;
    float3 c3 = RT.sample(samplerBilinear, inPs.uv0 + texel * float2( 1.0f,  1.0f)).rgb;

    float w0 = karisWeight(c0);
    float w1 = karisWeight(c1);
    float w2 = karisWeight(c2);
    float w3 = karisWeight(c3);

    float3 color = (c0 * w0 + c1 * w1 + c2 * w2 + c3 * w3) / (w0 + w1 + w2 + w3);
    return float4(color, 1.0f);
}
