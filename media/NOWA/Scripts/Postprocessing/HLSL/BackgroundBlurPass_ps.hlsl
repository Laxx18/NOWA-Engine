//-------------------------------
// Background blur (BackgroundBlurComponent), pass 2 - 5: separable 9 tap gaussian blur (sigma = 2 taps) on the
// premultiplied background colour (rgb) and the background share (a).
//
// blurDirection: (1, 0) horizontal, (0, 1) vertical (set in the materials Postprocess/BackgroundBlurH / V).
// blurStep:      distance between two taps in screen height units, set from 'Blur Radius'.
//                Horizontally it is scaled with the aspect ratio, so the blur stays round.
//-------------------------------

Texture2D<float4> RT : register(t0);
SamplerState samplerBilinear : register(s0);

struct PS_INPUT
{
    float2 uv0 : TEXCOORD0;
};

float4 main
(
    PS_INPUT inPs,
    uniform float2 blurDirection,
    uniform float  blurStep
) : SV_Target
{
    float width;
    float height;
    RT.GetDimensions(width, height);
    float2 stepUv = blurDirection * float2(blurStep * height / width, blurStep);

    // Gaussian weights for the offsets 0..4 (sigma 2), normalised.
    static const float weights[5] = { 0.2042f, 0.1802f, 0.1238f, 0.0663f, 0.0276f };

    float4 color = RT.Sample(samplerBilinear, inPs.uv0) * weights[0];
    [unroll]
    for (int i = 1; i < 5; ++i)
    {
        float2 offset = stepUv * (float)i;
        color += RT.Sample(samplerBilinear, inPs.uv0 + offset) * weights[i];
        color += RT.Sample(samplerBilinear, inPs.uv0 - offset) * weights[i];
    }
    return color;
}
