struct PS_INPUT
{
	float3 cameraDir	: TEXCOORD0;
};

TextureCube<float3> skyCubemap	: register(t0);
SamplerState samplerState		: register(s0);

// Scales the LDR cubemap into the HDR luminance range of the scene.
// Driven by HdrEffectComponent per preset: ~60 for bright sunny day,
// far below 1 for night presets. Default 1.0 = LDR behaviour unchanged.
float hdrSkyPower;

// Inverse orientation of the universe frame (quaternion x, y, z, w), set by UniversumComponent
// while the universe is rotated around the ship in free flight. All zero (never set) = no rotation,
// so every other user of this material keeps the old behaviour.
float4 skyRotation;

float3 rotateSkyDir( float3 v, float4 q )
{
	return v + 2.0f * cross( q.xyz, cross( q.xyz, v ) + q.w * v );
}

float3 main
(
	PS_INPUT inPs
) : SV_Target0
{
	const float3 dir = rotateSkyDir( inPs.cameraDir, skyRotation );
	//Cubemaps are left-handed
	return skyCubemap.Sample( samplerState, float3( dir.xy, -dir.z ) ).xyz * hdrSkyPower;
}