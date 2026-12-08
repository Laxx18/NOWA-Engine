//-------------------------------
// Procedural volumetric clouds compositor effect (CloudsComponent)
//
// The view ray of every pixel is intersected with the cloud layer cloudBottom..cloudTop (world Y) and marched through it up to
// the scene surface (reconstructed from the depth buffer) or maxDistance for the sky.
//
// Density per sample:
//   weather   ShapeNoise sampled in world XZ (weatherScale), cut by cloudCoverage -> where clouds may be
//   shape     ShapeNoise 3D: R = Perlin-Worley, GBA = Worley fbm (shapeScale), times the height gradient of cloudType
//   detail    DetailNoise 3D: Worley fbm (detailScale) erodes the edges, cloudBillow sets how much
//   wind      everything drifts with windOffset, the shape slowly changes with evolution
//
// Light: lightSteps toward the sun (Beer-Lambert with a multi-scattering approximation), dual-lobe Henyey-Greenstein phase
// (silverLining), ambient light of the scene (brighter at the top of the layer).
//
// cloudMode 1 = Sky Plane: one sample on the bottom plane and one light sample, for 2.5D games / the Steam Deck.
//
// MSAA: the material Postprocess/CloudsMsaa compiles this file with MSAA=1, the depth buffer is then read as Texture2DMS
// (sample 0). The component picks the node (Clouds / CloudsMsaa) that matches the workspace.
//
// All values are pushed every frame from CloudsComponent::update via a tracked closure.
//-------------------------------

Texture2D<float4> RT : register(t0);  // scene colour
#if MSAA
Texture2DMS<float> DepthTex : register(t1);
#else
Texture2D<float> DepthTex : register(t1);
#endif
Texture3D<float4> ShapeNoise : register(t2);
Texture3D<float4> DetailNoise : register(t3);

SamplerState samplerBilinear : register(s0);
SamplerState samplerShape : register(s2);
SamplerState samplerDetail : register(s3);

struct PS_INPUT
{
    float2 uv0 : TEXCOORD0;
};

struct CloudParams
{
    float  bottom;
    float  top;
    float  coverage;
    float  cloudType;
    float  billow;
    float  shapeScale;
    float  detailScale;
    float  weatherScale;
    float3 windOffset;
    float  evolution;
};

static const float PI = 3.14159265f;

// World-space position reconstruction. DX NDC Z is already [0,1].
static float3 getWorldPos(float2 uv, float rawDepth, float4x4 invViewProjMatrix)
{
    float4 ndcPos = float4(uv.x * 2.0f - 1.0f, (1.0f - uv.y) * 2.0f - 1.0f, rawDepth, 1.0f);
    float4 worldPos = mul(invViewProjMatrix, ndcPos);
    return worldPos.xyz / worldPos.w;
}

static float remap(float v, float lo, float hi, float newLo, float newHi)
{
    return newLo + (v - lo) * (newHi - newLo) / (hi - lo);
}

// Per pixel jitter of the march start, hides the banding of few steps.
static float interleavedGradientNoise(float2 pixel)
{
    return frac(52.9829189f * frac(dot(pixel, float2(0.06711056f, 0.00583715f))));
}

static float henyeyGreenstein(float cosTheta, float g)
{
    float g2 = g * g;
    return (1.0f - g2) / (4.0f * PI * pow(max(1.0f + g2 - 2.0f * g * cosTheta, 0.0001f), 1.5f));
}

// Height profile of the cloud type: 0 = flat stratus, 0.5 = stratocumulus, 1 = tall cumulus.
static float heightGradient(float h, float cloudType)
{
    float stratus = saturate(h / 0.08f) * (1.0f - saturate((h - 0.15f) / 0.15f));
    float stratoCumulus = saturate(h / 0.12f) * (1.0f - saturate((h - 0.35f) / 0.25f));
    float cumulus = saturate(h / 0.15f) * (1.0f - saturate((h - 0.6f) / 0.4f));
    float a = lerp(stratus, stratoCumulus, saturate(cloudType * 2.0f));
    return lerp(a, cumulus, saturate(cloudType * 2.0f - 1.0f));
}

