#version ogre_glsl_ver_330

//-------------------------------
// Procedural volumetric clouds compositor effect (CloudsComponent), see Clouds_ps.hlsl for the description.
// MSAA=1 (material Postprocess/CloudsMsaa): the depth buffer is a multisampled texture, sample 0 is read.
// Half resolution: output 0 = vec4(cloud light, transmittance), output 1 = transmittance weighted cloud distance (1e6 = no cloud).
//-------------------------------

vulkan_layout( ogre_t0 ) uniform texture2D RT;           // scene colour (not read by the half-resolution march, keeps the texture unit layout)
#if MSAA
uniform sampler2DMS DepthTex;
#else
vulkan_layout( ogre_t1 ) uniform texture2D DepthTex;
#endif
vulkan_layout( ogre_t2 ) uniform texture3D ShapeNoise;
vulkan_layout( ogre_t3 ) uniform texture3D DetailNoise;

vulkan( layout( ogre_s0 ) uniform sampler samplerBilinear );
vulkan( layout( ogre_s1 ) uniform sampler samplerPoint   );
vulkan( layout( ogre_s2 ) uniform sampler samplerShape   );
vulkan( layout( ogre_s3 ) uniform sampler samplerDetail  );

vulkan( layout( ogre_P0 ) uniform Params { )
    uniform mat4  invViewProjMatrix;
    uniform mat4  invViewProjRot;     // inverse of projection * view rotation: camera-relative positions
    uniform vec3  cameraPosition;

    uniform float cloudMode;
    uniform float cloudBottom;
    uniform float cloudTop;
    uniform float cloudCoverage;
    uniform float cloudType;
    uniform float cloudDensity;
    uniform float cloudBillow;
    uniform float shapeScale;
    uniform float detailScale;
    uniform float weatherScale;
    uniform vec3  windOffset;
    uniform float evolution;

    uniform vec3  sunDirection;
    uniform vec3  sunColor;
    uniform vec3  ambientColor;
    uniform float silverLining;
    uniform float ambientStrength;
    uniform float brightness;
    uniform vec3  cloudColor;

    uniform float marchSteps;
    uniform float lightSteps;
    uniform float maxDistance;
    uniform float horizonFade;

    uniform vec4  cloudPlanetCentre;
    uniform vec4  cloudPlanetRotation;
    uniform vec4  cloudPlanetShell;
    uniform float cloudFrameJitter;
    uniform float cloudPlanetOnly;
vulkan( }; )

layout( location = 0 ) out vec4 fragClouds;    // rgb = cloud light, a = transmittance
layout( location = 1 ) out float fragDistance; // transmittance weighted cloud distance, 1e6 = no cloud

const float NO_CLOUD_DISTANCE = 1.0e6;

vulkan_layout( location = 0 )
in block
{
    vec2 uv0;
} inPs;

const float PI = 3.14159265;

// Layer used by the density functions, set at the start of main: the world-Y slab, or radii + coverage of the planet shell
// (see Clouds_ps.hlsl for the planet shell description)
bool  gPlanet = false;
float gBottom = 0.0;
float gTop = 1.0;
float gCoverage = 0.0;

vec3 rotateByQuaternion(vec3 v, vec4 q)
{
    return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

vec3 getWorldPos(vec2 uv, float rawDepth)
{
    // Flip Y: Ogre UV (0,0) = top-left, NDC (-1,-1) = bottom-left. GL NDC Z in [-1,1].
    vec4 ndcPos = vec4(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0, rawDepth * 2.0 - 1.0, 1.0);
    vec4 worldPos = invViewProjRot * ndcPos; // camera relative
    return worldPos.xyz / worldPos.w;
}

float remap(float v, float lo, float hi, float newLo, float newHi)
{
    return newLo + (v - lo) * (newHi - newLo) / (hi - lo);
}

float interleavedGradientNoise(vec2 pixel)
{
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

float henyeyGreenstein(float cosTheta, float g)
{
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 0.0001), 1.5));
}

