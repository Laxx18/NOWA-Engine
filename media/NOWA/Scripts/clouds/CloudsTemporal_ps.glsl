#version ogre_glsl_ver_330

//-------------------------------
// Temporal accumulation of the half-resolution clouds (CloudsComponent), see CloudsTemporal_ps.hlsl for the description.
//-------------------------------

vulkan_layout( ogre_t0 ) uniform texture2D CurrentTex;  // cloudsCurrent (rgb = cloud light, a = transmittance)
vulkan_layout( ogre_t1 ) uniform texture2D DistanceTex; // cloudsDistance
vulkan_layout( ogre_t2 ) uniform texture2D HistoryTex;  // cloudsHistory

vulkan( layout( ogre_s0 ) uniform sampler samplerPoint   );
vulkan( layout( ogre_s1 ) uniform sampler samplerPoint2  );
vulkan( layout( ogre_s2 ) uniform sampler samplerHistory );

vulkan( layout( ogre_P0 ) uniform Params { )
    uniform mat4  invViewProjMatrix;
    uniform mat4  invViewProjRot;     // inverse of projection * view rotation: camera-relative positions
    uniform vec3  cameraPosition;
    uniform mat4  cloudReprojection;
    uniform float cloudTemporalBlend;
    uniform float cloudHistoryValid;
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
    vec4 ndcPos = vec4(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0, rawDepth * 2.0 - 1.0, 1.0);
    vec4 worldPos = invViewProjRot * ndcPos; // camera relative
    return worldPos.xyz / worldPos.w;
}

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 maxPixel = textureSize( vkSampler2D( CurrentTex, samplerPoint ), 0 ) - ivec2(1, 1);

    vec4 current = texelFetch( vkSampler2D( CurrentTex, samplerPoint ), pixel, 0 );
    if (cloudTemporalBlend <= 0.0 || cloudHistoryValid < 0.5)
    {
        fragColour = current;
        return;
    }

    // Colour range of the current 3x3 neighbourhood
    vec4 minColour = current;
    vec4 maxColour = current;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            vec4 neighbour = texelFetch( vkSampler2D( CurrentTex, samplerPoint ), clamp(pixel + ivec2(x, y), ivec2(0, 0), maxPixel), 0 );
            minColour = min(minColour, neighbour);
            maxColour = max(maxColour, neighbour);
        }
    }

    // Camera relative cloud point of this pixel, into the last frame
    float cloudDistance = texelFetch( vkSampler2D( DistanceTex, samplerPoint2 ), pixel, 0 ).x;
    vec3 rayDir = normalize(getWorldPos(inPs.uv0, 0.5));
    vec4 previousClip = cloudReprojection * vec4(rayDir * cloudDistance, 1.0);
    if (previousClip.w <= 0.0001)
    {
        fragColour = current;
        return;
    }
    vec2 previousNdc = previousClip.xy / previousClip.w;
    vec2 previousUv = vec2(previousNdc.x * 0.5 + 0.5, 0.5 - previousNdc.y * 0.5);
    if (any(lessThan(previousUv, vec2(0.0, 0.0))) || any(greaterThan(previousUv, vec2(1.0, 1.0))))
    {
        fragColour = current;
        return;
    }

    vec4 history = textureLod( vkSampler2D( HistoryTex, samplerHistory ), previousUv, 0.0 );
    history = clamp(history, minColour, maxColour);

    fragColour = mix(current, history, clamp(cloudTemporalBlend, 0.0, 1.0));
}