// Cloud density 0..1 at a world position. cheap = without the detail erosion (light steps).
static float cloudDensityAt(float3 p, bool cheap, CloudParams cp, out float h)
{
    h = saturate((p.y - cp.bottom) / (cp.top - cp.bottom));

    float3 q = float3(p.x - cp.windOffset.x, p.y, p.z - cp.windOffset.z);

    // Weather / coverage: large blobs of the shape noise in XZ, two octaves against visible tiling.
    float2 weatherUv = q.xz * cp.weatherScale;
    float weather = ShapeNoise.SampleLevel(samplerShape, float3(weatherUv.x, 0.21f, weatherUv.y), 0).r * 0.65f +
                    ShapeNoise.SampleLevel(samplerShape, float3(weatherUv.x * 2.71f + 0.37f, 0.63f, weatherUv.y * 2.71f + 0.11f), 0).g * 0.35f;
    float localCoverage = smoothstep(1.0f - cp.coverage - 0.05f, 1.0f - cp.coverage + 0.3f, weather);
    if (localCoverage <= 0.001f)
    {
        return 0.0f;
    }

    float4 shape = ShapeNoise.SampleLevel(samplerShape, q * cp.shapeScale + float3(0.0f, cp.evolution * cp.shapeScale, 0.0f), 0);
    float lowFrequencyFbm = shape.g * 0.625f + shape.b * 0.25f + shape.a * 0.125f;
    float base = remap(shape.r, lowFrequencyFbm - 1.0f, 1.0f, 0.0f, 1.0f);
    base *= heightGradient(h, cp.cloudType);

    float density = saturate(remap(base, 1.0f - localCoverage, 1.0f, 0.0f, 1.0f)) * localCoverage;
    if (density <= 0.0f || cheap)
    {
        return density;
    }

    // Detail erosion: wispy at the bottom, billowy at the top. The evolution wraps after one shape tile, x3 keeps the detail seamless.
    float3 detail = DetailNoise.SampleLevel(samplerDetail, q * cp.detailScale + float3(0.0f, cp.evolution * cp.shapeScale * 3.0f, 0.0f), 0).rgb;
    float highFrequencyFbm = detail.r * 0.625f + detail.g * 0.25f + detail.b * 0.125f;
    float detailModifier = lerp(highFrequencyFbm, 1.0f - highFrequencyFbm, saturate(h * 8.0f));
    return saturate(remap(density, detailModifier * 0.35f * cp.billow, 1.0f, 0.0f, 1.0f));
}

// Optical depth toward the sun, steps grow with the distance.
static float lightOpticalDepth(float3 p, float3 sunDirection, int lightStepCount, float cloudDensity, CloudParams cp)
{
    float opticalDepth = 0.0f;
    float stepBase = (cp.top - cp.bottom) * 0.5f / float(max(lightStepCount, 1));
    float travelled = 0.0f;
    [loop]
    for (int j = 0; j < lightStepCount; ++j)
    {
        float stepLength = stepBase * float(j + 1);
        float3 q = p + sunDirection * (travelled + stepLength * 0.5f);
        travelled += stepLength;
        float h;
        opticalDepth += cloudDensityAt(q, true, cp, h) * cloudDensity * stepLength;
    }
    return opticalDepth;
}

// Beer-Lambert with a softer second term: light that is scattered several times reaches deeper into the cloud.
static float sunTransmittance(float opticalDepth)
{
    return max(exp(-opticalDepth), exp(-opticalDepth * 0.25f) * 0.7f);
}