float heightGradient(float h, float type)
{
    float stratus = clamp(h / 0.08, 0.0, 1.0) * (1.0 - clamp((h - 0.15) / 0.15, 0.0, 1.0));
    float stratoCumulus = clamp(h / 0.12, 0.0, 1.0) * (1.0 - clamp((h - 0.35) / 0.25, 0.0, 1.0));
    float cumulus = clamp(h / 0.15, 0.0, 1.0) * (1.0 - clamp((h - 0.6) / 0.4, 0.0, 1.0));
    float a = mix(stratus, stratoCumulus, clamp(type * 2.0, 0.0, 1.0));
    return mix(a, cumulus, clamp(type * 2.0 - 1.0, 0.0, 1.0));
}

float cloudDensityAt(vec3 p, bool cheap, out float h)
{
    vec3 q;
    float weather;
    if (gPlanet)
    {
        vec3 local = rotateByQuaternion(p - cloudPlanetCentre.xyz, cloudPlanetRotation);
        float r = max(length(local), 0.001);
        h = clamp((r - gBottom) / (gTop - gBottom), 0.0, 1.0);
        q = local - windOffset;

        vec3 weatherPos = ((local / r) * gBottom - windOffset) * weatherScale;
        weather = textureLod(vkSampler3D(ShapeNoise, samplerShape), weatherPos, 0.0).r * 0.65 +
                  textureLod(vkSampler3D(ShapeNoise, samplerShape), weatherPos * 2.71 + vec3(0.37, 0.63, 0.11), 0.0).g * 0.35;
    }
    else
    {
        h = clamp((p.y - gBottom) / (gTop - gBottom), 0.0, 1.0);

        q = vec3(p.x - windOffset.x, p.y, p.z - windOffset.z);

        vec2 weatherUv = q.xz * weatherScale;
        weather = textureLod(vkSampler3D(ShapeNoise, samplerShape), vec3(weatherUv.x, 0.21, weatherUv.y), 0.0).r * 0.65 +
                  textureLod(vkSampler3D(ShapeNoise, samplerShape), vec3(weatherUv.x * 2.71 + 0.37, 0.63, weatherUv.y * 2.71 + 0.11), 0.0).g * 0.35;
    }
    float localCoverage = smoothstep(1.0 - gCoverage - 0.05, 1.0 - gCoverage + 0.3, weather);
    if (localCoverage <= 0.001)
    {
        return 0.0;
    }

    vec4 shape = textureLod(vkSampler3D(ShapeNoise, samplerShape), q * shapeScale + vec3(0.0, evolution * shapeScale, 0.0), 0.0);
    float lowFrequencyFbm = shape.g * 0.625 + shape.b * 0.25 + shape.a * 0.125;
    float base = remap(shape.r, lowFrequencyFbm - 1.0, 1.0, 0.0, 1.0);
    base *= heightGradient(h, cloudType);

    float density = clamp(remap(base, 1.0 - localCoverage, 1.0, 0.0, 1.0), 0.0, 1.0) * localCoverage;
    if (density <= 0.0 || cheap)
    {
        return density;
    }

    vec3 detail = textureLod(vkSampler3D(DetailNoise, samplerDetail), q * detailScale + vec3(0.0, evolution * shapeScale * 3.0, 0.0), 0.0).rgb;
    float highFrequencyFbm = detail.r * 0.625 + detail.g * 0.25 + detail.b * 0.125;
    float detailModifier = mix(highFrequencyFbm, 1.0 - highFrequencyFbm, clamp(h * 8.0, 0.0, 1.0));
    return clamp(remap(density, detailModifier * 0.35 * cloudBillow, 1.0, 0.0, 1.0), 0.0, 1.0);
}

float lightOpticalDepth(vec3 p, int lightStepCount)
{
    float opticalDepth = 0.0;
    float stepBase = (gTop - gBottom) * 0.5 / float(max(lightStepCount, 1));
    float travelled = 0.0;
    for (int j = 0; j < lightStepCount; ++j)
    {
        float stepLength = stepBase * float(j + 1);
        vec3 q = p + sunDirection * (travelled + stepLength * 0.5);
        travelled += stepLength;
        float h;
        opticalDepth += cloudDensityAt(q, true, h) * cloudDensity * stepLength;
    }
    return opticalDepth;
}

float sunTransmittance(float opticalDepth)
{
    return max(exp(-opticalDepth), exp(-opticalDepth * 0.25) * 0.7);
}

