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
    vec3 toSurface = surfacePos - cameraPosition;
    float surfaceDistance = length(toSurface);
    vec3 rayDir = toSurface / max(surfaceDistance, 0.0001);

    bool isSky = rawDepth >= 0.99999;
    float endDistance = isSky ? maxDistance : min(surfaceDistance, maxDistance);
    float startDistance = min(depthFogStart, endDistance);
    float marchLength = endDistance - startDistance;
    float jitter = interleavedGradientNoise(gl_FragCoord.xy);
    vec3 color = sceneColor;

    if (marchLength > 0.0)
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
            vec3 p = cameraPosition + rayDir * t;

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

        color = sceneColor * transmittance + inScatter;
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
            float t0 = (zMin - cameraPosition.z) / rayDir.z;
            float t1 = (zMax - cameraPosition.z) / rayDir.z;
            tEnter = max(min(t0, t1), 0.0);
            tExit = min(max(t0, t1), cloudEnd);
        }
        else if (cameraPosition.z < zMin || cameraPosition.z > zMax)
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
            float cloudTransmittance = 1.0;
            vec3 cloudLight = vec3(0.0, 0.0, 0.0);

            for (int c = 0; c < cloudSteps; ++c)
            {
                float t = tEnter + (float(c) + jitter) * cloudStepLength;
                vec3 p = cameraPosition + rayDir * t;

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

            color = color * cloudTransmittance + cloudLight;
        }
    }

    fragColour = vec4(color, 1.0);
}
