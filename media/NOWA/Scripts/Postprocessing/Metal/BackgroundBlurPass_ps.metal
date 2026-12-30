//-------------------------------
// Background blur (BackgroundBlurComponent), pass 2 - 5: separable 9 tap gaussian blur on rgba.
// See BackgroundBlurPass_ps.hlsl for the description.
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

    float4 color = RT.sample(samplerBilinear, inPs.uv0) * weights[0];
    for (int i = 1; i < 5; ++i)
    {
        float2 offset = stepUv * (float)i;
        color += RT.sample(samplerBilinear, inPs.uv0 + offset) * weights[i];
        color += RT.sample(samplerBilinear, inPs.uv0 - offset) * weights[i];
    }
    return color;
}
