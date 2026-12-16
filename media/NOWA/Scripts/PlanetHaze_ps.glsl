#version ogre_glsl_ver_330

//-------------------------------
// Planet haze on objects (phase 3 of the planet atmosphere), see PlanetHaze_ps.hlsl for the description.
// MSAA=1 (material Postprocess/PlanetHazeMsaa): the depth buffer is a multisampled texture, sample 0 is read.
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
    uniform mat4 invViewProjRot;
    uniform vec4 atmoCentre;
    uniform vec4 atmoRadii;
    uniform vec4 atmoSunDir;
    uniform vec4 atmoColor;
    uniform vec4 atmoSunset;
    uniform vec4 atmoHaze;
vulkan( }; )

vulkan_layout( location = 0 )
out vec4 fragColour;

vulkan_layout( location = 0 )
in block
{
    vec2 uv0;
} inPs;

vec3 getCameraRelativePos(vec2 uv, float rawDepth)
{
    // Flip Y: Ogre UV (0,0) = top-left, NDC (-1,-1) = bottom-left. GL NDC Z in [-1,1].
    vec4 ndcPos = vec4(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0, rawDepth * 2.0 - 1.0, 1.0);
    vec4 pos = invViewProjRot * ndcPos;
    return pos.xyz / pos.w;
}

vec3 planetHaze(vec3 d, float surfaceDistance, float k, out vec3 transmittance)
{
    transmittance = vec3(1.0, 1.0, 1.0);

    vec3 c = atmoCentre.xyz;
    float rp = atmoRadii.x;
    float ra = atmoRadii.y;
    float h = max(atmoRadii.z, 1.0);
    float density = atmoSunDir.w;
    vec3 sunDir = atmoSunDir.xyz;

    float b = dot(d, c);
    float cc = dot(c, c);
    float disc = b * b - (cc - ra * ra);
    if (disc <= 0.0)
    {
        return vec3(0.0, 0.0, 0.0);
    }

    float sq = sqrt(disc);
    float t0 = max(b - sq, 0.0);
    float t1 = min(b + sq, surfaceDistance);
    if (t1 <= t0)
    {
        return vec3(0.0, 0.0, 0.0);
    }

    vec3 betaR = atmoColor.xyz * (0.8 * density / h);
    float betaM = 0.04 * density / h;
    vec3 betaE = betaR + vec3(betaM);

    float ds = (t1 - t0) / 6.0;
    float od = 0.0;
    vec3 sum = vec3(0.0, 0.0, 0.0);
    for (int i = 0; i < 6; ++i)
    {
        float t = t0 + (float(i) + 0.5) * ds;
        vec3 pos = d * t - c;
        float r = max(length(pos), 0.001);
        float dens = exp(-max(r - rp, 0.0) / h);
        od += dens * ds * 0.5;
        float cosS = dot(pos / r, sunDir);
        float odSun = h * dens / max(cosS + 0.15, 0.03);
        float shadow = smoothstep(0.0, 1.0, clamp((cosS + 0.12) / 0.14, 0.0, 1.0));
        sum += dens * ds * shadow * exp(-betaE * (k * od + odSun));
        od += dens * ds * 0.5;
    }

    float mu = dot(d, sunDir);
    float phaseR = 0.0596831 * (1.0 + mu * mu);
    float g = 0.8;
    float phaseM = 0.0795775 * (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * mu, 0.0001), 1.5);
    float lowSun = 1.0 - clamp(dot(normalize(-c), sunDir) / 0.35, 0.0, 1.0);
    vec3 mieTint = mix(vec3(1.0, 1.0, 1.0), atmoSunset.xyz, lowSun);

    transmittance = exp(-betaE * (k * od));
    return atmoRadii.w * k * sum * (betaR * phaseR + vec3(betaM * phaseM) * mieTint);
}

void main()
{
    vec3 sceneColor = texture( vkSampler2D( RT, samplerBilinear ), inPs.uv0 ).rgb;

    if (atmoCentre.w <= 0.0 || atmoHaze.x <= 0.0)
    {
        fragColour = vec4(sceneColor, 1.0);
        return;
    }

    ivec2 pixel = ivec2(gl_FragCoord.xy);
#if MSAA
    float rawDepth = texelFetch( DepthTex, pixel, 0 ).x;
#else
    float rawDepth = texelFetch( vkSampler2D( DepthTex, samplerPoint ), pixel, 0 ).x;
#endif

    // Sky / background: already done by the sky pass (reverse depth: the sky has depth 0)
    if (rawDepth <= 0.000001 || rawDepth >= 0.999999)
    {
        fragColour = vec4(sceneColor, 1.0);
        return;
    }

    vec3 toSurface = getCameraRelativePos(inPs.uv0, rawDepth);
    float surfaceDistance = length(toSurface);
    if (surfaceDistance <= 0.001)
    {
        fragColour = vec4(sceneColor, 1.0);
        return;
    }

    vec3 transmittance;
    vec3 inscatter = planetHaze(toSurface / surfaceDistance, surfaceDistance, atmoHaze.x, transmittance);
    fragColour = vec4(sceneColor * transmittance + inscatter, 1.0);
}
