//-------------------------------
// Fog multi scatter (CompositorEffectFogComponent), pass 2 + 3: separable 9 tap gaussian blur (sigma = 2 taps).
// See FogScatterBlur_ps.hlsl for the description.
//-------------------------------

#include <metal_stdlib>
using namespace metal;

struct PS_INPUT
{
    float2 uv0;
};

struct Params
{
    float2 blurDirection;
    float  blurStep;
};

fragment float4 main_metal
(
    PS_INPUT inPs [[stage_in]],
    texture2d<float> RT [[texture(0)]],
    sampler samplerBilinear [[sampler(0)]],
    constant Params &params [[buffer(PARAMETER_SLOT)]]
)
{
    float2 size = float2((float)RT.get_width(), (float)RT.get_height());
    float2 stepUv = params.blurDirection * float2(params.blurStep * size.y / size.x, params.blurStep);

    // Gaussian weights for the offsets 0..4 (sigma 2), normalised.
    const float weights[5] = { 0.2042f, 0.1802f, 0.1238f, 0.0663f, 0.0276f };

    float3 color = RT.sample(samplerBilinear, inPs.uv0).rgb * weights[0];
    for (int i = 1; i < 5; ++i)
    {
        float2 offset = stepUv * (float)i;
        color += RT.sample(samplerBilinear, inPs.uv0 + offset).rgb * weights[i];
        color += RT.sample(samplerBilinear, inPs.uv0 - offset).rgb * weights[i];
    }
    return float4(color, 1.0f);
}
