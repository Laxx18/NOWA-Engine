#version ogre_glsl_ver_330

//-------------------------------
// Fog multi scatter (CompositorEffectFogComponent), pass 2 + 3: separable 9 tap gaussian blur (sigma = 2 taps).
// See FogScatterBlur_ps.hlsl for the description.
//-------------------------------

vulkan_layout( ogre_t0 ) uniform texture2D RT;
vulkan( layout( ogre_s0 ) uniform sampler samplerBilinear );

vulkan( layout( ogre_P0 ) uniform Params { )
    uniform vec2  blurDirection;
    uniform float blurStep;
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
    vec2 size = vec2(textureSize( vkSampler2D( RT, samplerBilinear ), 0 ));
    vec2 stepUv = blurDirection * vec2(blurStep * size.y / size.x, blurStep);

    // Gaussian weights for the offsets 0..4 (sigma 2), normalised.
    float weights[5] = float[5](0.2042, 0.1802, 0.1238, 0.0663, 0.0276);

    vec3 color = texture( vkSampler2D( RT, samplerBilinear ), inPs.uv0 ).rgb * weights[0];
    for (int i = 1; i < 5; ++i)
    {
        vec2 offset = stepUv * float(i);
        color += texture( vkSampler2D( RT, samplerBilinear ), inPs.uv0 + offset ).rgb * weights[i];
        color += texture( vkSampler2D( RT, samplerBilinear ), inPs.uv0 - offset ).rgb * weights[i];
    }
    fragColour = vec4(color, 1.0);
}
