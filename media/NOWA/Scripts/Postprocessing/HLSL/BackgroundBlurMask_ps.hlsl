//-------------------------------
// Background blur (BackgroundBlurComponent), pass 1: mask + downsample to half resolution.
//
// Each half resolution pixel reads the 2x2 full resolution pixels below it. The pixels come from the uv, not from SV_Position,
// so the result does not depend on the real size of the target (else the upper left quarter of the image was enlarged). A pixel counts as background when its depth is
// the far plane (reverse depth: 0, without reverse depth: 1) (nothing of the level was drawn there: parallax background layers and sky).
// Output: rgb = sum of the background colours / 4 (premultiplied with the background share), a = background share.
// The blur passes blur rgb and a together, the composite divides again, so level geometry never bleeds into the background.
// MSAA=1 (material Postprocess/BackgroundBlurMaskMsaa): the depth buffer is a multisampled texture, sample 0 is read.
//-------------------------------

Texture2D<float4> RT : register(t0);
#if MSAA
Texture2DMS<float> DepthTex : register(t1);
#else
Texture2D<float> DepthTex : register(t1);
#endif

struct PS_INPUT
{
    float2 uv0 : TEXCOORD0;
};

float4 main
(
    PS_INPUT inPs,
    float4 gl_FragCoord : SV_Position
) : SV_Target
{
    float width;
    float height;
    RT.GetDimensions(width, height);
    int2 maxPixel = int2((int)width - 1, (int)height - 1);
    int2 basePixel = max(int2(floor(inPs.uv0 * float2(width, height) - 0.5f)), int2(0, 0));

    float4 result = float4(0.0f, 0.0f, 0.0f, 0.0f);
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        int2 pixel = min(basePixel + int2(i & 1, i >> 1), maxPixel);
#if MSAA
        float rawDepth = DepthTex.Load(pixel, 0).x;
#else
        float rawDepth = DepthTex.Load(int3(pixel, 0)).x;
#endif
        float isBackground = (rawDepth <= 0.000001f || rawDepth >= 0.999999f) ? 1.0f : 0.0f;
        float3 color = RT.Load(int3(pixel, 0)).rgb;
        result += float4(color * isBackground, isBackground);
    }
    return result * 0.25f;
}