float4 main
(
    PS_INPUT inPs,
    float4 gl_FragCoord : SV_Position,

    uniform float4x4 invViewProjMatrix,
    uniform float3   cameraPosition,

    uniform float    cloudMode,
    uniform float    cloudBottom,
    uniform float    cloudTop,
    uniform float    cloudCoverage,
    uniform float    cloudType,
    uniform float    cloudDensity,
    uniform float    cloudBillow,
    uniform float    shapeScale,
    uniform float    detailScale,
    uniform float    weatherScale,
    uniform float3   windOffset,
    uniform float    evolution,

    uniform float3   sunDirection,
    uniform float3   sunColor,
    uniform float3   ambientColor,
    uniform float    silverLining,
    uniform float    ambientStrength,
    uniform float    brightness,
    uniform float3   cloudColor,

    uniform float    marchSteps,
    uniform float    lightSteps,
    uniform float    maxDistance,
    uniform float    horizonFade
) : SV_Target
{
    float3 sceneColor = RT.Sample(samplerBilinear, inPs.uv0).rgb;

    if (cloudCoverage <= 0.0f || cloudDensity <= 0.0f)
    {
        return float4(sceneColor, 1.0f);
    }

    int2 pixel = int2(gl_FragCoord.xy);
#if MSAA
    float rawDepth = DepthTex.Load(pixel, 0).x;
#else
    float rawDepth = DepthTex.Load(int3(pixel, 0)).x;
#endif

    // The ray direction comes from a point in the middle of the depth range, which is valid for sky pixels too
    // (reverse depth: the sky has depth 0, its reconstructed position would be at infinity).
    float3 rayDir = normalize(getWorldPos(inPs.uv0, 0.5f, invViewProjMatrix) - cameraPosition);
    const bool isSky = rawDepth <= 0.000001f || rawDepth >= 0.999999f;
    float surfaceDistance = isSky ? 1.0e9f : length(getWorldPos(inPs.uv0, rawDepth, invViewProjMatrix) - cameraPosition);

    CloudParams cp;
    cp.bottom = cloudBottom;
    cp.top = cloudTop;
    cp.coverage = cloudCoverage;
    cp.cloudType = cloudType;
    cp.billow = cloudBillow;
    cp.shapeScale = shapeScale;
    cp.detailScale = detailScale;
    cp.weatherScale = weatherScale;
    cp.windOffset = windOffset;
    cp.evolution = evolution;

    float cosTheta = dot(rayDir, sunDirection);
    float phase = 0.7f * henyeyGreenstein(cosTheta, 0.6f) + 0.3f * henyeyGreenstein(cosTheta, -0.2f);
    // Relative to isotropic scattering (1 / 4 pi), so silverLining 0 = evenly lit.
    phase = lerp(1.0f, phase * 4.0f * PI, silverLining);
    int lightStepCount = clamp(int(lightSteps), 0, 8);
    float3 sunLight = sunColor * cloudColor;
    float3 ambientLight = ambientColor * cloudColor * ambientStrength;

    float transmittance = 1.0f;
    float3 cloudLight = float3(0.0f, 0.0f, 0.0f);
    float entryDistance = 0.0f;

    if (cloudMode > 0.5f)
    {
        // Sky Plane: a single sample on the bottom plane, the layer thickness is integrated analytically.
        if (abs(rayDir.y) < 0.00001f)
        {
            return float4(sceneColor, 1.0f);
        }
        float t = (cloudBottom - cameraPosition.y) / rayDir.y;
        if (t <= 0.0f || t > min(maxDistance, surfaceDistance))
        {
            return float4(sceneColor, 1.0f);
        }
        entryDistance = t;
        float thickness = cloudTop - cloudBottom;
        float3 p = cameraPosition + rayDir * t;
        p.y = cloudBottom + thickness * 0.3f;

        float h;
        float density = cloudDensityAt(p, false, cp, h);
        if (density > 0.0f)
        {
            float opticalDepth = density * cloudDensity * thickness * 0.5f;
            float3 lightSample = p + float3(sunDirection.x, 0.0f, sunDirection.z) * thickness * 0.5f;
            float hl;
            float lightDepth = (lightStepCount > 0) ? cloudDensityAt(lightSample, true, cp, hl) * cloudDensity * thickness * 0.5f : 0.0f;
            float3 sampleLight = sunLight * sunTransmittance(lightDepth) * phase + ambientLight * 0.65f;
            transmittance = exp(-opticalDepth);
            cloudLight = sampleLight * (1.0f - transmittance);
        }
    }
    else
    {
        // Volumetric: march through the slab cloudBottom..cloudTop.
        float tEnter = 0.0f;
        float tExit = -1.0f;
        if (abs(rayDir.y) > 0.00001f)
        {
            float t0 = (cloudBottom - cameraPosition.y) / rayDir.y;
            float t1 = (cloudTop - cameraPosition.y) / rayDir.y;
            tEnter = max(min(t0, t1), 0.0f);
            tExit = max(t0, t1);
        }
        else if (cameraPosition.y >= cloudBottom && cameraPosition.y <= cloudTop)
        {
            tExit = maxDistance;
        }
        tExit = min(tExit, min(maxDistance, surfaceDistance));

        if (tExit <= tEnter)
        {
            return float4(sceneColor, 1.0f);
        }
        entryDistance = tEnter;

        int steps = clamp(int(marchSteps), 8, 128);
        float stepLength = (tExit - tEnter) / float(steps);
        float jitter = interleavedGradientNoise(gl_FragCoord.xy);

        [loop]
        for (int i = 0; i < steps; ++i)
        {
            float t = tEnter + (float(i) + jitter) * stepLength;
            float3 p = cameraPosition + rayDir * t;

            float h;
            float density = cloudDensityAt(p, false, cp, h);
            if (density > 0.0f)
            {
                float extinction = density * cloudDensity;
                float lightDepth = lightOpticalDepth(p, sunDirection, lightStepCount, cloudDensity, cp);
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

    // Fade out toward the horizon / max distance.
    float fade = 1.0f - smoothstep(maxDistance * (1.0f - horizonFade), maxDistance, entryDistance);
    transmittance = lerp(1.0f, transmittance, fade);
    cloudLight *= fade * brightness;

    return float4(sceneColor * transmittance + cloudLight, 1.0f);
}
