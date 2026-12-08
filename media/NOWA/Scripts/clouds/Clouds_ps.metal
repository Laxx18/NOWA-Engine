//-------------------------------
// Procedural volumetric clouds compositor effect (CloudsComponent), see Clouds_ps.hlsl for the description.
// MSAA=1 (material Postprocess/CloudsMsaa): the depth buffer is a multisampled texture, sample 0 is read.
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

    float    cloudMode;
    float    cloudBottom;
    float    cloudTop;
    float    cloudCoverage;
    float    cloudType;
    float    cloudDensity;
    float    cloudBillow;
    float    shapeScale;
    float    detailScale;
    float    weatherScale;
    float3   windOffset;
    float    evolution;

    float3   sunDirection;
    float3   sunColor;
    float3   ambientColor;
    float    silverLining;
    float    ambientStrength;
    float    brightness;
    float3   cloudColor;

    float    marchSteps;
    float    lightSteps;
    float    maxDistance;
    float    horizonFade;
};

constant float PI = 3.14159265f;

static float3 getWorldPos(float2 uv, float rawDepth, float4x4 invViewProjMatrix)
{
    float4 ndcPos = float4(uv.x * 2.0f - 1.0f, (1.0f - uv.y) * 2.0f - 1.0f, rawDepth, 1.0f);
    float4 worldPos = invViewProjMatrix * ndcPos;
    return worldPos.xyz / worldPos.w;
}

static float remap(float v, float lo, float hi, float newLo, float newHi)
{
    return newLo + (v - lo) * (newHi - newLo) / (hi - lo);
}

static float interleavedGradientNoise(float2 pixel)
{
    return fract(52.9829189f * fract(dot(pixel, float2(0.06711056f, 0.00583715f))));
}

static float henyeyGreenstein(float cosTheta, float g)
{
    float g2 = g * g;
    return (1.0f - g2) / (4.0f * PI * pow(max(1.0f + g2 - 2.0f * g * cosTheta, 0.0001f), 1.5f));
}

static float heightGradient(float h, float cloudType)
{
    float stratus = saturate(h / 0.08f) * (1.0f - saturate((h - 0.15f) / 0.15f));
    float stratoCumulus = saturate(h / 0.12f) * (1.0f - saturate((h - 0.35f) / 0.25f));
    float cumulus = saturate(h / 0.15f) * (1.0f - saturate((h - 0.6f) / 0.4f));
    float a = mix(stratus, stratoCumulus, saturate(cloudType * 2.0f));
    return mix(a, cumulus, saturate(cloudType * 2.0f - 1.0f));
}

static float cloudDensityAt(float3 p, bool cheap, constant Params &params, texture3d<float> shapeNoise, texture3d<float> detailNoise,
                            sampler samplerShape, sampler samplerDetail, thread float &h)
{
    h = saturate((p.y - params.cloudBottom) / (params.cloudTop - params.cloudBottom));

    float3 q = float3(p.x - params.windOffset.x, p.y, p.z - params.windOffset.z);

    float2 weatherUv = q.xz * params.weatherScale;
    float weather = shapeNoise.sample(samplerShape, float3(weatherUv.x, 0.21f, weatherUv.y), level(0.0f)).r * 0.65f +
                    shapeNoise.sample(samplerShape, float3(weatherUv.x * 2.71f + 0.37f, 0.63f, weatherUv.y * 2.71f + 0.11f), level(0.0f)).g * 0.35f;
    float localCoverage = smoothstep(1.0f - params.cloudCoverage - 0.05f, 1.0f - params.cloudCoverage + 0.3f, weather);
    if (localCoverage <= 0.001f)
    {
        return 0.0f;
    }

    float4 shape = shapeNoise.sample(samplerShape, q * params.shapeScale + float3(0.0f, params.evolution * params.shapeScale, 0.0f), level(0.0f));
    float lowFrequencyFbm = shape.g * 0.625f + shape.b * 0.25f + shape.a * 0.125f;
    float base = remap(shape.r, lowFrequencyFbm - 1.0f, 1.0f, 0.0f, 1.0f);
    base *= heightGradient(h, params.cloudType);

    float density = saturate(remap(base, 1.0f - localCoverage, 1.0f, 0.0f, 1.0f)) * localCoverage;
    if (density <= 0.0f || cheap)
    {
        return density;
    }

    float3 detail = detailNoise.sample(samplerDetail, q * params.detailScale + float3(0.0f, params.evolution * params.shapeScale * 3.0f, 0.0f), level(0.0f)).rgb;
    float highFrequencyFbm = detail.r * 0.625f + detail.g * 0.25f + detail.b * 0.125f;
    float detailModifier = mix(highFrequencyFbm, 1.0f - highFrequencyFbm, saturate(h * 8.0f));
    return saturate(remap(density, detailModifier * 0.35f * params.cloudBillow, 1.0f, 0.0f, 1.0f));
}

