//-------------------------------
// Volumetric fog compositor effect (CompositorEffectFogComponent)
//
// The view ray of every pixel is marched from the camera to the scene surface (or maxDistance for the sky / background, which
// has no depth). Each step takes fog out of the scene light and adds fog light, like light in a real volume:
//   density(p) = depthFogDensity                                   uniform fog everywhere
//              + heightFogDensity * heightFactor(p.y)              ground fog: full below heightFogStart, none above heightFogEnd
//   times the animated 3D noise (noiseAmount, noiseScale, windVelocity * time), so wisps drift through the level.
// Nothing happens closer than depthFogStart. Sky / background pixels get fogSkyBlend of the fog (0 = untouched, 1 = full).
//
// Cloud layer (cloudDensity > 0): a second, short march only inside the world-Z slab cloudZStart..cloudZEnd (optionally only
// between cloudMinY and cloudMaxY). The noise is cut at cloudCoverage, so separate fog banks drift with cloudWindVelocity
// and hide parts of the level (blocks, enemies) in places. It is composited in front of the regular fog.
//
// MSAA: the material Postprocess/FogMsaa compiles this file with MSAA=1, the depth buffer is then read as Texture2DMS
// (sample 0). The component picks the node (Fog / FogMsaa) that matches the workspace.
//
// All values are pushed every frame from CompositorEffectFogComponent::update via a tracked closure.
//-------------------------------

Texture2D<float4> RT : register(t0);  // scene colour
#if MSAA
Texture2DMS<float> DepthTex : register(t1);
#else
Texture2D<float> DepthTex : register(t1);
#endif

SamplerState samplerBilinear : register(s0);

struct PS_INPUT
{
    float2 uv0 : TEXCOORD0;
};

// World-space position reconstruction. DX NDC Z is already [0,1].
static float3 getWorldPos(float2 uv, float rawDepth, float4x4 invViewProjMatrix)
{
    float4 ndcPos = float4(uv.x * 2.0f - 1.0f, (1.0f - uv.y) * 2.0f - 1.0f, rawDepth, 1.0f);
    float4 worldPos = mul(invViewProjMatrix, ndcPos);
    return worldPos.xyz / worldPos.w;
}

// Cheap 3D value noise, no texture needed.
static float hash13(float3 p)
{
    p = frac(p * 0.1031f);
    p += dot(p, p.zyx + 31.32f);
    return frac((p.x + p.y) * p.z);
}

static float valueNoise(float3 x)
{
    float3 i = floor(x);
    float3 f = frac(x);
    f = f * f * (3.0f - 2.0f * f);

    float n000 = hash13(i);
    float n100 = hash13(i + float3(1, 0, 0));
    float n010 = hash13(i + float3(0, 1, 0));
    float n110 = hash13(i + float3(1, 1, 0));
    float n001 = hash13(i + float3(0, 0, 1));
    float n101 = hash13(i + float3(1, 0, 1));
    float n011 = hash13(i + float3(0, 1, 1));
    float n111 = hash13(i + float3(1, 1, 1));

    float nx00 = lerp(n000, n100, f.x);
    float nx10 = lerp(n010, n110, f.x);
    float nx01 = lerp(n001, n101, f.x);
    float nx11 = lerp(n011, n111, f.x);
    return lerp(lerp(nx00, nx10, f.y), lerp(nx01, nx11, f.y), f.z);
}

// Two octaves, 0..1
static float fogNoise(float3 p)
{
    return (valueNoise(p) * 0.65f + valueNoise(p * 2.13f + 17.3f) * 0.35f);
}

// Per pixel jitter of the march start, hides the banding of few steps.
static float interleavedGradientNoise(float2 pixel)
{
    return frac(52.9829189f * frac(dot(pixel, float2(0.06711056f, 0.00583715f))));
}

