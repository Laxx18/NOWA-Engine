#version ogre_glsl_ver_330

vulkan_layout( ogre_t0 ) uniform texture2D RT;
vulkan_layout( ogre_t1 ) uniform texture2D LutTex;

vulkan( layout( ogre_s0 ) uniform sampler samplerState );
vulkan( layout( ogre_s1 ) uniform sampler lutSamplerState );

vulkan( layout( ogre_P0 ) uniform Params { )
	uniform float exposure;
	uniform vec3 colorBalance;
	uniform float contrast;
	uniform float saturation;
	uniform vec3 shadowTint;
	uniform vec3 highlightTint;
	uniform float lutStrength;
	uniform float lutSize;
	uniform float vignetteStrength;
	uniform float vignetteSoftness;
vulkan( }; )

vulkan_layout( location = 0 )
out vec4 fragColour;

vulkan_layout( location = 0 )
in block
{
	vec2 uv0;
} inPs;

// Look up table strip: size * size x size pixels. Blue picks the tile (left to right), red goes right inside a tile, green goes down.
// Two bilinear samples (the neighbouring blue tiles) mixed by the blue fraction. textureLod: the coordinates come from the colour,
// so there are no useful derivatives for a mipmap level.
vec3 sampleLut( vec3 x )
{
	x = clamp( x, 0.0, 1.0 );
	float blue = x.b * (lutSize - 1.0);
	float blue0 = floor( blue );
	float blue1 = min( blue0 + 1.0, lutSize - 1.0 );
	float blueFraction = blue - blue0;

	float u = (x.r * (lutSize - 1.0) + 0.5) / (lutSize * lutSize);
	float v = (x.g * (lutSize - 1.0) + 0.5) / lutSize;

	vec3 colour0 = textureLod( vkSampler2D( LutTex, lutSamplerState ), vec2( u + blue0 / lutSize, v ), 0.0 ).rgb;
	vec3 colour1 = textureLod( vkSampler2D( LutTex, lutSamplerState ), vec2( u + blue1 / lutSize, v ), 0.0 ).rgb;
	return mix( colour0, colour1, blueFraction );
}

void main()
{
	vec4 source = texture( vkSampler2D( RT, samplerState ), inPs.uv0 );

	// Exposure and white balance
	vec3 colour = max( source.rgb, vec3( 0.0 ) ) * exposure * colorBalance;

	// Contrast around mid grey (0.18), in log space so that it also works for HDR colours above 1
	colour = 0.18 * pow( max( colour, vec3( 0.00001 ) ) / 0.18, vec3( contrast ) );

	// Saturation
	float luminance = dot( colour, vec3( 0.2126, 0.7152, 0.0722 ) );
	colour = max( vec3( luminance ) + (colour - vec3( luminance )) * saturation, vec3( 0.0 ) );

	// Split toning: 0 in the dark, 0.5 at mid grey, towards 1 in the light
	float lightWeight = luminance / (luminance + 0.18);
	colour *= mix( shadowTint, highlightTint, lightWeight );

	// Look up table on the compressed colour c / (1 + c), expanded again afterwards (a neutral LUT changes nothing)
	if( lutStrength > 0.0 )
	{
		vec3 compressed = colour / (vec3( 1.0 ) + colour);
		compressed = mix( compressed, sampleLut( compressed ), lutStrength );
		compressed = min( compressed, vec3( 0.9995 ) );
		colour = compressed / (vec3( 1.0 ) - compressed);
	}

	// Vignette: distance 0 in the centre, 1 in the corners
	float distanceToCentre = length( (inPs.uv0 - vec2( 0.5 )) * 1.41421356 );
	colour *= 1.0 - vignetteStrength * smoothstep( 1.0 - vignetteSoftness, 1.0, distanceToCentre );

	fragColour = vec4( colour, source.a );
}
