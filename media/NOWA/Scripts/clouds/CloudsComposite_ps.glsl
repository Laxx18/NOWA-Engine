#version ogre_glsl_ver_330

//-------------------------------
// Puts the half-resolution clouds (CloudsComponent) onto the full-resolution scene, see CloudsComposite_ps.hlsl for the description.
// MSAA=1 (material Postprocess/CloudsCompositeMsaa): the depth buffer is a multisampled texture, sample 0 is read.
//-------------------------------

vulkan_layout( ogre_t0 ) uniform texture2D RT;          // scene colour
vulkan_layout( ogre_t1 ) uniform texture2D CloudsTex;   // cloudsResolved, half resolution
vulkan_layout( ogre_t2 ) uniform texture2D DistanceTex; // cloudsDistance, half resolution
#if MSAA
uniform sampler2DMS DepthTex;
#else
vulkan_layout( ogre_t3 ) uniform texture2D DepthTex;
#endif

vulkan( layout( ogre_s0 ) uniform sampler samplerScene    );
vulkan( layout( ogre_s1 ) uniform sampler samplerClouds   );
vulkan( layout( ogre_s2 ) uniform sampler samplerDistance );
vulkan( layout( ogre_s3 ) uniform sampler samplerDepth    );

vulkan( layout( ogre_P0 ) uniform Params { )
    uniform mat4  invViewProjMatrix;
    uniform mat4  invViewProjRot;     // inverse of projection * view rotation: camera-relative positions
    uniform vec3  cameraPosition;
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
    vec3 sceneColor = texture( vkSampler2D( RT, samplerScene ), inPs.uv0 ).rgb;

    ivec2 pixel = ivec2(gl_FragCoord.xy);
#if MSAA
    float rawDepth = texelFetch( DepthTex, pixel, 0 ).x;
#else
    float rawDepth = texelFetch( vkSampler2D( DepthTex, samplerDepth ), pixel, 0 ).x;
#endif
    bool isSky = rawDepth <= 0.000001 || rawDepth >= 0.999999;
    if (false == isSky)
    {
        float surfaceDistance = length(getWorldPos(inPs.uv0, rawDepth));
        float cloudDistance = texelFetch( vkSampler2D( DistanceTex, samplerDistance ), pixel / 2, 0 ).x;
        if (surfaceDistance < cloudDistance * 0.98)
        {
            fragColour = vec4(sceneColor, 1.0);
            return;
        }
    }

    vec4 clouds = textureLod( vkSampler2D( CloudsTex, samplerClouds ), inPs.uv0, 0.0 );
    fragColour = vec4(sceneColor * clouds.a + clouds.rgb, 1.0);
}
