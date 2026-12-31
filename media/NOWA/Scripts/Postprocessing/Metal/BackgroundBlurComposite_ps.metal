//-------------------------------
// Background blur (BackgroundBlurComponent), last pass: composite at full resolution.
// See BackgroundBlurComposite_ps.hlsl for the description.
//-------------------------------

#include <metal_stdlib>
using namespace metal;

struct PS_INPUT
{
    float2 uv0;
};

struct Params
{
    float strength;
};

fragment float4 main_metal
(
    PS_INPUT inPs [[stage_in]],
    float4 gl_FragCoord [[position]],
    texture2d<float> RT [[texture(0)]],
    texture2d<float> BlurTex [[texture(1)]],
#if MSAA
    texture2d_ms<float> DepthTex [[texture(2)]],
#else
    texture2d<float> DepthTex [[texture(2)]],
#endif
    sampler samplerPoint [[sampler(0)]],
    sampler samplerBilinear [[sampler(1)]],
    constant Params &params [[buffer(PARAMETER_SLOT)]]
)
{
    // From the uv and the size of the scene texture, not from the position: independent of the target size
    uint2 rtSize = uint2(RT.get_width(), RT.get_height());
    uint2 pixel = min(uint2(inPs.uv0 * float2(rtSize)), rtSize - uint2(1, 1));
    float4 sceneColor = RT.read(pixel, 0);
#if MSAA
    float rawDepth = DepthTex.read(pixel, 0).x;
#else
    float rawDepth = DepthTex.read(pixel, 0).x;
#endif
    if (rawDepth > 0.000001f && rawDepth < 0.999999f)
    {
        return sceneColor;
    }

    float4 blurred = BlurTex.sample(samplerBilinear, inPs.uv0);
    float3 background = blurred.rgb / max(blurred.a, 0.0001f);
    // Fade out where only very few background pixels were around (thin gaps between platforms).
    float coverage = saturate(blurred.a * 4.0f);
    return float4(mix(sceneColor.rgb, background, params.strength * coverage), sceneColor.a);
}
