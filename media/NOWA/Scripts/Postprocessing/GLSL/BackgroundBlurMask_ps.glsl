#version ogre_glsl_ver_330

//-------------------------------
// Background blur (BackgroundBlurComponent), pass 1: mask + downsample to half resolution.
// See BackgroundBlurMask_ps.hlsl for the description.
// MSAA=1 (material Postprocess/BackgroundBlurMaskMsaa): the depth buffer is a multisampled texture, sample 0 is read.
//-------------------------------

vulkan_layout( ogre_t0 ) uniform texture2D RT;
#if MSAA
uniform sampler2DMS DepthTex;
#else
vulkan_layout( ogre_t1 ) uniform texture2D DepthTex;
#endif

vulkan( layout( ogre_s0 ) uniform sampler samplerPoint );

vulkan_layout( location = 0 )
out vec4 fragColour;

vulkan_layout( location = 0 )
in block
{
    vec2 uv0;
} inPs;

void main()
{
    ivec2 rtSize = textureSize( vkSampler2D( RT, samplerPoint ), 0 );
    ivec2 maxPixel = rtSize - ivec2(1, 1);
    // From the uv, not from gl_FragCoord: independent of the real size of the target
    ivec2 basePixel = max(ivec2(floor(inPs.uv0 * vec2(rtSize) - 0.5)), ivec2(0, 0));

    vec4 result = vec4(0.0);
    for (int i = 0; i < 4; ++i)
    {
        ivec2 pixel = min(basePixel + ivec2(i & 1, i >> 1), maxPixel);
#if MSAA
        float rawDepth = texelFetch( DepthTex, pixel, 0 ).x;
#else
        float rawDepth = texelFetch( vkSampler2D( DepthTex, samplerPoint ), pixel, 0 ).x;
#endif
        float isBackground = (rawDepth <= 0.000001 || rawDepth >= 0.999999) ? 1.0 : 0.0;
        vec3 color = texelFetch( vkSampler2D( RT, samplerPoint ), pixel, 0 ).rgb;
        result += vec4(color * isBackground, isBackground);
    }
    fragColour = result * 0.25;
}