static float sunTransmittance(float opticalDepth)
{
    return max(exp(-opticalDepth), exp(-opticalDepth * 0.25f) * 0.7f);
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
    texture3d<float> ShapeNoise [[texture(2)]],
    texture3d<float> DetailNoise [[texture(3)]],
    sampler samplerBilinear [[sampler(0)]],
    sampler samplerShape [[sampler(2)]],
    sampler samplerDetail [[sampler(3)]],
    constant Params &params [[buffer(PARAMETER_SLOT)]]
)
{
    float3 sceneColor = RT.sample(samplerBilinear, inPs.uv0).rgb;

    if (params.cloudCoverage <= 0.0f || params.cloudDensity <= 0.0f)
    {
        return float4(sceneColor, 1.0f);
    }

    uint2 pixel = uint2(gl_FragCoord.xy);
    float rawDepth = DepthTex.read(pixel, 0).x;

    float3 rayDir = normalize(getWorldPos(inPs.uv0, 0.5f, params.invViewProjMatrix) - params.cameraPosition);
    bool isSky = rawDepth <= 0.000001f || rawDepth >= 0.999999f;
    float surfaceDistance = isSky ? 1.0e9f : length(getWorldPos(inPs.uv0, rawDepth, params.invViewProjMatrix) - params.cameraPosition);

    float cosTheta = dot(rayDir, params.sunDirection);
    float phase = 0.7f * henyeyGreenstein(cosTheta, 0.6f) + 0.3f * henyeyGreenstein(cosTheta, -0.2f);
    phase = mix(1.0f, phase * 4.0f * PI, params.silverLining);
    int lightStepCount = clamp(int(params.lightSteps), 0, 8);
    float3 sunLight = params.sunColor * params.cloudColor;
    float3 ambientLight = params.ambientColor * params.cloudColor * params.ambientStrength;

    float transmittance = 1.0f;
    float3 cloudLight = float3(0.0f);
    float entryDistance = 0.0f;

    if (params.cloudMode > 0.5f)
    {
        if (abs(rayDir.y) < 0.00001f)
        {
            return float4(sceneColor, 1.0f);
        }
        float t = (params.cloudBottom - params.cameraPosition.y) / rayDir.y;
        if (t <= 0.0f || t > min(params.maxDistance, surfaceDistance))
        {
            return float4(sceneColor, 1.0f);
        }
        entryDistance = t;
        float thickness = params.cloudTop - params.cloudBottom;
        float3 p = params.cameraPosition + rayDir * t;
        p.y = params.cloudBottom + thickness * 0.3f;

        float h;
        float density = cloudDensityAt(p, false, params, ShapeNoise, DetailNoise, samplerShape, samplerDetail, h);
        if (density > 0.0f)
        {
            float opticalDepth = density * params.cloudDensity * thickness * 0.5f;
            float3 lightSample = p + float3(params.sunDirection.x, 0.0f, params.sunDirection.z) * thickness * 0.5f;
            float hl;
            float lightDepth = (lightStepCount > 0) ? cloudDensityAt(lightSample, true, params, ShapeNoise, DetailNoise, samplerShape, samplerDetail, hl) * params.cloudDensity * thickness * 0.5f : 0.0f;
            float3 sampleLight = sunLight * sunTransmittance(lightDepth) * phase + ambientLight * 0.65f;
            transmittance = exp(-opticalDepth);
            cloudLight = sampleLight * (1.0f - transmittance);
        }
    }
    else
    {
        float tEnter = 0.0f;
        float tExit = -1.0f;
        if (abs(rayDir.y) > 0.00001f)
        {
            float t0 = (params.cloudBottom - params.cameraPosition.y) / rayDir.y;
            float t1 = (params.cloudTop - params.cameraPosition.y) / rayDir.y;
            tEnter = max(min(t0, t1), 0.0f);
            tExit = max(t0, t1);
        }
        else if (params.cameraPosition.y >= params.cloudBottom && params.cameraPosition.y <= params.cloudTop)
        {
            tExit = params.maxDistance;
        }
        tExit = min(tExit, min(params.maxDistance, surfaceDistance));

        if (tExit <= tEnter)
        {
            return float4(sceneColor, 1.0f);
        }
        entryDistance = tEnter;

        int steps = clamp(int(params.marchSteps), 8, 128);
        float stepLength = (tExit - tEnter) / float(steps);
        float jitter = interleavedGradientNoise(gl_FragCoord.xy);
        float lightStepBase = (params.cloudTop - params.cloudBottom) * 0.5f / float(max(lightStepCount, 1));

        for (int i = 0; i < steps; ++i)
        {
            float t = tEnter + (float(i) + jitter) * stepLength;
            float3 p = params.cameraPosition + rayDir * t;

            float h;
            float density = cloudDensityAt(p, false, params, ShapeNoise, DetailNoise, samplerShape, samplerDetail, h);
            if (density > 0.0f)
            {
                float extinction = density * params.cloudDensity;

                float lightDepth = 0.0f;
                float travelled = 0.0f;
                for (int j = 0; j < lightStepCount; ++j)
                {
                    float lightStepLength = lightStepBase * float(j + 1);
                    float3 q = p + params.sunDirection * (travelled + lightStepLength * 0.5f);
                    travelled += lightStepLength;
                    float hq;
                    lightDepth += cloudDensityAt(q, true, params, ShapeNoise, DetailNoise, samplerShape, samplerDetail, hq) * params.cloudDensity * lightStepLength;
                }

                float3 sampleLight = sunLight * sunTransmittance(lightDepth) * phase + ambientLight * (0.3f + 0.7f * h);

                float stepTransmittance = exp(-extinction * stepLength);
                cloudLight += transmittance * (1.0f - stepTransmittance) * sampleLight;
                transmittance *= stepTransmittance;
                if (transmittance < 0.01f)
                {
                    break;
                }
            }
        }
    }

    float fade = 1.0f - smoothstep(params.maxDistance * (1.0f - params.horizonFade), params.maxDistance, entryDistance);
    transmittance = mix(1.0f, transmittance, fade);
    cloudLight *= fade * params.brightness;

    return float4(sceneColor * transmittance + cloudLight, 1.0f);
}
