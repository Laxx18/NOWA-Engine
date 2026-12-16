#include <metal_stdlib>
using namespace metal;

struct PS_INPUT
{
	float2 uv0;
};

struct Params
{
	float4	centerUVPos; //z = min, w = 1 / (max - min)
	float	exponent;
	float	sharpDistance;
	float	nearClipDistance;
};

#define NUM_SAMPLES 7

constexpr constant float c_multipliers[NUM_SAMPLES] =
{
	1.00f,
	0.99f,
	0.98f,
	0.97f,
	0.96f,
	0.94f,
	0.93f
};

// Reverse depth: raw depth ~ near / distance. 1 = nearer than sharpDistance (not blurred), 0 = far (blurred), sky (depth 0) = 0.
static float sharpMask( float2 uv, float2 depthSize, texture2d<float> DepthTex, constant Params &params )
{
	if( params.sharpDistance <= 0.0f || params.nearClipDistance <= 0.0f )
		return 0.0f;
	uint2 pixel = uint2( clamp( uv, 0.0f, 0.999999f ) * depthSize );
	float rawDepth = DepthTex.read( pixel, 0 ).x;
	float ratio = rawDepth * params.sharpDistance / params.nearClipDistance; // ~ sharpDistance / distance
	return smoothstep( 0.7f, 1.3f, ratio );
}

fragment float4 main_metal
(
	PS_INPUT inPs [[stage_in]],
	texture2d<float>	rt0				[[texture(0)]],
	texture2d<float>	DepthTex		[[texture(1)]],
	sampler				samplerState	[[sampler(0)]],

	constant Params &params [[buffer(PARAMETER_SLOT)]]
)
{
	float2 depthSize = float2( DepthTex.get_width(), DepthTex.get_height() );

	float atten = ( distance( inPs.uv0, params.centerUVPos.xy ) -
					params.centerUVPos.z ) * params.centerUVPos.w;
	atten = 1.0f - saturate( atten );
	atten = pow( atten, params.exponent );

	float4 originalColour = rt0.sample( samplerState, (inPs.uv0 - params.centerUVPos.xy) *
													  c_multipliers[0] + params.centerUVPos.xy );

	// Near pixel (spaceship): stays sharp
	float pixelSharp = sharpMask( inPs.uv0, depthSize, DepthTex, params );
	if( pixelSharp >= 0.999f )
		return originalColour;

	// Samples that land on near pixels are left out, so the ship is not smeared into the world outside
	float4 sumColours = float4( 0.0, 0.0, 0.0, 0.0 );
	float sumWeights = 0.0f;
	for( int i=1; i<NUM_SAMPLES; ++i )
	{
		float2 sampleUv = (inPs.uv0 - params.centerUVPos.xy) * c_multipliers[i] + params.centerUVPos.xy;
		float weight = 1.0f - sharpMask( sampleUv, depthSize, DepthTex, params );
		sumColours += rt0.sample( samplerState, sampleUv ) * weight;
		sumWeights += weight;
	}

	//'originalColour' has always the same strength. 'sumColours' gets weaker over distance (past min distance).
	//The denominator is altered according to the distance, so that the average is always consistent.
	float4 blurred = ( originalColour + sumColours * atten ) / (1 + sumWeights * atten);
	return mix( blurred, originalColour, pixelSharp );
}
