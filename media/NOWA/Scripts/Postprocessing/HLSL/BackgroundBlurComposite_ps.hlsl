//-------------------------------
// Background blur (BackgroundBlurComponent), last pass: composite at full resolution.
//
// Background pixels (depth = far plane, reverse depth: 0) get the blurred background colour (rgb / a of the blurred mask), mixed by 'strength'.
// All other pixels (platforms, characters, items) are passed through unchanged, so the level stays sharp and gets no halo.
// MSAA=1 (material Postprocess/BackgroundBlurCompositeMsaa): the depth buffer is a multisampled texture, sample 0 is read.
//-------------------------------

Texture2D<float4> RT : register(t0);
Texture2D<float4> BlurTex : register(t1);
#if MSAA
Texture2DMS<float> DepthTex : register(t2);
#else
Texture2D<float> DepthTex : register(t2);
#endif

SamplerState samplerPoint : register(s0);
SamplerState samplerBilinear : register(s1);

struct PS_INPUT
{
    float2 uv0 : TEXCOORD0;
};

float4 main
(
    PS_INPUT inPs,
    float4 gl_FragCoord : SV_Position,
    uniform float strength
) : SV_Target
{
    // The pixel comes from the uv and the size of the scene texture, not from SV_Position (independent of the target size)
    float width;
    float height;
    RT.GetDimensions(width, height);
    int2 pixel = min(int2(inPs.uv0 * float2(width, height)), int2((int)width - 1, (int)height - 1));
    float4 sceneColor = RT.Load(int3(pixel, 0));
#if MSAA
    float rawDepth = DepthTex.Load(pixel, 0).x;
#else
    float rawDepth = DepthTex.Load(int3(pixel, 0)).x;
#endif
    if (rawDepth > 0.000001f && rawDepth < 0.999999f)
    {
        return sceneColor;
    }

    float4 blurred = BlurTex.Sample(samplerBilinear, inPs.uv0);
    float3 background = blurred.rgb / max(blurred.a, 0.0001f);
    // Fade out where only very few background pixels were around (thin gaps between platforms).
    float coverage = saturate(blurred.a * 4.0f);
    return float4(lerp(sceneColor.rgb, background, strength * coverage), sceneColor.a);
}
