//-------------------------------
// Planet haze on objects (phase 3 of the planet atmosphere), see PlanetHaze_ps.hlsl for the description.
// MSAA=1 (material Postprocess/PlanetHazeMsaa): the depth buffer is a multisampled texture, sample 0 is read.
//-------------------------------

#include <metal_stdlib>
using namespace metal;

struct PS_INPUT
{
    float2 uv0;
};

struct Params
{
    float4x4 invViewProjRot;
    float4   atmoCentre;
    float4   atmoRadii;
    float4   atmoSunDir;
    float4   atmoColor;
    float4   atmoSunset;
    float4   atmoHaze;
};

static float3 getCameraRelativePos(float2 uv, float rawDepth, float4x4 invViewProjRot)
{
    float4 ndcPos = float4(uv.x * 2.0f - 1.0f, (1.0f - uv.y) * 2.0f - 1.0f, rawDepth, 1.0f);
    float4 pos = invViewProjRot * ndcPos;
    return pos.xyz / pos.w;
}

static float3 planetHaze(float3 d, float surfaceDistance, float k, constant Params &params, thread float3 &transmittance)
{
    transmittance = float3(1.0f, 1.0f, 1.0f);

    const float3 c = params.atmoCentre.xyz;
    const float rp = params.atmoRadii.x;
    const float ra = params.atmoRadii.y;
    const float h = max(params.atmoRadii.z, 1.0f);
    const float density = params.atmoSunDir.w;
    const float3 sunDir = params.atmoSunDir.xyz;

    const float b = dot(d, c);
    const float cc = dot(c, c);
    const float disc = b * b - (cc - ra * ra);
    if (disc <= 0.0f)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }

    const float sq = sqrt(disc);
    const float t0 = max(b - sq, 0.0f);
    const float t1 = min(b + sq, surfaceDistance);
    if (t1 <= t0)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }

    const float3 betaR = params.atmoColor.xyz * (0.8f * density / h);
    const float betaM = 0.04f * density / h;
    const float3 betaE = betaR + betaM;

    const float ds = (t1 - t0) / 6.0f;
    float od = 0.0f;
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    for (int i = 0; i < 6; ++i)
    {
        const float t = t0 + ((float)i + 0.5f) * ds;
        const float3 pos = d * t - c;
        const float r = max(length(pos), 0.001f);
        const float dens = exp(-max(r - rp, 0.0f) / h);
        od += dens * ds * 0.5f;
        const float cosS = dot(pos / r, sunDir);
        const float odSun = h * dens / max(cosS + 0.15f, 0.03f);
        const float shadow = smoothstep(0.0f, 1.0f, saturate((cosS + 0.12f) / 0.14f));
        sum += dens * ds * shadow * exp(-betaE * (k * od + odSun));
        od += dens * ds * 0.5f;
    }

    const float mu = dot(d, sunDir);
    const float phaseR = 0.0596831f * (1.0f + mu * mu);
    const float g = 0.8f;
    const float phaseM = 0.0795775f * (1.0f - g * g) / pow(max(1.0f + g * g - 2.0f * g * mu, 0.0001f), 1.5f);
    const float lowSun = 1.0f - saturate(dot(normalize(-c), sunDir) / 0.35f);
    const float3 mieTint = mix(float3(1.0f, 1.0f, 1.0f), params.atmoSunset.xyz, lowSun);

    transmittance = exp(-betaE * (k * od));
    return params.atmoRadii.w * k * sum * (betaR * phaseR + betaM * phaseM * mieTint);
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

    if (params.atmoCentre.w <= 0.0f || params.atmoHaze.x <= 0.0f)
    {
        return float4(sceneColor, 1.0f);
    }

    uint2 pixel = uint2(gl_FragCoord.xy);
    float rawDepth = DepthTex.read(pixel, 0).x;

    // Sky / background: already done by the sky pass (reverse depth: the sky has depth 0)
    if (rawDepth <= 0.000001f || rawDepth >= 0.999999f)
    {
        return float4(sceneColor, 1.0f);
    }

    float3 toSurface = getCameraRelativePos(inPs.uv0, rawDepth, params.invViewProjRot);
    float surfaceDistance = length(toSurface);
    if (surfaceDistance <= 0.001f)
    {
        return float4(sceneColor, 1.0f);
    }

    float3 transmittance;
    float3 inscatter = planetHaze(toSurface / surfaceDistance, surfaceDistance, params.atmoHaze.x, params, transmittance);
    return float4(sceneColor * transmittance + inscatter, 1.0f);
}
