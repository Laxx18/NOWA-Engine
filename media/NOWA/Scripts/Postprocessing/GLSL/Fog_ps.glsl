#version ogre_glsl_ver_330

//-------------------------------
// Volumetric fog compositor effect (CompositorEffectFogComponent), see Fog_ps.hlsl for the description.
// MSAA=1 (material Postprocess/FogMsaa): the depth buffer is a multisampled texture, sample 0 is read.
//-------------------------------

vulkan_layout( ogre_t0 ) uniform texture2D RT;           // scene colour
#if MSAA
uniform sampler2DMS DepthTex;
#else
vulkan_layout( ogre_t1 ) uniform texture2D DepthTex;
#endif
vulkan_layout( ogre_t2 ) uniform texture2D ScatterTex;   // blurred scene, quarter resolution (multi scatter)

vulkan( layout( ogre_s0 ) uniform sampler samplerBilinear );
vulkan( layout( ogre_s1 ) uniform sampler samplerPoint   );

vulkan( layout( ogre_P0 ) uniform Params { )
    uniform mat4  invViewProjMatrix;
    uniform vec3  cameraPosition;
    uniform float fogTime;

    uniform float depthFogDensity;
    uniform float depthFogStart;
    uniform float maxDistance;

    uniform float heightFogDensity;
    uniform float heightFogStart;
    uniform float heightFogEnd;

    uniform vec3  fogColor;
    uniform float fogSkyBlend;

    uniform float noiseAmount;
    uniform float noiseScale;
    uniform vec3  windVelocity;
    uniform float stepCount;

    uniform float cloudDensity;
    uniform float cloudZStart;
    uniform float cloudZEnd;
    uniform float cloudMinY;
    uniform float cloudMaxY;
    uniform float cloudCoverage;
    uniform float cloudSoftness;
    uniform float cloudScale;
    uniform vec3  cloudWindVelocity;
    uniform vec3  cloudColor;
    uniform float cloudStepCount;

    uniform float scatterIntensity;
    uniform float scatterBlurWeight;
    uniform float scatterThreshold;
    uniform vec3  scatterTint;
    uniform float scatterFade;
    uniform float scatterBase;

    uniform float glowIntensity;
    uniform float glowLightCount;
    uniform vec4  glowLightPos[16];
    uniform vec4  glowLightColor[16];
vulkan( }; )

vulkan_layout( location = 0 )
out vec4 fragColour;

vulkan_layout( location = 0 )
in block
{
    vec2 uv0;
} inPs;

vec3 getWorldPos(vec2 uv, float rawDepth)
{
    // Flip Y: Ogre UV (0,0) = top-left, NDC (-1,-1) = bottom-left. GL NDC Z in [-1,1].
    vec4 ndcPos = vec4(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0, rawDepth * 2.0 - 1.0, 1.0);
    vec4 worldPos = invViewProjMatrix * ndcPos;
    return worldPos.xyz / worldPos.w;
}

float hash13(vec3 p)
{
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}

float valueNoise(vec3 x)
{
    vec3 i = floor(x);
    vec3 f = fract(x);
    f = f * f * (3.0 - 2.0 * f);

    float n000 = hash13(i);
    float n100 = hash13(i + vec3(1.0, 0.0, 0.0));
    float n010 = hash13(i + vec3(0.0, 1.0, 0.0));
    float n110 = hash13(i + vec3(1.0, 1.0, 0.0));
    float n001 = hash13(i + vec3(0.0, 0.0, 1.0));
    float n101 = hash13(i + vec3(1.0, 0.0, 1.0));
    float n011 = hash13(i + vec3(0.0, 1.0, 1.0));
    float n111 = hash13(i + vec3(1.0, 1.0, 1.0));

    float nx00 = mix(n000, n100, f.x);
    float nx10 = mix(n010, n110, f.x);
    float nx01 = mix(n001, n101, f.x);
    float nx11 = mix(n011, n111, f.x);
    return mix(mix(nx00, nx10, f.y), mix(nx01, nx11, f.y), f.z);
}

float fogNoise(vec3 p)
{
    return valueNoise(p) * 0.65 + valueNoise(p * 2.13 + 17.3) * 0.35;
}