float4 main
(
    PS_INPUT inPs,
    float4 gl_FragCoord : SV_Position,

    uniform float4x4 invViewProjMatrix,
    uniform float3   cameraPosition,
    uniform float    fogTime,

    uniform float    depthFogDensity,
    uniform float    depthFogStart,
    uniform float    maxDistance,

    uniform float    heightFogDensity,
    uniform float    heightFogStart,
    uniform float    heightFogEnd,

    uniform float3   fogColor,
    uniform float    fogSkyBlend,

    uniform float    noiseAmount,
    uniform float    noiseScale,
    uniform float3   windVelocity,
    uniform float    stepCount,

    uniform float    cloudDensity,
    uniform float    cloudZStart,
    uniform float    cloudZEnd,
    uniform float    cloudMinY,
    uniform float    cloudMaxY,
    uniform float    cloudCoverage,
    uniform float    cloudSoftness,
    uniform float    cloudScale,
    uniform float3   cloudWindVelocity,
    uniform float3   cloudColor,
    uniform float    cloudStepCount
) : SV_Target
{
    float3 sceneColor = RT.Sample(samplerBilinear, inPs.uv0).rgb;
    int2 pixel = int2(gl_FragCoord.xy);
#if MSAA
    float rawDepth = DepthTex.Load(pixel, 0).x;
#else
    float rawDepth = DepthTex.Load(int3(pixel, 0)).x;
#endif

    float3 surfacePos = getWorldPos(inPs.uv0, rawDepth, invViewProjMatrix);
    float3 toSurface = surfacePos - cameraPosition;
    float surfaceDistance = length(toSurface);
    float3 rayDir = toSurface / max(surfaceDistance, 0.0001f);

    const bool isSky = rawDepth >= 0.99999f;
    float endDistance = isSky ? maxDistance : min(surfaceDistance, maxDistance);
    float startDistance = min(depthFogStart, endDistance);
    float marchLength = endDistance - startDistance;
    float jitter = interleavedGradientNoise(gl_FragCoord.xy);
    float3 color = sceneColor;

    if (marchLength > 0.0f)
    {
        int steps = clamp((int)stepCount, 1, 64);
        float stepLength = marchLength / (float)steps;
        float heightRange = max(heightFogEnd - heightFogStart, 0.001f);
        float3 windOffset = windVelocity * fogTime;

        float transmittance = 1.0f;
        float3 inScatter = float3(0.0f, 0.0f, 0.0f);

        [loop]
        for (int i = 0; i < steps; ++i)
        {
            float t = startDistance + ((float)i + jitter) * stepLength;
            float3 p = cameraPosition + rayDir * t;

            float heightFactor = 1.0f - saturate((p.y - heightFogStart) / heightRange);
            float density = depthFogDensity + heightFogDensity * heightFactor;

            float noise = fogNoise((p - windOffset) * noiseScale);
            density *= max(0.0f, lerp(1.0f, noise * 2.0f, noiseAmount));

            float stepTransmittance = exp(-density * stepLength);
            // Thicker wisps are a bit brighter, that gives the fog its body.
            float3 stepLight = fogColor * lerp(1.0f, 0.75f + noise * 0.5f, noiseAmount);
            inScatter += transmittance * (1.0f - stepTransmittance) * stepLight;
            transmittance *= stepTransmittance;
        }

        if (isSky)
        {
            transmittance = lerp(1.0f, transmittance, fogSkyBlend);
            inScatter *= fogSkyBlend;
        }

        color = sceneColor * transmittance + inScatter;
    }

    // Cloud layer: drifting fog banks inside a world-Z slab (e.g. between the camera and the play plane). The banks have
    // gaps (cloudCoverage), so blocks and enemies are hidden only in places. It sits in front of the regular fog.
    if (cloudDensity > 0.0f)
    {
        float cloudEnd = isSky ? maxDistance : surfaceDistance;
        float zMin = min(cloudZStart, cloudZEnd);
        float zMax = max(cloudZStart, cloudZEnd);
        float tEnter = 0.0f;
        float tExit = cloudEnd;
        if (abs(rayDir.z) > 0.00001f)
        {
            float t0 = (zMin - cameraPosition.z) / rayDir.z;
            float t1 = (zMax - cameraPosition.z) / rayDir.z;
            tEnter = max(min(t0, t1), 0.0f);
            tExit = min(max(t0, t1), cloudEnd);
        }
        else if (cameraPosition.z < zMin || cameraPosition.z > zMax)
        {
            tExit = -1.0f;
        }

        if (tExit > tEnter)
        {
            int cloudSteps = clamp(int(cloudStepCount), 1, 32);
            float cloudStepLength = (tExit - tEnter) / float(cloudSteps);
            float3 cloudOffset = cloudWindVelocity * fogTime;
            float3 cloudFrequency = float3(cloudScale, cloudScale * 1.6f, cloudScale);
            bool useHeight = cloudMaxY > cloudMinY;
            float heightFade = max((cloudMaxY - cloudMinY) * 0.25f, 0.001f);
            float cloudTransmittance = 1.0f;
            float3 cloudLight = float3(0.0f, 0.0f, 0.0f);

            [loop]
            for (int c = 0; c < cloudSteps; ++c)
            {
                float t = tEnter + (float(c) + jitter) * cloudStepLength;
                float3 p = cameraPosition + rayDir * t;

                float heightMask = 1.0f;
                if (useHeight)
                {
                    heightMask = smoothstep(cloudMinY, cloudMinY + heightFade, p.y) * (1.0f - smoothstep(cloudMaxY - heightFade, cloudMaxY, p.y));
                }

                // Banks are a bit flatter than high (frequency in Y * 1.6), coverage cuts the gaps, softness the edges.
                float n = fogNoise((p - cloudOffset) * cloudFrequency);
                float bank = smoothstep(cloudCoverage, cloudCoverage + cloudSoftness, n);
                float density = cloudDensity * bank * heightMask;

                float stepTransmittance = exp(-density * cloudStepLength);
                float3 stepLight = cloudColor * (0.85f + bank * 0.25f);
                cloudLight += cloudTransmittance * (1.0f - stepTransmittance) * stepLight;
                cloudTransmittance *= stepTransmittance;
                if (cloudTransmittance < 0.01f)
                {
                    break;
                }
            }

            color = color * cloudTransmittance + cloudLight;
        }
    }

    return float4(color, 1.0f);
}
