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
// Planet shell (cloudPlanetCentre.w > 0, written by UniversumComponent for the nearest planet with clouds): the layer is a spherical
// shell between the radii cloudPlanetShell.x and .y around the planet centre instead of a world-Y slab, cloudPlanetShell.z is the
// coverage of that planet. All noise is sampled in planet-local coordinates (cloudPlanetRotation = inverse planet orientation), so
// the clouds turn with the planet; the weather map is sampled in 3D on the bottom sphere, so there is no seam at the poles.
// Always volumetric (Sky Plane is ignored). cloudPlanetCentre.w < 0 = universe scene without a planet with clouds nearby: no clouds.
// All zero (never set, every scene without UniversumComponent) = the old world-Y layer, unless cloudPlanetOnly is set
// (CloudsComponent 'Planet Only'): then only the planet shell is ever drawn.
//
// MSAA: the material Postprocess/CloudsMsaa compiles this file with MSAA=1, the depth buffer is then read as Texture2DMS
// (sample 0). The component picks the node (Clouds / CloudsMsaa) that matches the workspace.
//
// Half resolution: this pass renders into two half-resolution targets (see CloudsCompositorNode.compositor):
//   target 0 = float4(cloud light, transmittance), target 1 = cloud distance (transmittance weighted, 1e6 = no cloud).
// The depth of the 2x2 full-resolution pixels is read and the farthest one is used, so sky pixels next to geometry get their
// clouds; CloudsComposite drops the clouds again on the pixels whose own surface is closer than the cloud distance.
// The march start is jittered differently every frame (cloudFrameJitter), CloudsTemporal accumulates the frames.
//
// All values are pushed every frame from CloudsComponent::update via a tracked closure.
//-------------------------------

Texture2D<float4> RT : register(t0);  // scene colour (not read by the half-resolution march, keeps the texture unit layout)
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

struct PS_OUTPUT
{
    float4 clouds   : SV_Target0; // rgb = cloud light, a = transmittance
    float  distance : SV_Target1; // transmittance weighted cloud distance, 1e6 = no cloud
};

static const float NO_CLOUD_DISTANCE = 1.0e6f;

static PS_OUTPUT noClouds()
{
    PS_OUTPUT outPs;
    outPs.clouds = float4(0.0f, 0.0f, 0.0f, 1.0f);
    outPs.distance = NO_CLOUD_DISTANCE;
    return outPs;
}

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
    // Planet shell: bottom/top are radii then, coverage is the one of the planet
    bool   planet;
    float3 planetCentre;
    float4 planetRotation;
};

static const float PI = 3.14159265f;

// World-space position reconstruction. DX NDC Z is already [0,1].
static float3 getWorldPos(float2 uv, float rawDepth, float4x4 invViewProjMatrix)
{
    float4 ndcPos = float4(uv.x * 2.0f - 1.0f, (1.0f - uv.y) * 2.0f - 1.0f, rawDepth, 1.0f);
    float4 worldPos = mul(invViewProjMatrix, ndcPos);
    return worldPos.xyz / worldPos.w;
}

