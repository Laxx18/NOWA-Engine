//-------------------------------
// Fog multi scatter (CompositorEffectFogComponent), pass 1: downsample of the scene colour to quarter resolution.
//
// Four bilinear taps one full resolution texel around the centre average exactly the 4x4 source texels of one target texel.
// Each tap is weighted with 1 / (1 + luminance) (Karis average), so a single very bright HDR pixel does not flicker as a
// big blob through the blur.
//-------------------------------

Texture2D<float4> RT : register(t0);  // scene colour, full resolution
SamplerState samplerBilinear : register(s0);

struct PS_INPUT
{
    float2 uv0 : TEXCOORD0;
};

static float karisWeight(float3 c)
{
    return 1.0f / (1.0f + dot(c, float3(0.2126f, 0.7152f, 0.0722f)));
}

float4 main(PS_INPUT inPs) : SV_Target
{
    float width;
    float height;
    RT.GetDimensions(width, height);
    float2 texel = float2(1.0f / width, 1.0f / height);

    float3 c0 = RT.Sample(samplerBilinear, inPs.uv0 + texel * float2(-1.0f, -1.0f)).rgb;
    float3 c1 = RT.Sample(samplerBilinear, inPs.uv0 + texel * float2( 1.0f, -1.0f)).rgb;
    float3 c2 = RT.Sample(samplerBilinear, inPs.uv0 + texel * float2(-1.0f,  1.0f)).rgb;
    float3 c3 = RT.Sample(samplerBilinear, inPs.uv0 + texel * float2( 1.0f,  1.0f)).rgb;

    float w0 = karisWeight(c0);
    float w1 = karisWeight(c1);
    float w2 = karisWeight(c2);
    float w3 = karisWeight(c3);

    float3 color = (c0 * w0 + c1 * w1 + c2 * w2 + c3 * w3) / (w0 + w1 + w2 + w3);
    return float4(color, 1.0f);
}
