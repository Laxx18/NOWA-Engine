//-------------------------------
// Procedural volumetric clouds compositor effect (CloudsComponent), see Clouds_ps.hlsl for the description.
// MSAA=1 (material Postprocess/CloudsMsaa): the depth buffer is a multisampled texture, sample 0 is read.
// Half resolution: colour 0 = float4(cloud light, transmittance), colour 1 = transmittance weighted cloud distance (1e6 = no cloud).
//-------------------------------

#include <metal_stdlib>
using namespace metal;

struct PS_INPUT
{
    float2 uv0;
};

struct PS_OUTPUT
{
    float4 clouds   [[color(0)]]; // rgb = cloud light, a = transmittance
    float  distance [[color(1)]]; // transmittance weighted cloud distance, 1e6 = no cloud
};

constant float NO_CLOUD_DISTANCE = 1.0e6f;

static PS_OUTPUT noClouds()
{
    PS_OUTPUT outPs;
    outPs.clouds = float4(0.0f, 0.0f, 0.0f, 1.0f);
    outPs.distance = NO_CLOUD_DISTANCE;
    return outPs;
}

struct Params
{
    float4x4 invViewProjMatrix;
    float4x4 invViewProjRot;   // inverse of projection * view rotation: camera-relative positions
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

    float4   cloudPlanetCentre;
    float4   cloudPlanetRotation;
    float4   cloudPlanetShell;
    float    cloudFrameJitter;
    float    cloudPlanetOnly;
};

// Layer used by the density function: the world-Y slab, or radii + coverage of the planet shell (see Clouds_ps.hlsl)
struct Shell
{
    bool  planet;
    float bottom;
    float top;
    float coverage;
};