// Rotates v by the quaternion q (x, y, z, w)
static float3 rotateByQuaternion(float3 v, float4 q)
{
    return v + 2.0f * cross(q.xyz, cross(q.xyz, v) + q.w * v);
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
    float3 q;
    float weather;
    if (cp.planet)
    {
        // Planet-local: height = distance from the centre, the wind shifts the 3D noise field
        float3 local = rotateByQuaternion(p - cp.planetCentre, cp.planetRotation);
        float r = max(length(local), 0.001f);
        h = saturate((r - cp.bottom) / (cp.top - cp.bottom));
        q = local - cp.windOffset;

        // Weather in 3D on the bottom sphere: no seam, no stretching at the poles
        float3 weatherPos = ((local / r) * cp.bottom - cp.windOffset) * cp.weatherScale;
        weather = ShapeNoise.SampleLevel(samplerShape, weatherPos, 0).r * 0.65f +
                  ShapeNoise.SampleLevel(samplerShape, weatherPos * 2.71f + float3(0.37f, 0.63f, 0.11f), 0).g * 0.35f;
    }
    else
    {
        h = saturate((p.y - cp.bottom) / (cp.top - cp.bottom));

        q = float3(p.x - cp.windOffset.x, p.y, p.z - cp.windOffset.z);

        // Weather / coverage: large blobs of the shape noise in XZ, two octaves against visible tiling.
        float2 weatherUv = q.xz * cp.weatherScale;
        weather = ShapeNoise.SampleLevel(samplerShape, float3(weatherUv.x, 0.21f, weatherUv.y), 0).r * 0.65f +
                  ShapeNoise.SampleLevel(samplerShape, float3(weatherUv.x * 2.71f + 0.37f, 0.63f, weatherUv.y * 2.71f + 0.11f), 0).g * 0.35f;
    }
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

// Planet shell: the planet itself shadows the clouds on its night side. 1 = sun visible, 0 = the sun ray from p hits the planet
// (taken as the sphere of the cloud bottom), soft over half the shell thickness. Without it the night side and the clouds behind
// the limb (looking toward the sun) got the full sun light with the strong forward scattering and outshone everything.
static float planetShadow(float3 p, float3 sunDirection, CloudParams cp)
{
    if (false == cp.planet)
    {
        return 1.0f;
    }
    float3 v = p - cp.planetCentre;
    float b = dot(v, sunDirection);
    if (b >= 0.0f)
    {
        return 1.0f;
    }
    float closest = sqrt(max(dot(v, v) - b * b, 0.0f));
    float softness = (cp.top - cp.bottom) * 0.5f;
    return smoothstep(cp.bottom - softness, cp.bottom + softness, closest);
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

PS_OUTPUT main
(
    PS_INPUT inPs,
    float4 gl_FragCoord : SV_Position,

    uniform float4x4 invViewProjMatrix,
    uniform float4x4 invViewProjRot,     // inverse of projection * view rotation: camera-relative positions, no precision loss far from the origin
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
    uniform float    horizonFade,

    uniform float4   cloudPlanetCentre,
    uniform float4   cloudPlanetRotation,
    uniform float4   cloudPlanetShell,
    uniform float    cloudFrameJitter,
    uniform float    cloudPlanetOnly
)
{
    const bool planetShell = cloudPlanetCentre.w > 0.5f;
    // Universe scene, no planet with clouds near: no clouds at all (the world-Y layer would hang in space)
    // 'Planet Only' (universe scene): never the world-Y layer, also not while the UniversumComponent sends nothing (editor)
    if (cloudPlanetCentre.w < -0.5f || (cloudPlanetOnly > 0.5f && false == planetShell) || cloudDensity <= 0.0f || (false == planetShell && cloudCoverage <= 0.0f) || (true == planetShell && cloudPlanetShell.z <= 0.0f))
    {
        return noClouds();
    }

    // Half resolution: the 2x2 full-resolution depth pixels of this pixel, the farthest surface wins.
    int2 pixel = int2(gl_FragCoord.xy) * 2;
    float surfaceDistance = 0.0f;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        int2 fullPixel = pixel + int2(k & 1, k >> 1);
#if MSAA
        float rawDepth = DepthTex.Load(fullPixel, 0).x;
#else
        float rawDepth = DepthTex.Load(int3(fullPixel, 0)).x;
#endif
        const bool isSky = rawDepth <= 0.000001f || rawDepth >= 0.999999f;
        surfaceDistance = max(surfaceDistance, isSky ? 1.0e9f : length(getWorldPos(inPs.uv0, rawDepth, invViewProjRot)));
    }

    // The ray direction comes from a point in the middle of the depth range, which is valid for sky pixels too
    // (reverse depth: the sky has depth 0, its reconstructed position would be at infinity).
    float3 rayDir = normalize(getWorldPos(inPs.uv0, 0.5f, invViewProjRot));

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
    cp.planet = planetShell;
    cp.planetCentre = cloudPlanetCentre.xyz;
    cp.planetRotation = cloudPlanetRotation;
    if (planetShell)
    {
        cp.bottom = cloudPlanetShell.x;
        cp.top = max(cloudPlanetShell.y, cloudPlanetShell.x + 1.0f);
        cp.coverage = cloudPlanetShell.z;
    }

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
    // Transmittance weighted distance of the cloud, for the reprojection and the depth test of the composite
    float weightedDistance = 0.0f;
    float distanceWeight = 0.0f;

    if (cloudMode > 0.5f && false == planetShell)
    {
        // Sky Plane: a single sample on the bottom plane, the layer thickness is integrated analytically.
        if (abs(rayDir.y) < 0.00001f)
        {
            return noClouds();
        }
        float t = (cloudBottom - cameraPosition.y) / rayDir.y;
        if (t <= 0.0f || t > min(maxDistance, surfaceDistance))
        {
            return noClouds();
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
            weightedDistance = t * (1.0f - transmittance);
            distanceWeight = 1.0f - transmittance;
        }
    }
    else
    {
        // Volumetric: march through the slab cloudBottom..cloudTop (or the planet shell).
        float tEnter = 0.0f;
        float tExit = -1.0f;
        if (planetShell)
        {
            // Ray against the two spheres of the shell. Only the first piece of the shell along the ray: below the layer from the
            // exit of the bottom sphere, inside from the camera, above from the entry of the top sphere; it ends at the bottom
            // sphere (the planet is behind it) or at the exit of the top sphere.
            float3 c = cp.planetCentre - cameraPosition;
            float b = dot(rayDir, c);
            float cc = dot(c, c);
            float discTop = b * b - (cc - cp.top * cp.top);
            if (discTop > 0.0f)
            {
                float sqTop = sqrt(discTop);
                float discBottom = b * b - (cc - cp.bottom * cp.bottom);
                float sqBottom = sqrt(max(discBottom, 0.0f));
                float cameraRadius = sqrt(cc);
                bool hitsBottom = discBottom > 0.0f && b - sqBottom > 0.0f;
                if (cameraRadius < cp.bottom)
                {
                    tEnter = b + sqBottom;
                    tExit = b + sqTop;
                }
                else
                {
                    tEnter = (cameraRadius <= cp.top) ? 0.0f : max(b - sqTop, 0.0f);
                    tExit = (true == hitsBottom) ? b - sqBottom : b + sqTop;
                }
            }
        }
        else if (abs(rayDir.y) > 0.00001f)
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
            return noClouds();
        }
        entryDistance = tEnter;

        int steps = clamp(int(marchSteps), 8, 128);
        float stepLength = (tExit - tEnter) / float(steps);
        // Different every frame (golden ratio sequence), the temporal pass averages the frames.
        float jitter = frac(interleavedGradientNoise(gl_FragCoord.xy) + cloudFrameJitter);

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
                float shadow = planetShadow(p, sunDirection, cp);
                float lightDepth = (shadow > 0.0f) ? lightOpticalDepth(p, sunDirection, lightStepCount, cloudDensity, cp) : 0.0f;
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

    // Fade out toward the horizon / max distance.
    float fade = 1.0f - smoothstep(maxDistance * (1.0f - horizonFade), maxDistance, entryDistance);
    transmittance = lerp(1.0f, transmittance, fade);
    cloudLight *= fade * brightness;

    PS_OUTPUT outPs;
    outPs.clouds = float4(cloudLight, transmittance);
    outPs.distance = (distanceWeight > 0.0001f && transmittance < 0.999f) ? weightedDistance / distanceWeight : NO_CLOUD_DISTANCE;
    return outPs;
}