// Halo of all glow lights along the view ray (camera -> rayEnd), see Fog_ps.hlsl for the description.
vec3 lightGlow(vec3 rayOrigin, vec3 rayDir, float rayEnd)
{
    vec3 glow = vec3(0.0);
    int count = clamp(int(glowLightCount), 0, 16);

    for (int i = 0; i < count; ++i)
    {
        vec3 toLight = glowLightPos[i].xyz - rayOrigin;
        float t0 = dot(toLight, rayDir);
        float h2 = max(dot(toLight, toLight) - t0 * t0, 0.0);
        float range = max(glowLightPos[i].w, 0.001);
        float fade = clamp(1.0 - sqrt(h2) / range, 0.0, 1.0);
        if (fade <= 0.0)
        {
            continue;
        }
        float size = max(glowLightColor[i].w, 0.001);
        float a = sqrt(h2 + size * size);
        float integral = (atan((rayEnd - t0) / a) - atan(-t0 / a)) / a;
        glow += glowLightColor[i].rgb * (integral * size * 0.3183099 * fade * fade);
    }
    return glow * glowIntensity;
}

float interleavedGradientNoise(vec2 pixel)
{
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

void main()
{
    vec3 sceneColor = texture( vkSampler2D( RT, samplerBilinear ), inPs.uv0 ).rgb;
    ivec2 pixel = ivec2(gl_FragCoord.xy);
#if MSAA
    float rawDepth = texelFetch( DepthTex, pixel, 0 ).x;
#else
    float rawDepth = texelFetch( vkSampler2D( DepthTex, samplerPoint ), pixel, 0 ).x;
#endif

    vec3 surfacePos = getWorldPos(inPs.uv0, rawDepth);
    // The ray of this pixel. Not simply camera -> surface: with an orthographic camera (2D mode of the FollowCamera2D) all rays are
    // parallel, the camera -> surface direction was wrong everywhere except the screen centre (the light halos sat at the level edges).
    // Two points of the pixel's ray (depth 0.25 / 0.75, both in front of the camera with normal and reverse depth) give its direction,
    // its origin is the point nearest to the camera position: for a perspective camera exactly the camera position.
    vec3 rayPointA = getWorldPos(inPs.uv0, 0.25);
    vec3 rayPointB = getWorldPos(inPs.uv0, 0.75);
    vec3 lineDir = normalize(rayPointB - rayPointA);
    vec3 rayOrigin = rayPointA + lineDir * dot(cameraPosition - rayPointA, lineDir);
    if (dot(lineDir, (rayPointA + rayPointB) * 0.5 - rayOrigin) < 0.0)
    {
        lineDir = -lineDir;
    }

    // Sky: depth 1 (normal depth) or 0 (reverse depth), the surface position is at infinity there.
    bool isSky = rawDepth >= 0.99999 || rawDepth <= 0.000001;
    vec3 toSurface = surfacePos - rayOrigin;
    float surfaceDistance = isSky ? 1.0e30 : length(toSurface);
    vec3 rayDir = isSky ? lineDir : toSurface / max(surfaceDistance, 0.0001);

    float endDistance = isSky ? maxDistance : min(surfaceDistance, maxDistance);
    float startDistance = min(depthFogStart, endDistance);
    float marchLength = endDistance - startDistance;
    float jitter = interleavedGradientNoise(gl_FragCoord.xy);

    // Fog and cloud layer are kept apart (transmittance + in-scattered light), so the multi scatter can be put in between.
    float fogTransmittance = 1.0;
    vec3 fogInScatter = vec3(0.0);
    float cloudTransmittance = 1.0;
    vec3 cloudLight = vec3(0.0);

    // Without any density the march is skipped (e.g. only light glow or multi scatter wanted).
    if (marchLength > 0.0 && (depthFogDensity > 0.0 || heightFogDensity > 0.0))
    {
        int steps = clamp(int(stepCount), 1, 64);
        float stepLength = marchLength / float(steps);
        float heightRange = max(heightFogEnd - heightFogStart, 0.001);
        vec3 windOffset = windVelocity * fogTime;

        float transmittance = 1.0;
        vec3 inScatter = vec3(0.0);

        for (int i = 0; i < steps; ++i)
        {
            float t = startDistance + (float(i) + jitter) * stepLength;
            vec3 p = rayOrigin + rayDir * t;

            float heightFactor = 1.0 - clamp((p.y - heightFogStart) / heightRange, 0.0, 1.0);
            float density = depthFogDensity + heightFogDensity * heightFactor;

            float noise = fogNoise((p - windOffset) * noiseScale);
            density *= max(0.0, mix(1.0, noise * 2.0, noiseAmount));

            float stepTransmittance = exp(-density * stepLength);
            vec3 stepLight = fogColor * mix(1.0, 0.75 + noise * 0.5, noiseAmount);
            inScatter += transmittance * (1.0 - stepTransmittance) * stepLight;
            transmittance *= stepTransmittance;
        }

        if (isSky)
        {
            transmittance = mix(1.0, transmittance, fogSkyBlend);
            inScatter *= fogSkyBlend;
        }

        fogTransmittance = transmittance;
        fogInScatter = inScatter;
    }

    // Cloud layer: drifting fog banks inside a world-Z slab (e.g. between the camera and the play plane). The banks have
    // gaps (cloudCoverage), so blocks and enemies are hidden only in places. It sits in front of the regular fog.
    if (cloudDensity > 0.0)
    {
        float cloudEnd = isSky ? maxDistance : surfaceDistance;
        float zMin = min(cloudZStart, cloudZEnd);
        float zMax = max(cloudZStart, cloudZEnd);
        float tEnter = 0.0;
        float tExit = cloudEnd;
        if (abs(rayDir.z) > 0.00001)
        {
            float t0 = (zMin - rayOrigin.z) / rayDir.z;
            float t1 = (zMax - rayOrigin.z) / rayDir.z;
            tEnter = max(min(t0, t1), 0.0);
            tExit = min(max(t0, t1), cloudEnd);
        }
        else if (rayOrigin.z < zMin || rayOrigin.z > zMax)
        {
            tExit = -1.0;
        }

        if (tExit > tEnter)
        {
            int cloudSteps = clamp(int(cloudStepCount), 1, 32);
            float cloudStepLength = (tExit - tEnter) / float(cloudSteps);
            vec3 cloudOffset = cloudWindVelocity * fogTime;
            vec3 cloudFrequency = vec3(cloudScale, cloudScale * 1.6, cloudScale);
            bool useHeight = cloudMaxY > cloudMinY;
            float heightFade = max((cloudMaxY - cloudMinY) * 0.25, 0.001);
            for (int c = 0; c < cloudSteps; ++c)
            {
                float t = tEnter + (float(c) + jitter) * cloudStepLength;
                vec3 p = rayOrigin + rayDir * t;

                float heightMask = 1.0;
                if (useHeight)
                {
                    heightMask = smoothstep(cloudMinY, cloudMinY + heightFade, p.y) * (1.0 - smoothstep(cloudMaxY - heightFade, cloudMaxY, p.y));
                }

                // Banks are a bit flatter than high (frequency in Y * 1.6), coverage cuts the gaps, softness the edges.
                float n = fogNoise((p - cloudOffset) * cloudFrequency);
                float bank = smoothstep(cloudCoverage, cloudCoverage + cloudSoftness, n);
                float density = cloudDensity * bank * heightMask;

                float stepTransmittance = exp(-density * cloudStepLength);
                vec3 stepLight = cloudColor * (0.85 + bank * 0.25);
                cloudLight += cloudTransmittance * (1.0 - stepTransmittance) * stepLight;
                cloudTransmittance *= stepTransmittance;
                if (cloudTransmittance < 0.01)
                {
                    break;
                }
            }
        }
    }

    // Multi scatter: where there is fog, the scene behind it is spread (blurred) and bright light glows into the fog.
    vec3 sceneBehindFog = sceneColor;
    vec3 scatterGlow = vec3(0.0);
    if (scatterIntensity > 0.0)
    {
        vec3 blurred = texture( vkSampler2D( ScatterTex, samplerBilinear ), inPs.uv0 ).rgb;
        float fogAmount = clamp(1.0 - fogTransmittance * cloudTransmittance, 0.0, 1.0);
        float amount = clamp(scatterBase + pow(fogAmount, max(scatterFade, 0.05)), 0.0, 1.0);

        sceneBehindFog = mix(sceneColor, blurred, clamp(scatterBlurWeight * amount, 0.0, 1.0));

        // Only the part above the threshold glows, the colour of the light is kept.
        float luminance = dot(blurred, vec3(0.2126, 0.7152, 0.0722));
        float bright = max(luminance - scatterThreshold, 0.0) / max(luminance, 0.0001);
        scatterGlow = blurred * bright * scatterTint * (scatterIntensity * amount);
    }

    vec3 color = (sceneBehindFog * fogTransmittance + fogInScatter) * cloudTransmittance + cloudLight + scatterGlow;

    // Light glow: halos of the point lights, along the view ray up to the surface.
    if (glowIntensity > 0.0 && glowLightCount > 0.5)
    {
        float rayEnd = isSky ? maxDistance : surfaceDistance;
        color += lightGlow(rayOrigin, rayDir, rayEnd);
    }

    fragColour = vec4(color, 1.0);
}
