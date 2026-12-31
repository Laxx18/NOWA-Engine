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

    float    cloudDensity;
    float    cloudZStart;
    float    cloudZEnd;
    float    cloudMinY;
    float    cloudMaxY;
    float    cloudCoverage;
    float    cloudSoftness;
    float    cloudScale;
    float3   cloudWindVelocity;
    float3   cloudColor;
    float    cloudStepCount;

    float    scatterIntensity;
    float    scatterBlurWeight;
    float    scatterThreshold;
    float3   scatterTint;
    float    scatterFade;
    float    scatterBase;

    float    glowIntensity;
    float    glowLightCount;
    float4   glowLightPos[16];
    float4   glowLightColor[16];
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

// Halo of all glow lights along the view ray (camera -> rayEnd), see Fog_ps.hlsl for the description.
static float3 lightGlow(constant Params &params, float3 rayOrigin, float3 rayDir, float rayEnd)
{
    float3 glow = float3(0.0f);
    int count = clamp((int)params.glowLightCount, 0, 16);

    for (int i = 0; i < count; ++i)
    {
        float3 toLight = params.glowLightPos[i].xyz - rayOrigin;
        float t0 = dot(toLight, rayDir);
        float h2 = max(dot(toLight, toLight) - t0 * t0, 0.0f);
        float range = max(params.glowLightPos[i].w, 0.001f);
        float fade = saturate(1.0f - sqrt(h2) / range);
        if (fade <= 0.0f)
        {
            continue;
        }
        float size = max(params.glowLightColor[i].w, 0.001f);
        float a = sqrt(h2 + size * size);
        float integral = (atan((rayEnd - t0) / a) - atan(-t0 / a)) / a;
        glow += params.glowLightColor[i].rgb * (integral * size * 0.3183099f * fade * fade);
    }
    return glow * params.glowIntensity;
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
    texture2d<float> ScatterTex [[texture(2)]],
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
    // The ray of this pixel. Not simply camera -> surface: with an orthographic camera (2D mode of the FollowCamera2D) all rays are
    // parallel, the camera -> surface direction was wrong everywhere except the screen centre (the light halos sat at the level edges).
    // Two points of the pixel's ray (depth 0.25 / 0.75, both in front of the camera with normal and reverse depth) give its direction,
    // its origin is the point nearest to the camera position: for a perspective camera exactly the camera position.
    float3 rayPointA = getWorldPos(inPs.uv0, 0.25f, params.invViewProjMatrix);
    float3 rayPointB = getWorldPos(inPs.uv0, 0.75f, params.invViewProjMatrix);
    float3 lineDir = normalize(rayPointB - rayPointA);
    float3 rayOrigin = rayPointA + lineDir * dot(params.cameraPosition - rayPointA, lineDir);
    if (dot(lineDir, (rayPointA + rayPointB) * 0.5f - rayOrigin) < 0.0f)
    {
        lineDir = -lineDir;
    }

    // Sky: depth 1 (normal depth) or 0 (reverse depth), the surface position is at infinity there.
    bool isSky = rawDepth >= 0.99999f || rawDepth <= 0.000001f;
    float3 toSurface = surfacePos - rayOrigin;
    float surfaceDistance = isSky ? 1.0e30f : length(toSurface);
    float3 rayDir = isSky ? lineDir : toSurface / max(surfaceDistance, 0.0001f);

    float endDistance = isSky ? params.maxDistance : min(surfaceDistance, params.maxDistance);
    float startDistance = min(params.depthFogStart, endDistance);
    float marchLength = endDistance - startDistance;
    float jitter = interleavedGradientNoise(gl_FragCoord.xy);

    // Fog and cloud layer are kept apart (transmittance + in-scattered light), so the multi scatter can be put in between.
    float fogTransmittance = 1.0f;
    float3 fogInScatter = float3(0.0f);
    float cloudTransmittance = 1.0f;
    float3 cloudLight = float3(0.0f);

    // Without any density the march is skipped (e.g. only light glow or multi scatter wanted).
    if (marchLength > 0.0f && (params.depthFogDensity > 0.0f || params.heightFogDensity > 0.0f))
    {
        int steps = clamp((int)params.stepCount, 1, 64);
        float stepLength = marchLength / (float)steps;
        float heightRange = max(params.heightFogEnd - params.heightFogStart, 0.001f);
        float3 windOffset = params.windVelocity * params.fogTime;

        float transmittance = 1.0f;
        float3 inScatter = float3(0.0f);

        for (int i = 0; i < steps; ++i)
        {
            float t = startDistance + ((float)i + jitter) * stepLength;
            float3 p = rayOrigin + rayDir * t;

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

        fogTransmittance = transmittance;
        fogInScatter = inScatter;
    }

    // Cloud layer: drifting fog banks inside a world-Z slab (e.g. between the camera and the play plane). The banks have
    // gaps (cloudCoverage), so blocks and enemies are hidden only in places. It sits in front of the regular fog.
    if (params.cloudDensity > 0.0f)
    {
        float cloudEnd = isSky ? params.maxDistance : surfaceDistance;
        float zMin = min(params.cloudZStart, params.cloudZEnd);
        float zMax = max(params.cloudZStart, params.cloudZEnd);
        float tEnter = 0.0f;
        float tExit = cloudEnd;
        if (abs(rayDir.z) > 0.00001f)
        {
            float t0 = (zMin - rayOrigin.z) / rayDir.z;
            float t1 = (zMax - rayOrigin.z) / rayDir.z;
            tEnter = max(min(t0, t1), 0.0f);
            tExit = min(max(t0, t1), cloudEnd);
        }
        else if (rayOrigin.z < zMin || rayOrigin.z > zMax)
        {
            tExit = -1.0f;
        }

        if (tExit > tEnter)
        {
            int cloudSteps = clamp(int(params.cloudStepCount), 1, 32);
            float cloudStepLength = (tExit - tEnter) / float(cloudSteps);
            float3 cloudOffset = params.cloudWindVelocity * params.fogTime;
            float3 cloudFrequency = float3(params.cloudScale, params.cloudScale * 1.6f, params.cloudScale);
            bool useHeight = params.cloudMaxY > params.cloudMinY;
            float heightFade = max((params.cloudMaxY - params.cloudMinY) * 0.25f, 0.001f);
            for (int c = 0; c < cloudSteps; ++c)
            {
                float t = tEnter + (float(c) + jitter) * cloudStepLength;
                float3 p = rayOrigin + rayDir * t;

                float heightMask = 1.0f;
                if (useHeight)
                {
                    heightMask = smoothstep(params.cloudMinY, params.cloudMinY + heightFade, p.y) * (1.0f - smoothstep(params.cloudMaxY - heightFade, params.cloudMaxY, p.y));
                }

                // Banks are a bit flatter than high (frequency in Y * 1.6), coverage cuts the gaps, softness the edges.
                float n = fogNoise((p - cloudOffset) * cloudFrequency);
                float bank = smoothstep(params.cloudCoverage, params.cloudCoverage + params.cloudSoftness, n);
                float density = params.cloudDensity * bank * heightMask;

                float stepTransmittance = exp(-density * cloudStepLength);
                float3 stepLight = params.cloudColor * (0.85f + bank * 0.25f);
                cloudLight += cloudTransmittance * (1.0f - stepTransmittance) * stepLight;
                cloudTransmittance *= stepTransmittance;
                if (cloudTransmittance < 0.01f)
                {
                    break;
                }
            }
        }
    }

    // Multi scatter: where there is fog, the scene behind it is spread (blurred) and bright light glows into the fog.
    float3 sceneBehindFog = sceneColor;
    float3 scatterGlow = float3(0.0f);
    if (params.scatterIntensity > 0.0f)
    {
        float3 blurred = ScatterTex.sample(samplerBilinear, inPs.uv0).rgb;
        float fogAmount = saturate(1.0f - fogTransmittance * cloudTransmittance);
        float amount = saturate(params.scatterBase + pow(fogAmount, max(params.scatterFade, 0.05f)));

        sceneBehindFog = mix(sceneColor, blurred, saturate(params.scatterBlurWeight * amount));

        // Only the part above the threshold glows, the colour of the light is kept.
        float luminance = dot(blurred, float3(0.2126f, 0.7152f, 0.0722f));
        float bright = max(luminance - params.scatterThreshold, 0.0f) / max(luminance, 0.0001f);
        scatterGlow = blurred * bright * params.scatterTint * (params.scatterIntensity * amount);
    }

    float3 color = (sceneBehindFog * fogTransmittance + fogInScatter) * cloudTransmittance + cloudLight + scatterGlow;

    // Light glow: halos of the point lights, along the view ray up to the surface.
    if (params.glowIntensity > 0.0f && params.glowLightCount > 0.5f)
    {
        float rayEnd = isSky ? params.maxDistance : surfaceDistance;
        color += lightGlow(params, rayOrigin, rayDir, rayEnd);
    }

    return float4(color, 1.0f);
}
