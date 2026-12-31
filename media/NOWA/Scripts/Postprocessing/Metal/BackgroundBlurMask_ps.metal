//-------------------------------
// Background blur (BackgroundBlurComponent), pass 1: mask + downsample to half resolution.
// See BackgroundBlurMask_ps.hlsl for the description.
//-------------------------------

#include <metal_stdlib>
using namespace metal;

struct PS_INPUT
{
    float2 uv0;
};

fragment float4 main_metal
(
    PS_INPUT inPs [[stage_in]],
    float4 gl_FragCoord [[position]],
    texture2d<float> RT [[texture(0)]],
#if MSAA
    texture2d_ms<float> DepthTex [[texture(1)]]
#else
    texture2d<float> DepthTex [[texture(1)]]
#endif
)
{
    int2 maxPixel = int2((int)RT.get_width() - 1, (int)RT.get_height() - 1);
    // From the uv, not from the position: independent of the real size of the target
    int2 basePixel = max(int2(floor(inPs.uv0 * float2(RT.get_width(), RT.get_height()) - 0.5f)), int2(0, 0));

    float4 result = float4(0.0f);
    for (int i = 0; i < 4; ++i)
    {
        uint2 pixel = uint2(min(basePixel + int2(i & 1, i >> 1), maxPixel));
#if MSAA
        float rawDepth = DepthTex.read(pixel, 0).x;
#else
        float rawDepth = DepthTex.read(pixel, 0).x;
#endif
        float isBackground = (rawDepth <= 0.000001f || rawDepth >= 0.999999f) ? 1.0f : 0.0f;
        float3 color = RT.read(pixel, 0).rgb;
        result += float4(color * isBackground, isBackground);
    }
    return result * 0.25f;
}
