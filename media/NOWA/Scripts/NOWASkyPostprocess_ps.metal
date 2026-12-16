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
	// Planet atmosphere, set by UniversumComponent. All zero (never set) = no atmosphere.
	// atmoCentre: xyz = planet centre relative to camera, w > 0 = enabled
	// atmoRadii: x = planet radius, y = atmosphere radius, z = scale height, w = intensity
	// atmoSunDir: xyz = direction towards the sun, w = density
	// atmoColor: xyz = rayleigh colour, w > 0 = draw sun disk
	// atmoSunset: xyz = mie tint when the sun is low
	float4 atmoCentre;
	float4 atmoRadii;
	float4 atmoSunDir;
	float4 atmoColor;
	float4 atmoSunset;
	// Further planets (the next nearest after atmoCentre), only their glow: same meaning, w of atmoCentreN > 0 = enabled.
	float4 atmoCentre1;
	float4 atmoRadii1;
	float4 atmoSunDir1;
	float4 atmoColor1;
	float4 atmoSunset1;
	float4 atmoCentre2;
	float4 atmoRadii2;
	float4 atmoSunDir2;
	float4 atmoColor2;
	float4 atmoSunset2;
	float4 atmoCentre3;
	float4 atmoRadii3;
	float4 atmoSunDir3;
	float4 atmoColor3;
	float4 atmoSunset3;
};

inline float3 rotateSkyDir( float3 v, float4 q )
{
	return v + 2.0f * cross( q.xyz, cross( q.xyz, v ) + q.w * v );
}

inline float3 planetAtmosphere( float3 d, float4 centre, float4 radii, float4 sunDirDensity, float4 colour, float4 sunset, thread float3 &transmittance )
{
	transmittance = float3( 1.0f, 1.0f, 1.0f );
	if( centre.w <= 0.0f )
		return float3( 0.0f, 0.0f, 0.0f );

	const float3 c = centre.xyz;
	const float rp = radii.x;
	const float ra = radii.y;
	const float h = max( radii.z, 1.0f );
	const float density = sunDirDensity.w;
	const float3 sunDir = sunDirDensity.xyz;

	const float b = dot( d, c );
	const float cc = dot( c, c );
	const float disc = b * b - ( cc - ra * ra );
	if( disc <= 0.0f )
		return float3( 0.0f, 0.0f, 0.0f );

	const float sq = sqrt( disc );
	const float t0 = max( b - sq, 0.0f );
	float t1 = b + sq;
	if( t1 <= 0.0f )
		return float3( 0.0f, 0.0f, 0.0f );

	const float discP = b * b - ( cc - rp * rp );
	if( discP > 0.0f )
	{
		const float tp = b - sqrt( discP );
		if( tp > 0.0f )
			t1 = min( t1, tp );
	}

	const float3 betaR = colour.xyz * ( 0.8f * density / h );
	const float betaM = 0.04f * density / h;
	const float3 betaE = betaR + betaM;

	const float ds = ( t1 - t0 ) / 8.0f;
	float od = 0.0f;
	float3 sum = float3( 0.0f, 0.0f, 0.0f );
	for( int i = 0; i < 8; ++i )
	{
		const float t = t0 + ( float( i ) + 0.5f ) * ds;
		const float3 pos = d * t - c;
		const float r = max( length( pos ), 0.001f );
		const float dens = exp( -max( r - rp, 0.0f ) / h );
		od += dens * ds * 0.5f;
		const float cosS = dot( pos / r, sunDir );
		const float odSun = h * dens / max( cosS + 0.15f, 0.03f );
		const float shadow = smoothstep( 0.0f, 1.0f, saturate( ( cosS + 0.12f ) / 0.14f ) );
		sum += dens * ds * shadow * exp( -betaE * ( od + odSun ) );
		od += dens * ds * 0.5f;
	}

	const float mu = dot( d, sunDir );
	const float phaseR = 0.0596831f * ( 1.0f + mu * mu );
	const float g = 0.8f;
	const float phaseM = 0.0795775f * ( 1.0f - g * g ) / pow( max( 1.0f + g * g - 2.0f * g * mu, 0.0001f ), 1.5f );
	const float lowSun = 1.0f - saturate( dot( normalize( -c ), sunDir ) / 0.35f );
	const float3 mieTint = mix( float3( 1.0f, 1.0f, 1.0f ), sunset.xyz, lowSun );

	transmittance = exp( -betaE * od );
	return radii.w * sum * ( betaR * phaseR + betaM * phaseM * mieTint );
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
	float3 stars = skyCubemap.sample( samplerState, float3( dir.xy, -dir.z ) ).xyz * p.hdrSkyPower;

	// Atmosphere is computed in world space (unrotated), the planet centre is world relative
	const float3 atmoDir = normalize( inPs.cameraDir );
	float3 transmittance;
	float3 inscatter = planetAtmosphere( atmoDir, p.atmoCentre, p.atmoRadii, p.atmoSunDir, p.atmoColor, p.atmoSunset, transmittance );
	if( p.atmoCentre.w > 0.0f )
	{
		// Daylight sky hides the stars
		const float skyLum = dot( inscatter, float3( 0.2126f, 0.7152f, 0.0722f ) );
		stars *= transmittance * saturate( 1.0f - skyLum * 4.0f );
		if( p.atmoColor.w > 0.0f )
		{
			const float mu = dot( atmoDir, p.atmoSunDir.xyz );
			const float disk = smoothstep( 0.99994517f, 0.99996916f, mu );
			stars += disk * 30.0f * transmittance;
		}
	}

	// Glow of the next nearest planets: the stars behind them are dimmed by their air
	float3 extraTransmittance;
	inscatter += planetAtmosphere( atmoDir, p.atmoCentre1, p.atmoRadii1, p.atmoSunDir1, p.atmoColor1, p.atmoSunset1, extraTransmittance );
	stars *= extraTransmittance;
	inscatter += planetAtmosphere( atmoDir, p.atmoCentre2, p.atmoRadii2, p.atmoSunDir2, p.atmoColor2, p.atmoSunset2, extraTransmittance );
	stars *= extraTransmittance;
	inscatter += planetAtmosphere( atmoDir, p.atmoCentre3, p.atmoRadii3, p.atmoSunDir3, p.atmoColor3, p.atmoSunset3, extraTransmittance );
	stars *= extraTransmittance;

	return float4( stars + inscatter, 1.0f );
}