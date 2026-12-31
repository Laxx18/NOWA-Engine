#version ogre_glsl_ver_330

//-------------------------------
// Background blur (BackgroundBlurComponent), last pass: composite at full resolution.
// See BackgroundBlurComposite_ps.hlsl for the description.
// MSAA=1 (material Postprocess/BackgroundBlurCompositeMsaa): the depth buffer is a multisampled texture, sample 0 is read.
//-------------------------------

vulkan_layout( ogre_t0 ) uniform texture2D RT;
vulkan_layout( ogre_t1 ) uniform texture2D BlurTex;
#if MSAA
uniform sampler2DMS DepthTex;
#else
vulkan_layout( ogre_t2 ) uniform texture2D DepthTex;
#endif

vulkan( layout( ogre_s0 ) uniform sampler samplerPoint );
vulkan( layout( ogre_s1 ) uniform sampler samplerBilinear );

vulkan( layout( ogre_P0 ) uniform Params { )
    uniform float strength;
vulkan( }; )

vulkan_layout( location = 0 )
out vec4 fragColour;

vulkan_layout( location = 0 )
in block
{
    vec2 uv0;
} inPs;

void main()
{
    // From the uv and the size of the scene texture, not from gl_FragCoord: independent of the target size
    ivec2 rtSize = textureSize( vkSampler2D( RT, samplerPoint ), 0 );
    ivec2 pixel = min(ivec2(inPs.uv0 * vec2(rtSize)), rtSize - ivec2(1, 1));
    vec4 sceneColor = texelFetch( vkSampler2D( RT, samplerPoint ), pixel, 0 );
#if MSAA
    float rawDepth = texelFetch( DepthTex, pixel, 0 ).x;
#else
    float rawDepth = texelFetch( vkSampler2D( DepthTex, samplerPoint ), pixel, 0 ).x;
#endif
    if (rawDepth > 0.000001 && rawDepth < 0.999999)
    {
        fragColour = sceneColor;
        return;
    }

    vec4 blurred = texture( vkSampler2D( BlurTex, samplerBilinear ), inPs.uv0 );
    vec3 background = blurred.rgb / max(blurred.a, 0.0001);
    // Fade out where only very few background pixels were around (thin gaps between platforms).
    float coverage = clamp(blurred.a * 4.0, 0.0, 1.0);
    fragColour = vec4(mix(sceneColor.rgb, background, strength * coverage), sceneColor.a);
}
