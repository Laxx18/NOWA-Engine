#version ogre_glsl_ver_330

vulkan_layout( ogre_t0 ) uniform texture2D sceneTexture;
vulkan_layout( ogre_t1 ) uniform texture2D customVolumeTexture;

vulkan( layout( ogre_s0 ) uniform sampler samplerState0 );

vulkan_layout( location = 0 )
in block
{
	vec2 uv0;
} inPs;

vulkan( layout( ogre_P0 ) uniform Params { )
	uniform vec3 volumeColour;
	uniform float tintStrength;
	uniform float distortion;
	uniform float waveFrequency;
	uniform float waveSpeed;
	uniform float rimGlow;
	uniform float rimWidth;
	uniform float rimWobble;
	uniform float pulseScale;
	uniform float time;
vulkan( }; )

vulkan_layout( location = 0 )
out vec4 fragColour;

// rt_customVolume: R = 0 outside any volume, otherwise 0.2 + 0.8 * pulse. G = intensity. B = ripple.
float insideVolume( vec2 uv )
{
	// textureLod: used after a branch, no derivatives needed
	return step( 0.1, textureLod( vkSampler2D( customVolumeTexture, samplerState0 ), uv, 0.0 ).r );
}

void main()
{
	// Computed before the branch, derivatives are only defined in uniform control flow
	float pixelAspect = abs( dFdx( inPs.uv0.x ) ) / max( abs( dFdy( inPs.uv0.y ) ), 1e-6 );

	// Two crossing wave trains, so the distortion does not look like straight stripes
	float t = time * waveSpeed;
	vec2 waves = vec2( sin( inPs.uv0.y * waveFrequency + t ) + 0.5 * sin( ( inPs.uv0.x + inPs.uv0.y ) * waveFrequency * 0.7 - t * 1.3 ),
					   cos( inPs.uv0.x * waveFrequency * 1.1 - t ) + 0.5 * cos( ( inPs.uv0.x - inPs.uv0.y ) * waveFrequency * 0.6 + t * 0.8 ) );

	// Rim wobble: the mask is looked up at a position shifted by the waves, so the border of the volume itself swings. How far is decided
	// by the ripple (B) of the volume. It is read at the pixel and at the fully shifted position, so pixels just outside can join the volume too.
	float rippleHere = textureLod( vkSampler2D( customVolumeTexture, samplerState0 ), inPs.uv0, 0.0 ).b;
	float ripplePeek = textureLod( vkSampler2D( customVolumeTexture, samplerState0 ), inPs.uv0 + waves * rimWobble, 0.0 ).b;
	vec2 maskUv = inPs.uv0 + waves * rimWobble * max( rippleHere, ripplePeek );

	vec4 volume = textureLod( vkSampler2D( customVolumeTexture, samplerState0 ), maskUv, 0.0 );

	// Outside every custom volume: the scene as it is
	if( volume.r < 0.1 )
	{
		fragColour = vec4( textureLod( vkSampler2D( sceneTexture, samplerState0 ), inPs.uv0, 0.0 ).rgb, 1.0 );
		return;
	}

	float pulse = clamp( ( volume.r - 0.2 ) / 0.8, 0.0, 1.0 );
	float intensity = volume.g;
	float ripple = volume.b;
	// A full pulse makes everything (1 + pulseScale) times as strong
	float amplify = 1.0 + pulse * pulseScale;

	vec2 offset = waves * distortion * amplify * intensity;

	vec3 scene = textureLod( vkSampler2D( sceneTexture, samplerState0 ), inPs.uv0 + offset, 0.0 ).rgb;

	// Rim: the share of neighbours outside the volume. The x radius is corrected by the aspect ratio of a pixel, so the rim
	// has the same width horizontally and vertically.
	vec2 radius = vec2( rimWidth * pixelAspect, rimWidth ) * amplify;
	float outside = 0.0;
	outside += 1.0 - insideVolume( maskUv + vec2(  1.0,  0.0 ) * radius );
	outside += 1.0 - insideVolume( maskUv + vec2( -1.0,  0.0 ) * radius );
	outside += 1.0 - insideVolume( maskUv + vec2(  0.0,  1.0 ) * radius );
	outside += 1.0 - insideVolume( maskUv + vec2(  0.0, -1.0 ) * radius );
	outside += 1.0 - insideVolume( maskUv + vec2(  0.7071,  0.7071 ) * radius );
	outside += 1.0 - insideVolume( maskUv + vec2( -0.7071,  0.7071 ) * radius );
	outside += 1.0 - insideVolume( maskUv + vec2(  0.7071, -0.7071 ) * radius );
	outside += 1.0 - insideVolume( maskUv + vec2( -0.7071, -0.7071 ) * radius );
	float rim = outside / 8.0;

	// Tint: multiply towards the colour, so bright things stay bright
	vec3 tinted = mix( scene, scene * volumeColour * 1.5 + volumeColour * 0.05, tintStrength );
	vec3 colour = mix( scene, tinted, intensity );

	// Glow: the rim (brighter with the ripple), plus a soft flash of the whole volume on a pulse
	vec3 glow = volumeColour * ( rim * rimGlow * amplify * ( 1.0 + ripple ) + pulse * pulseScale * 0.15 * tintStrength ) * intensity;

	fragColour = vec4( colour + glow, 1.0 );
}
