Texture2D rt0				: register(t0);
Texture2D<float> DepthTex	: register(t1);
SamplerState samplerState	: register(s0);

struct PS_INPUT
{
	float2 uv0 : TEXCOORD0;
};

#define NUM_SAMPLES 7

// Reverse depth: raw depth ~ near / distance. 1 = nearer than sharpDistance (not blurred), 0 = far (blurred), sky (depth 0) = 0.
float sharpMask( float2 uv, float2 depthSize, float sharpDistance, float nearClipDistance )
{
	if( sharpDistance <= 0.0f || nearClipDistance <= 0.0f )
		return 0.0f;
	int2 pixel = int2( clamp( uv, 0.0f, 0.999999f ) * depthSize );
	float rawDepth = DepthTex.Load( int3( pixel, 0 ) ).x;
	float ratio = rawDepth * sharpDistance / nearClipDistance; // ~ sharpDistance / distance
	return smoothstep( 0.7f, 1.3f, ratio );
}

float4 main
(
	PS_INPUT inPs,

	uniform float4	centerUVPos, //z = min, w = 1 / (max - min)
	uniform float	exponent,
	uniform float	sharpDistance,
	uniform float	nearClipDistance

) : SV_Target
{
	const float c_multipliers[NUM_SAMPLES] =
	{
		1.00f,
		0.99f,
		0.98f,
		0.97f,
		0.96f,
		0.94f,
		0.93f
	};

	float2 depthSize;
	DepthTex.GetDimensions( depthSize.x, depthSize.y );

	float atten = ( distance( inPs.uv0, centerUVPos.xy ) - centerUVPos.z ) * centerUVPos.w;
	atten = 1.0f - saturate( atten );
	atten = pow( atten, exponent );

	float4 originalColour = rt0.Sample( samplerState, (inPs.uv0 - centerUVPos.xy) *
														c_multipliers[0] + centerUVPos.xy );

	// Near pixel (spaceship): stays sharp
	float pixelSharp = sharpMask( inPs.uv0, depthSize, sharpDistance, nearClipDistance );
	if( pixelSharp >= 0.999f )
		return originalColour;

	// Samples that land on near pixels are left out, so the ship is not smeared into the world outside
	float4 sumColours = float4( 0.0, 0.0, 0.0, 0.0 );
	float sumWeights = 0.0f;
	for( int i=1; i<NUM_SAMPLES; ++i )
	{
		float2 sampleUv = (inPs.uv0 - centerUVPos.xy) * c_multipliers[i] + centerUVPos.xy;
		float weight = 1.0f - sharpMask( sampleUv, depthSize, sharpDistance, nearClipDistance );
		sumColours += rt0.Sample( samplerState, sampleUv ) * weight;
		sumWeights += weight;
	}

	//'originalColour' has always the same strength. 'sumColours' gets weaker over distance (past min distance).
	//The denominator is altered according to the distance, so that the average is always consistent.
	float4 blurred = ( originalColour + sumColours * atten ) / (1 + sumWeights * atten );
	return lerp( blurred, originalColour, pixelSharp );
}