// Planet shell: the planet itself shadows the clouds on its night side. 1 = sun visible, 0 = the sun ray from p hits the planet
// (taken as the sphere of the cloud bottom), soft over half the shell thickness. Without it the night side and the clouds behind
// the limb (looking toward the sun) got the full sun light with the strong forward scattering and outshone everything.
float planetShadow(vec3 p)
{
    if (false == gPlanet)
    {
        return 1.0;
    }
    vec3 v = p - cloudPlanetCentre.xyz;
    float b = dot(v, sunDirection);
    if (b >= 0.0)
    {
        return 1.0;
    }
    float closest = sqrt(max(dot(v, v) - b * b, 0.0));
    float softness = (gTop - gBottom) * 0.5;
    return smoothstep(gBottom - softness, gBottom + softness, closest);
}

void main()
{
    gPlanet = cloudPlanetCentre.w > 0.5;
    gBottom = gPlanet ? cloudPlanetShell.x : cloudBottom;
    gTop = gPlanet ? max(cloudPlanetShell.y, cloudPlanetShell.x + 1.0) : cloudTop;
    gCoverage = gPlanet ? cloudPlanetShell.z : cloudCoverage;

    // Universe scene, no planet with clouds near: no clouds at all (the world-Y layer would hang in space)
    // 'Planet Only' (universe scene): never the world-Y layer, also not while the UniversumComponent sends nothing (editor)
    if (cloudPlanetCentre.w < -0.5 || (cloudPlanetOnly > 0.5 && false == gPlanet) || gCoverage <= 0.0 || cloudDensity <= 0.0)
    {
        fragClouds = vec4(0.0, 0.0, 0.0, 1.0);
        fragDistance = NO_CLOUD_DISTANCE;
        return;
    }

    // Half resolution: the 2x2 full-resolution depth pixels of this pixel, the farthest surface wins.
    ivec2 pixel = ivec2(gl_FragCoord.xy) * 2;
    float surfaceDistance = 0.0;
    for (int k = 0; k < 4; ++k)
    {
        ivec2 fullPixel = pixel + ivec2(k & 1, k >> 1);
#if MSAA
        float rawDepth = texelFetch( DepthTex, fullPixel, 0 ).x;
#else
        float rawDepth = texelFetch( vkSampler2D( DepthTex, samplerPoint ), fullPixel, 0 ).x;
#endif
        bool isSky = rawDepth <= 0.000001 || rawDepth >= 0.999999;
        surfaceDistance = max(surfaceDistance, isSky ? 1.0e9 : length(getWorldPos(inPs.uv0, rawDepth)));
    }

    vec3 rayDir = normalize(getWorldPos(inPs.uv0, 0.5));

    float cosTheta = dot(rayDir, sunDirection);
    float phase = 0.7 * henyeyGreenstein(cosTheta, 0.6) + 0.3 * henyeyGreenstein(cosTheta, -0.2);
    phase = mix(1.0, phase * 4.0 * PI, silverLining);
    int lightStepCount = clamp(int(lightSteps), 0, 8);
    vec3 sunLight = sunColor * cloudColor;
    vec3 ambientLight = ambientColor * cloudColor * ambientStrength;

    float transmittance = 1.0;
    vec3 cloudLight = vec3(0.0);
    float entryDistance = 0.0;
    // Transmittance weighted distance of the cloud, for the reprojection and the depth test of the composite
    float weightedDistance = 0.0;
    float distanceWeight = 0.0;

    if (cloudMode > 0.5 && !gPlanet)
    {
        if (abs(rayDir.y) < 0.00001)
        {
            fragClouds = vec4(0.0, 0.0, 0.0, 1.0);
            fragDistance = NO_CLOUD_DISTANCE;
            return;
        }
        float t = (cloudBottom - cameraPosition.y) / rayDir.y;
        if (t <= 0.0 || t > min(maxDistance, surfaceDistance))
        {
            fragClouds = vec4(0.0, 0.0, 0.0, 1.0);
            fragDistance = NO_CLOUD_DISTANCE;
            return;
        }
        entryDistance = t;
        float thickness = cloudTop - cloudBottom;
        vec3 p = cameraPosition + rayDir * t;
        p.y = cloudBottom + thickness * 0.3;

        float h;
        float density = cloudDensityAt(p, false, h);
        if (density > 0.0)
        {
            float opticalDepth = density * cloudDensity * thickness * 0.5;
            vec3 lightSample = p + vec3(sunDirection.x, 0.0, sunDirection.z) * thickness * 0.5;
            float hl;
            float lightDepth = (lightStepCount > 0) ? cloudDensityAt(lightSample, true, hl) * cloudDensity * thickness * 0.5 : 0.0;
            vec3 sampleLight = sunLight * sunTransmittance(lightDepth) * phase + ambientLight * 0.65;
            transmittance = exp(-opticalDepth);
            cloudLight = sampleLight * (1.0 - transmittance);
            weightedDistance = t * (1.0 - transmittance);
            distanceWeight = 1.0 - transmittance;
        }
    }
    else
    {
        float tEnter = 0.0;
        float tExit = -1.0;
        if (gPlanet)
        {
            // Ray against the two spheres of the shell, first piece along the ray only (see Clouds_ps.hlsl)
            vec3 c = cloudPlanetCentre.xyz - cameraPosition;
            float b = dot(rayDir, c);
            float cc = dot(c, c);
            float discTop = b * b - (cc - gTop * gTop);
            if (discTop > 0.0)
            {
                float sqTop = sqrt(discTop);
                float discBottom = b * b - (cc - gBottom * gBottom);
                float sqBottom = sqrt(max(discBottom, 0.0));
                float cameraRadius = sqrt(cc);
                bool hitsBottom = discBottom > 0.0 && b - sqBottom > 0.0;
                if (cameraRadius < gBottom)
                {
                    tEnter = b + sqBottom;
                    tExit = b + sqTop;
                }
                else
                {
                    tEnter = (cameraRadius <= gTop) ? 0.0 : max(b - sqTop, 0.0);
                    tExit = hitsBottom ? b - sqBottom : b + sqTop;
                }
            }
        }
        else if (abs(rayDir.y) > 0.00001)
        {
            float t0 = (cloudBottom - cameraPosition.y) / rayDir.y;
            float t1 = (cloudTop - cameraPosition.y) / rayDir.y;
            tEnter = max(min(t0, t1), 0.0);
            tExit = max(t0, t1);
        }
        else if (cameraPosition.y >= cloudBottom && cameraPosition.y <= cloudTop)
        {
            tExit = maxDistance;
        }
        tExit = min(tExit, min(maxDistance, surfaceDistance));

        if (tExit <= tEnter)
        {
            fragClouds = vec4(0.0, 0.0, 0.0, 1.0);
            fragDistance = NO_CLOUD_DISTANCE;
            return;
        }
        entryDistance = tEnter;

        int steps = clamp(int(marchSteps), 8, 128);
        float stepLength = (tExit - tEnter) / float(steps);
        // Different every frame (golden ratio sequence), the temporal pass averages the frames.
        float jitter = fract(interleavedGradientNoise(gl_FragCoord.xy) + cloudFrameJitter);

        for (int i = 0; i < steps; ++i)
        {
            float t = tEnter + (float(i) + jitter) * stepLength;
            vec3 p = cameraPosition + rayDir * t;

            float h;
            float density = cloudDensityAt(p, false, h);
            if (density > 0.0)
            {
                float extinction = density * cloudDensity;
                float shadow = planetShadow(p);
                float lightDepth = (shadow > 0.0) ? lightOpticalDepth(p, lightStepCount) : 0.0;
                vec3 sampleLight = sunLight * (sunTransmittance(lightDepth) * phase * shadow) + ambientLight * (0.3 + 0.7 * h);

                float stepTransmittance = exp(-extinction * stepLength);
                float stepWeight = transmittance * (1.0 - stepTransmittance);
                cloudLight += stepWeight * sampleLight;
                weightedDistance += stepWeight * t;
                distanceWeight += stepWeight;
                transmittance *= stepTransmittance;
                if (transmittance < 0.01)
                {
                    break;
                }
            }
        }
    }

    float fade = 1.0 - smoothstep(maxDistance * (1.0 - horizonFade), maxDistance, entryDistance);
    transmittance = mix(1.0, transmittance, fade);
    cloudLight *= fade * brightness;

    fragClouds = vec4(cloudLight, transmittance);
    fragDistance = (distanceWeight > 0.0001 && transmittance < 0.999) ? weightedDistance / distanceWeight : NO_CLOUD_DISTANCE;
}
