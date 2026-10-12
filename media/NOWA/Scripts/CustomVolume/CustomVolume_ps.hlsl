struct PS_INPUT
{
	float2 uv0			: TEXCOORD0;
};

Texture2D<float4> sceneTexture			: register(t0);
Texture2D<float4> customVolumeTexture	: register(t1);

SamplerState samplerState0				: register(s0);

uniform float3 volumeColour;
uniform float tintStrength;
uniform float distortion;
uniform float waveFrequency;
uniform float waveSpeed;
uniform float rimGlow;
uniform float rimWidth;
uniform float pulseScale;
uniform float time;

// rt_customVolume: R = 0 outside any volume, otherwise 0.2 + 0.8 * pulse. G = intensity.
float insideVolume( float2 uv )
{
	// SampleLevel: used after a branch, no derivatives needed
	return step( 0.1, customVolumeTexture.SampleLevel( samplerState0, uv, 0 ).r );
}

float4 main
(
	PS_INPUT inPs
) : SV_Target
{
	// Computed before the branch, derivatives are only defined in uniform control flow
	float pixelAspect = abs( ddx( inPs.uv0.x ) ) / max( abs( ddy( inPs.uv0.y ) ), 1e-6 );

	float4 volume = customVolumeTexture.SampleLevel( samplerState0, inPs.uv0, 0 );

	// Outside every custom volume: the scene as it is
	if( volume.r < 0.1 )
	{
		return float4( sceneTexture.SampleLevel( samplerState0, inPs.uv0, 0 ).rgb, 1.0 );
	}

	float pulse = saturate( ( volume.r - 0.2 ) / 0.8 );
	float intensity = volume.g;
	// A full pulse makes everything (1 + pulseScale) times as strong
	float amplify = 1.0 + pulse * pulseScale;

	// Two crossing wave trains, so the distortion does not look like straight stripes
	float t = time * waveSpeed;
	float2 waves = float2( sin( inPs.uv0.y * waveFrequency + t ) + 0.5 * sin( ( inPs.uv0.x + inPs.uv0.y ) * waveFrequency * 0.7 - t * 1.3 ),
						   cos( inPs.uv0.x * waveFrequency * 1.1 - t ) + 0.5 * cos( ( inPs.uv0.x - inPs.uv0.y ) * waveFrequency * 0.6 + t * 0.8 ) );
	float2 offset = waves * distortion * amplify * intensity;

	float3 scene = sceneTexture.SampleLevel( samplerState0, inPs.uv0 + offset, 0 ).rgb;

	// Rim: the share of neighbours outside the volume. The x radius is corrected by the aspect ratio of a pixel, so the rim
	// has the same width horizontally and vertically.
	float2 radius = float2( rimWidth * pixelAspect, rimWidth ) * amplify;
	float outside = 0.0;
	outside += 1.0 - insideVolume( inPs.uv0 + float2(  1.0,  0.0 ) * radius );
	outside += 1.0 - insideVolume( inPs.uv0 + float2( -1.0,  0.0 ) * radius );
	outside += 1.0 - insideVolume( inPs.uv0 + float2(  0.0,  1.0 ) * radius );
	outside += 1.0 - insideVolume( inPs.uv0 + float2(  0.0, -1.0 ) * radius );
	outside += 1.0 - insideVolume( inPs.uv0 + float2(  0.7071,  0.7071 ) * radius );
	outside += 1.0 - insideVolume( inPs.uv0 + float2( -0.7071,  0.7071 ) * radius );
	outside += 1.0 - insideVolume( inPs.uv0 + float2(  0.7071, -0.7071 ) * radius );
	outside += 1.0 - insideVolume( inPs.uv0 + float2( -0.7071, -0.7071 ) * radius );
	float rim = outside / 8.0;

	// Tint: multiply towards the colour, so bright things stay bright
	float3 tinted = lerp( scene, scene * volumeColour * 1.5 + volumeColour * 0.05, tintStrength );
	float3 colour = lerp( scene, tinted, intensity );

	// Glow: the rim, plus a soft flash of the whole volume on a pulse
	float3 glow = volumeColour * ( rim * rimGlow * amplify + pulse * pulseScale * 0.15 * tintStrength ) * intensity;

	return float4( colour + glow, 1.0 );
}