static float3 rotateByQuaternion(float3 v, float4 q)
{
    return v + 2.0f * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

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

static float cloudDensityAt(float3 p, bool cheap, constant Params &params, thread const Shell &shell, texture3d<float> shapeNoise, texture3d<float> detailNoise,
                            sampler samplerShape, sampler samplerDetail, thread float &h)
{
    float3 q;
    float weather;
    if (shell.planet)
    {
        float3 local = rotateByQuaternion(p - params.cloudPlanetCentre.xyz, params.cloudPlanetRotation);
        float r = max(length(local), 0.001f);
        h = saturate((r - shell.bottom) / (shell.top - shell.bottom));
        q = local - params.windOffset;

        float3 weatherPos = ((local / r) * shell.bottom - params.windOffset) * params.weatherScale;
        weather = shapeNoise.sample(samplerShape, weatherPos, level(0.0f)).r * 0.65f +
                  shapeNoise.sample(samplerShape, weatherPos * 2.71f + float3(0.37f, 0.63f, 0.11f), level(0.0f)).g * 0.35f;
    }
    else
    {
        h = saturate((p.y - shell.bottom) / (shell.top - shell.bottom));

        q = float3(p.x - params.windOffset.x, p.y, p.z - params.windOffset.z);

        float2 weatherUv = q.xz * params.weatherScale;
        weather = shapeNoise.sample(samplerShape, float3(weatherUv.x, 0.21f, weatherUv.y), level(0.0f)).r * 0.65f +
                  shapeNoise.sample(samplerShape, float3(weatherUv.x * 2.71f + 0.37f, 0.63f, weatherUv.y * 2.71f + 0.11f), level(0.0f)).g * 0.35f;
    }
    float localCoverage = smoothstep(1.0f - shell.coverage - 0.05f, 1.0f - shell.coverage + 0.3f, weather);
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

// Planet shell: the planet itself shadows the clouds on its night side (see Clouds_ps.hlsl). 1 = sun visible.
static float planetShadow(float3 p, float3 sunDirection, constant Params &params, thread const Shell &shell)
{
    if (false == shell.planet)
    {
        return 1.0f;
    }
    float3 v = p - params.cloudPlanetCentre.xyz;
    float b = dot(v, sunDirection);
    if (b >= 0.0f)
    {
        return 1.0f;
    }
    float closest = sqrt(max(dot(v, v) - b * b, 0.0f));
    float softness = (shell.top - shell.bottom) * 0.5f;
    return smoothstep(shell.bottom - softness, shell.bottom + softness, closest);
}

fragment PS_OUTPUT main_metal
(
    PS_INPUT inPs [[stage_in]],
    float4 gl_FragCoord [[position]],
    texture2d<float> RT [[texture(0)]], // scene colour (not read by the half-resolution march, keeps the texture unit layout)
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
    Shell shell;
    shell.planet = params.cloudPlanetCentre.w > 0.5f;
    shell.bottom = shell.planet ? params.cloudPlanetShell.x : params.cloudBottom;
    shell.top = shell.planet ? max(params.cloudPlanetShell.y, params.cloudPlanetShell.x + 1.0f) : params.cloudTop;
    shell.coverage = shell.planet ? params.cloudPlanetShell.z : params.cloudCoverage;

    // Universe scene, no planet with clouds near: no clouds at all (the world-Y layer would hang in space)
    // 'Planet Only' (universe scene): never the world-Y layer, also not while the UniversumComponent sends nothing (editor)
    if (params.cloudPlanetCentre.w < -0.5f || (params.cloudPlanetOnly > 0.5f && false == shell.planet) || shell.coverage <= 0.0f || params.cloudDensity <= 0.0f)
    {
        return noClouds();
    }

    // Half resolution: the 2x2 full-resolution depth pixels of this pixel, the farthest surface wins.
    uint2 pixel = uint2(gl_FragCoord.xy) * 2u;
    float surfaceDistance = 0.0f;
    for (uint k = 0u; k < 4u; ++k)
    {
        uint2 fullPixel = pixel + uint2(k & 1u, k >> 1u);
        float rawDepth = DepthTex.read(fullPixel, 0).x;
        bool isSky = rawDepth <= 0.000001f || rawDepth >= 0.999999f;
        surfaceDistance = max(surfaceDistance, isSky ? 1.0e9f : length(getWorldPos(inPs.uv0, rawDepth, params.invViewProjRot)));
    }

    float3 rayDir = normalize(getWorldPos(inPs.uv0, 0.5f, params.invViewProjRot));

    float cosTheta = dot(rayDir, params.sunDirection);
    float phase = 0.7f * henyeyGreenstein(cosTheta, 0.6f) + 0.3f * henyeyGreenstein(cosTheta, -0.2f);
    phase = mix(1.0f, phase * 4.0f * PI, params.silverLining);
    int lightStepCount = clamp(int(params.lightSteps), 0, 8);
    float3 sunLight = params.sunColor * params.cloudColor;
    float3 ambientLight = params.ambientColor * params.cloudColor * params.ambientStrength;

    float transmittance = 1.0f;
    float3 cloudLight = float3(0.0f);
    float entryDistance = 0.0f;
    // Transmittance weighted distance of the cloud, for the reprojection and the depth test of the composite
    float weightedDistance = 0.0f;
    float distanceWeight = 0.0f;

    if (params.cloudMode > 0.5f && !shell.planet)
    {
        if (abs(rayDir.y) < 0.00001f)
        {
            return noClouds();
        }
        float t = (params.cloudBottom - params.cameraPosition.y) / rayDir.y;
        if (t <= 0.0f || t > min(params.maxDistance, surfaceDistance))
        {
            return noClouds();
        }
        entryDistance = t;
        float thickness = params.cloudTop - params.cloudBottom;
        float3 p = params.cameraPosition + rayDir * t;
        p.y = params.cloudBottom + thickness * 0.3f;

        float h;
        float density = cloudDensityAt(p, false, params, shell, ShapeNoise, DetailNoise, samplerShape, samplerDetail, h);
        if (density > 0.0f)
        {
            float opticalDepth = density * params.cloudDensity * thickness * 0.5f;
            float3 lightSample = p + float3(params.sunDirection.x, 0.0f, params.sunDirection.z) * thickness * 0.5f;
            float hl;
            float lightDepth = (lightStepCount > 0) ? cloudDensityAt(lightSample, true, params, shell, ShapeNoise, DetailNoise, samplerShape, samplerDetail, hl) * params.cloudDensity * thickness * 0.5f : 0.0f;
            float3 sampleLight = sunLight * sunTransmittance(lightDepth) * phase + ambientLight * 0.65f;
            transmittance = exp(-opticalDepth);
            cloudLight = sampleLight * (1.0f - transmittance);
            weightedDistance = t * (1.0f - transmittance);
            distanceWeight = 1.0f - transmittance;
        }
    }
    else
    {
        float tEnter = 0.0f;
        float tExit = -1.0f;
        if (shell.planet)
        {
            // Ray against the two spheres of the shell, first piece along the ray only (see Clouds_ps.hlsl)
            float3 c = params.cloudPlanetCentre.xyz - params.cameraPosition;
            float b = dot(rayDir, c);
            float cc = dot(c, c);
            float discTop = b * b - (cc - shell.top * shell.top);
            if (discTop > 0.0f)
            {
                float sqTop = sqrt(discTop);
                float discBottom = b * b - (cc - shell.bottom * shell.bottom);
                float sqBottom = sqrt(max(discBottom, 0.0f));
                float cameraRadius = sqrt(cc);
                bool hitsBottom = discBottom > 0.0f && b - sqBottom > 0.0f;
                if (cameraRadius < shell.bottom)
                {
                    tEnter = b + sqBottom;
                    tExit = b + sqTop;
                }
                else
                {
                    tEnter = (cameraRadius <= shell.top) ? 0.0f : max(b - sqTop, 0.0f);
                    tExit = hitsBottom ? b - sqBottom : b + sqTop;
                }
            }
        }
        else if (abs(rayDir.y) > 0.00001f)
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
            return noClouds();
        }
        entryDistance = tEnter;

        int steps = clamp(int(params.marchSteps), 8, 128);
        float stepLength = (tExit - tEnter) / float(steps);
        // Different every frame (golden ratio sequence), the temporal pass averages the frames.
        float jitter = fract(interleavedGradientNoise(gl_FragCoord.xy) + params.cloudFrameJitter);
        float lightStepBase = (shell.top - shell.bottom) * 0.5f / float(max(lightStepCount, 1));

        for (int i = 0; i < steps; ++i)
        {
            float t = tEnter + (float(i) + jitter) * stepLength;
            float3 p = params.cameraPosition + rayDir * t;

            float h;
            float density = cloudDensityAt(p, false, params, shell, ShapeNoise, DetailNoise, samplerShape, samplerDetail, h);
            if (density > 0.0f)
            {
                float extinction = density * params.cloudDensity;

                float shadow = planetShadow(p, params.sunDirection, params, shell);
                float lightDepth = 0.0f;
                float travelled = 0.0f;
                for (int j = 0; j < ((shadow > 0.0f) ? lightStepCount : 0); ++j)
                {
                    float lightStepLength = lightStepBase * float(j + 1);
                    float3 q = p + params.sunDirection * (travelled + lightStepLength * 0.5f);
                    travelled += lightStepLength;
                    float hq;
                    lightDepth += cloudDensityAt(q, true, params, shell, ShapeNoise, DetailNoise, samplerShape, samplerDetail, hq) * params.cloudDensity * lightStepLength;
                }

                float3 sampleLight = sunLight * (sunTransmittance(lightDepth) * phase * shadow) + ambientLight * (0.3f + 0.7f * h);

                float stepTransmittance = exp(-extinction * stepLength);
                float stepWeight = transmittance * (1.0f - stepTransmittance);
                cloudLight += stepWeight * sampleLight;
                weightedDistance += stepWeight * t;
                distanceWeight += stepWeight;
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

    PS_OUTPUT outPs;
    outPs.clouds = float4(cloudLight, transmittance);
    outPs.distance = (distanceWeight > 0.0001f && transmittance < 0.999f) ? weightedDistance / distanceWeight : NO_CLOUD_DISTANCE;
    return outPs;
}
