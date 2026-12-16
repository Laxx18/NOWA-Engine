//-------------------------------
// Planet haze on objects (phase 3 of the planet atmosphere), compositor nodes PlanetHaze / PlanetHazeMsaa.
//
// The sky pass (NOWASkyPostprocess) only colours the background. This pass does the same single scattering for every pixel that has
// geometry: the view ray from the camera to the surface (depth) is marched through the atmosphere shell of the nearest planet.
//   colour = scene * transmittance + inscatter
// so distant mountains fade into the sky colour, at dusk into the sunset colour, at night they just get darker.
//
// The constants are the same as in NOWASkyPostprocess (written by UniversumComponent::applyAtmosphereShaderConstants), plus
//   invViewProjRot: inverse of projection * view WITHOUT translation, the reconstructed position is relative to the camera
//   atmoHaze.x:     haze scale for objects (thin air near the ground, nearly the full sky coefficients from space), 0 = pass through
// All zero (never set) = the scene colour is passed through unchanged.
//
// Sky pixels (no depth, reverse depth: 0) are left alone, the sky pass already drew the atmosphere there.
// MSAA: the material Postprocess/PlanetHazeMsaa compiles this file with MSAA=1, the depth buffer is then read as Texture2DMS (sample 0).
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

float4x4 invViewProjRot;
float4 atmoCentre;   // xyz = planet centre relative to the camera, w > 0 = enabled
float4 atmoRadii;    // x = planet radius, y = atmosphere radius, z = scale height, w = intensity
float4 atmoSunDir;   // xyz = direction towards the sun, w = density
float4 atmoColor;    // xyz = rayleigh colour
float4 atmoSunset;   // xyz = mie tint when the sun is low
float4 atmoHaze;     // x = haze scale for objects

// Camera relative position of the surface. DX NDC Z is already [0,1].
static float3 getCameraRelativePos(float2 uv, float rawDepth)
{
    float4 ndcPos = float4(uv.x * 2.0f - 1.0f, (1.0f - uv.y) * 2.0f - 1.0f, rawDepth, 1.0f);
    float4 pos = mul(invViewProjRot, ndcPos);
    return pos.xyz / pos.w;
}

// Single scattering from the camera along d up to the distance surfaceDistance (same model as the sky pass, 6 steps).
// k scales the air density of the view path; the sun light reaching a sample keeps the full sky density (reddish at dusk).
static float3 planetHaze(float3 d, float surfaceDistance, float k, out float3 transmittance)
{
    transmittance = float3(1.0f, 1.0f, 1.0f);

    const float3 c = atmoCentre.xyz;
    const float rp = atmoRadii.x;
    const float ra = atmoRadii.y;
    const float h = max(atmoRadii.z, 1.0f);
    const float density = atmoSunDir.w;
    const float3 sunDir = atmoSunDir.xyz;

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

    const float3 betaR = atmoColor.xyz * (0.8f * density / h);
    const float betaM = 0.04f * density / h;
    const float3 betaE = betaR + betaM;

    const float ds = (t1 - t0) / 6.0f;
    float od = 0.0f;
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    [unroll]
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
    const float3 mieTint = lerp(float3(1.0f, 1.0f, 1.0f), atmoSunset.xyz, lowSun);

    transmittance = exp(-betaE * (k * od));
    return atmoRadii.w * k * sum * (betaR * phaseR + betaM * phaseM * mieTint);
}

float4 main
(
    PS_INPUT inPs,
    float4 gl_FragCoord : SV_Position
) : SV_Target
{
    float3 sceneColor = RT.Sample(samplerBilinear, inPs.uv0).rgb;

    if (atmoCentre.w <= 0.0f || atmoHaze.x <= 0.0f)
    {
        return float4(sceneColor, 1.0f);
    }

    int2 pixel = int2(gl_FragCoord.xy);
#if MSAA
    float rawDepth = DepthTex.Load(pixel, 0).x;
#else
    float rawDepth = DepthTex.Load(int3(pixel, 0)).x;
#endif

    // Sky / background: already done by the sky pass (reverse depth: the sky has depth 0)
    if (rawDepth <= 0.000001f || rawDepth >= 0.999999f)
    {
        return float4(sceneColor, 1.0f);
    }

    float3 toSurface = getCameraRelativePos(inPs.uv0, rawDepth);
    float surfaceDistance = length(toSurface);
    if (surfaceDistance <= 0.001f)
    {
        return float4(sceneColor, 1.0f);
    }

    float3 transmittance;
    float3 inscatter = planetHaze(toSurface / surfaceDistance, surfaceDistance, atmoHaze.x, transmittance);
    return float4(sceneColor * transmittance + inscatter, 1.0f);
}
