#version ogre_glsl_ver_330

//-------------------------------
// Fog multi scatter (CompositorEffectFogComponent), pass 1: downsample of the scene colour to quarter resolution.
// See FogScatterDown_ps.hlsl for the description.
//-------------------------------

vulkan_layout( ogre_t0 ) uniform texture2D RT;   // scene colour, full resolution
vulkan( layout( ogre_s0 ) uniform sampler samplerBilinear );

vulkan_layout( location = 0 )
out vec4 fragColour;

vulkan_layout( location = 0 )
in block
{
    vec2 uv0;
} inPs;

float karisWeight(vec3 c)
{
    return 1.0 / (1.0 + dot(c, vec3(0.2126, 0.7152, 0.0722)));
}

void main()
{
    vec2 texel = 1.0 / vec2(textureSize( vkSampler2D( RT, samplerBilinear ), 0 ));

    vec3 c0 = texture( vkSampler2D( RT, samplerBilinear ), inPs.uv0 + texel * vec2(-1.0, -1.0) ).rgb;
    vec3 c1 = texture( vkSampler2D( RT, samplerBilinear ), inPs.uv0 + texel * vec2( 1.0, -1.0) ).rgb;
    vec3 c2 = texture( vkSampler2D( RT, samplerBilinear ), inPs.uv0 + texel * vec2(-1.0,  1.0) ).rgb;
    vec3 c3 = texture( vkSampler2D( RT, samplerBilinear ), inPs.uv0 + texel * vec2( 1.0,  1.0) ).rgb;

    float w0 = karisWeight(c0);
    float w1 = karisWeight(c1);
    float w2 = karisWeight(c2);
    float w3 = karisWeight(c3);

    vec3 color = (c0 * w0 + c1 * w1 + c2 * w2 + c3 * w3) / (w0 + w1 + w2 + w3);
    fragColour = vec4(color, 1.0);
}
