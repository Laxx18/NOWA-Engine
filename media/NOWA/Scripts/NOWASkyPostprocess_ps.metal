#include <metal_stdlib>
using namespace metal;

struct PS_INPUT
{
	float3 cameraDir;
};

struct Params
{
	// Scales the LDR cubemap into the HDR luminance range of the scene.
	float hdrSkyPower;
	// Inverse orientation of the universe frame (quaternion x, y, z, w), set by UniversumComponent
	// while the universe is rotated around the ship in free flight. All zero (never set) = no rotation.
	float4 skyRotation;
};

inline float3 rotateSkyDir( float3 v, float4 q )
{
	return v + 2.0f * cross( q.xyz, cross( q.xyz, v ) + q.w * v );
}

fragment float4 main_metal
(
	PS_INPUT inPs [[stage_in]],
	texturecube<float> skyCubemap [[texture(0)]],
	sampler samplerState [[sampler(0)]],
	constant Params &p [[buffer(PARAMETER_SLOT)]]
)
{
	const float3 dir = rotateSkyDir( inPs.cameraDir, p.skyRotation );
	//Cubemaps are left-handed
	return float4( skyCubemap.sample( samplerState, float3( dir.xy, -dir.z ) ).xyz * p.hdrSkyPower, 1.0f );
}