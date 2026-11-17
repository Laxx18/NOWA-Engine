//-------------------------------
// Volumetric fog compositor effect (CompositorEffectFogComponent), see Fog_ps.hlsl for the description.
// MSAA=1 (material Postprocess/FogMsaa): the depth buffer is a multisampled texture, sample 0 is read.
//-------------------------------

#include <metal_stdlib>
using namespace metal;

struct PS_INPUT
{
    float2 uv0;
};

struct Params
{
    float4x4 invViewProjMatrix;
    float3   cameraPosition;
    float    fogTime;

    float    depthFogDensity;
    float    depthFogStart;
    float    maxDistance;

    float    heightFogDensity;
    float    heightFogStart;
    float    heightFogEnd;

    float3   fogColor;
    float    fogSkyBlend;

    float    noiseAmount;
    float    noiseScale;
    float3   windVelocity;
    float    stepCount;
};

static float3 getWorldPos(float2 uv, float rawDepth, float4x4 invViewProjMatrix)
{
    float4 ndcPos = float4(uv.x * 2.0f - 1.0f, (1.0f - uv.y) * 2.0f - 1.0f, rawDepth, 1.0f);
    float4 worldPos = invViewProjMatrix * ndcPos;
    return worldPos.xyz / worldPos.w;
}

static float hash13(float3 p)
{
    p = fract(p * 0.1031f);
    p += dot(p, p.zyx + 31.32f);
    return fract((p.x + p.y) * p.z);
}

static float valueNoise(float3 x)
{
    float3 i = floor(x);
    float3 f = fract(x);
    f = f * f * (3.0f - 2.0f * f);

    float n000 = hash13(i);
    float n100 = hash13(i + float3(1, 0, 0));
    float n010 = hash13(i + float3(0, 1, 0));
    float n110 = hash13(i + float3(1, 1, 0));
    float n001 = hash13(i + float3(0, 0, 1));
    float n101 = hash13(i + float3(1, 0, 1));
    float n011 = hash13(i + float3(0, 1, 1));
    float n111 = hash13(i + float3(1, 1, 1));

    float nx00 = mix(n000, n100, f.x);
    float nx10 = mix(n010, n110, f.x);
    float nx01 = mix(n001, n101, f.x);
    float nx11 = mix(n011, n111, f.x);
    return mix(mix(nx00, nx10, f.y), mix(nx01, nx11, f.y), f.z);
}

static float fogNoise(float3 p)
{
    return valueNoise(p) * 0.65f + valueNoise(p * 2.13f + 17.3f) * 0.35f;
}

static float interleavedGradientNoise(float2 pixel)
{
    return fract(52.9829189f * fract(dot(pixel, float2(0.06711056f, 0.00583715f))));
}

fragment float4 main_metal
(
    PS_INPUT inPs [[stage_in]],
    float4 gl_FragCoord [[position]],
    texture2d<float> RT [[texture(0)]],
#if MSAA
    texture2d_ms<float> DepthTex [[texture(1)]],
#else
    texture2d<float> DepthTex [[texture(1)]],
#endif
    sampler samplerBilinear [[sampler(0)]],
    constant Params &params [[buffer(PARAMETER_SLOT)]]
)
{
    float3 sceneColor = RT.sample(samplerBilinear, inPs.uv0).rgb;
    uint2 pixel = uint2(gl_FragCoord.xy);
#if MSAA
    float rawDepth = DepthTex.read(pixel, 0).x;
#else
    float rawDepth = DepthTex.read(pixel, 0).x;
#endif

    float3 surfacePos = getWorldPos(inPs.uv0, rawDepth, params.invViewProjMatrix);
    float3 toSurface = surfacePos - params.cameraPosition;
    float surfaceDistance = length(toSurface);
    float3 rayDir = toSurface / max(surfaceDistance, 0.0001f);

    bool isSky = rawDepth >= 0.99999f;
    float endDistance = isSky ? params.maxDistance : min(surfaceDistance, params.maxDistance);
    float startDistance = min(params.depthFogStart, endDistance);
    float marchLength = endDistance - startDistance;

    if (marchLength <= 0.0f)
    {
        return float4(sceneColor, 1.0f);
    }

    int steps = clamp((int)params.stepCount, 1, 64);
    float stepLength = marchLength / (float)steps;
    float jitter = interleavedGradientNoise(gl_FragCoord.xy);
    float heightRange = max(params.heightFogEnd - params.heightFogStart, 0.001f);
    float3 windOffset = params.windVelocity * params.fogTime;

    float transmittance = 1.0f;
    float3 inScatter = float3(0.0f);

    for (int i = 0; i < steps; ++i)
    {
        float t = startDistance + ((float)i + jitter) * stepLength;
        float3 p = params.cameraPosition + rayDir * t;

        float heightFactor = 1.0f - saturate((p.y - params.heightFogStart) / heightRange);
        float density = params.depthFogDensity + params.heightFogDensity * heightFactor;

        float noise = fogNoise((p - windOffset) * params.noiseScale);
        density *= max(0.0f, mix(1.0f, noise * 2.0f, params.noiseAmount));

        float stepTransmittance = exp(-density * stepLength);
        float3 stepLight = params.fogColor * mix(1.0f, 0.75f + noise * 0.5f, params.noiseAmount);
        inScatter += transmittance * (1.0f - stepTransmittance) * stepLight;
        transmittance *= stepTransmittance;
    }

    if (isSky)
    {
        transmittance = mix(1.0f, transmittance, params.fogSkyBlend);
        inScatter *= params.fogSkyBlend;
    }

    return float4(sceneColor * transmittance + inScatter, 1.0f);
}
