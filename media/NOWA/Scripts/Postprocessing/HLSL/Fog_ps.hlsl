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
// Multi scatter (scatterIntensity > 0): ScatterTex is the scene in quarter resolution, blurred twice
// (FogScatterDown_ps, FogScatterBlur_ps). Light that travels through fog arrives spread out, so where there is fog the scene behind
// it is mixed with the blurred image (scatterBlurWeight) and bright things add a halo (scatterIntensity, above scatterThreshold).
// The amount follows the fog: pow(1 - transmittance, scatterFade), plus scatterBase that is always there (soft bloom).
//
// Light glow (glowIntensity > 0): up to 16 point lights (glowLightPos xyz = position, w = fade range; glowLightColor rgb = colour *
// power, w = core size). The light in-scattered along the view ray from the camera to the surface is integrated exactly:
//   integral 1 / (h^2 + size^2 + (t - t0)^2) dt = (atan((tEnd - t0) / a) - atan(-t0 / a)) / a,  a = sqrt(h^2 + size^2)
// with h = distance of the light to the ray and t0 = ray distance of the point closest to the light. The halo therefore stops at
// walls and characters in front of the light and costs only a few instructions per light. Normalised so that a ray straight
// through the light gets colour * glowIntensity.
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
Texture2D<float4> ScatterTex : register(t2);  // blurred scene, quarter resolution (multi scatter)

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

// Halo of all glow lights along the view ray (camera -> rayEnd), see the description at the top.
static float3 lightGlow(float3 cameraPos, float3 rayDir, float rayEnd, float glowIntensity, float glowLightCount, float4 glowLightPos[16], float4 glowLightColor[16])
{
    float3 glow = float3(0.0f, 0.0f, 0.0f);
    int count = clamp((int)glowLightCount, 0, 16);

    [loop]
    for (int i = 0; i < count; ++i)
    {
        float3 toLight = glowLightPos[i].xyz - cameraPos;
        float t0 = dot(toLight, rayDir);
        float h2 = max(dot(toLight, toLight) - t0 * t0, 0.0f);
        float range = max(glowLightPos[i].w, 0.001f);
        float fade = saturate(1.0f - sqrt(h2) / range);
        if (fade <= 0.0f)
        {
            continue;
        }
        float size = max(glowLightColor[i].w, 0.001f);
        float a = sqrt(h2 + size * size);
        float integral = (atan((rayEnd - t0) / a) - atan(-t0 / a)) / a;
        glow += glowLightColor[i].rgb * (integral * size * 0.3183099f * fade * fade);
    }
    return glow * glowIntensity;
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
    uniform float    cloudStepCount,

    uniform float    scatterIntensity,
    uniform float    scatterBlurWeight,
    uniform float    scatterThreshold,
    uniform float3   scatterTint,
    uniform float    scatterFade,
    uniform float    scatterBase,

    uniform float    glowIntensity,
    uniform float    glowLightCount,
    uniform float4   glowLightPos[16],
    uniform float4   glowLightColor[16]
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
    // The ray of this pixel. Not simply camera -> surface: with an orthographic camera (2D mode of the FollowCamera2D) all rays are
    // parallel, the camera -> surface direction was wrong everywhere except the screen centre (the light halos sat at the level edges).
    // Two points of the pixel's ray (depth 0.25 / 0.75, both in front of the camera with normal and reverse depth) give its direction,
    // its origin is the point nearest to the camera position: for a perspective camera exactly the camera position.
    float3 rayPointA = getWorldPos(inPs.uv0, 0.25f, invViewProjMatrix);
    float3 rayPointB = getWorldPos(inPs.uv0, 0.75f, invViewProjMatrix);
    float3 lineDir = normalize(rayPointB - rayPointA);
    float3 rayOrigin = rayPointA + lineDir * dot(cameraPosition - rayPointA, lineDir);
    if (dot(lineDir, (rayPointA + rayPointB) * 0.5f - rayOrigin) < 0.0f)
    {
        lineDir = -lineDir;
    }

    // Sky: depth 1 (normal depth) or 0 (reverse depth), the surface position is at infinity there.
    bool isSky = rawDepth >= 0.99999f || rawDepth <= 0.000001f;
    float3 toSurface = surfacePos - rayOrigin;
    float surfaceDistance = isSky ? 1.0e30f : length(toSurface);
    float3 rayDir = isSky ? lineDir : toSurface / max(surfaceDistance, 0.0001f);

    float endDistance = isSky ? maxDistance : min(surfaceDistance, maxDistance);
    float startDistance = min(depthFogStart, endDistance);
    float marchLength = endDistance - startDistance;
    float jitter = interleavedGradientNoise(gl_FragCoord.xy);

    // Fog and cloud layer are kept apart (transmittance + in-scattered light), so the multi scatter can be put in between.
    float fogTransmittance = 1.0f;
    float3 fogInScatter = float3(0.0f, 0.0f, 0.0f);
    float cloudTransmittance = 1.0f;
    float3 cloudLight = float3(0.0f, 0.0f, 0.0f);

    // Without any density the march is skipped (e.g. only light glow or multi scatter wanted).
    if (marchLength > 0.0f && (depthFogDensity > 0.0f || heightFogDensity > 0.0f))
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
            float3 p = rayOrigin + rayDir * t;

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

        fogTransmittance = transmittance;
        fogInScatter = inScatter;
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
            int cloudSteps = clamp(int(cloudStepCount), 1, 32);
            float cloudStepLength = (tExit - tEnter) / float(cloudSteps);
            float3 cloudOffset = cloudWindVelocity * fogTime;
            float3 cloudFrequency = float3(cloudScale, cloudScale * 1.6f, cloudScale);
            bool useHeight = cloudMaxY > cloudMinY;
            float heightFade = max((cloudMaxY - cloudMinY) * 0.25f, 0.001f);

            [loop]
            for (int c = 0; c < cloudSteps; ++c)
            {
                float t = tEnter + (float(c) + jitter) * cloudStepLength;
                float3 p = rayOrigin + rayDir * t;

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
        }
    }

    // Multi scatter: where there is fog, the scene behind it is spread (blurred) and bright light glows into the fog.
    float3 sceneBehindFog = sceneColor;
    float3 scatterGlow = float3(0.0f, 0.0f, 0.0f);
    if (scatterIntensity > 0.0f)
    {
        float3 blurred = ScatterTex.Sample(samplerBilinear, inPs.uv0).rgb;
        float fogAmount = saturate(1.0f - fogTransmittance * cloudTransmittance);
        float amount = saturate(scatterBase + pow(fogAmount, max(scatterFade, 0.05f)));

        sceneBehindFog = lerp(sceneColor, blurred, saturate(scatterBlurWeight * amount));

        // Only the part above the threshold glows, the colour of the light is kept.
        float luminance = dot(blurred, float3(0.2126f, 0.7152f, 0.0722f));
        float bright = max(luminance - scatterThreshold, 0.0f) / max(luminance, 0.0001f);
        scatterGlow = blurred * bright * scatterTint * (scatterIntensity * amount);
    }

    float3 color = (sceneBehindFog * fogTransmittance + fogInScatter) * cloudTransmittance + cloudLight + scatterGlow;

    // Light glow: halos of the point lights, along the view ray up to the surface.
    if (glowIntensity > 0.0f && glowLightCount > 0.5f)
    {
        float rayEnd = isSky ? maxDistance : surfaceDistance;
        color += lightGlow(rayOrigin, rayDir, rayEnd, glowIntensity, glowLightCount, glowLightPos, glowLightColor);
    }

    return float4(color, 1.0f);
}
