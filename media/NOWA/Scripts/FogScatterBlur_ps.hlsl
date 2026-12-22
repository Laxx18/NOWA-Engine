//-------------------------------
// Fog multi scatter (CompositorEffectFogComponent), pass 2 + 3: separable 9 tap gaussian blur (sigma = 2 taps).
//
// blurDirection: (1, 0) horizontal, (0, 1) vertical (set in the materials Postprocess/FogScatterBlurH / V).
// blurStep:      distance between two taps in screen height units, pushed every frame from 'Scatter Radius'.
//                Horizontally it is scaled with the aspect ratio, so the halo stays round.
// The chain blurs twice (H, V, H, V), that gives a smooth, wide halo without visible tap ghosts.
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

    float3 color = RT.Sample(samplerBilinear, inPs.uv0).rgb * weights[0];
    [unroll]
    for (int i = 1; i < 5; ++i)
    {
        float2 offset = stepUv * (float)i;
        color += RT.Sample(samplerBilinear, inPs.uv0 + offset).rgb * weights[i];
        color += RT.Sample(samplerBilinear, inPs.uv0 - offset).rgb * weights[i];
    }
    return float4(color, 1.0f);
}
