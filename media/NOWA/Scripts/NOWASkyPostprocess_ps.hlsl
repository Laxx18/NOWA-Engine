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

// Planet atmosphere, set by UniversumComponent for the nearest planet with atmosphere.
// All zero (never set) = no atmosphere, so other users of this material are unchanged.
// atmoCentre: xyz = planet centre relative to the camera (world units), w > 0 = enabled
// atmoRadii: x = planet radius, y = atmosphere radius, z = scale height, w = intensity
// atmoSunDir: xyz = direction towards the sun (normalised), w = density
// atmoColor: xyz = rayleigh colour (sky tint), w > 0 = draw sun disk (camera inside atmosphere)
// atmoSunset: xyz = mie tint when the sun is low
float4 atmoCentre;
float4 atmoRadii;
float4 atmoSunDir;
float4 atmoColor;
float4 atmoSunset;

// Further planets (the next nearest after atmoCentre), only their glow is drawn: same meaning as above, w of atmoCentreN > 0 = enabled.
// No sun disk and no star dimming by daylight for these.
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

float3 planetAtmosphere( float3 d, float4 centre, float4 radii, float4 sunDirDensity, float4 colour, float4 sunset, out float3 transmittance )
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
		const float t = t0 + ( (float)i + 0.5f ) * ds;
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
	const float3 mieTint = lerp( float3( 1.0f, 1.0f, 1.0f ), sunset.xyz, lowSun );

	transmittance = exp( -betaE * od );
	return radii.w * sum * ( betaR * phaseR + betaM * phaseM * mieTint );
}

float3 main
(
	PS_INPUT inPs
) : SV_Target0
{
	const float3 dir = rotateSkyDir( inPs.cameraDir, skyRotation );
	//Cubemaps are left-handed
	float3 stars = skyCubemap.Sample( samplerState, float3( dir.xy, -dir.z ) ).xyz * hdrSkyPower;

	// Atmosphere is computed in world space (unrotated), the planet centre is world relative
	const float3 atmoDir = normalize( inPs.cameraDir );
	float3 transmittance;
	float3 inscatter = planetAtmosphere( atmoDir, atmoCentre, atmoRadii, atmoSunDir, atmoColor, atmoSunset, transmittance );
	if( atmoCentre.w > 0.0f )
	{
		// Daylight sky hides the stars
		const float skyLum = dot( inscatter, float3( 0.2126f, 0.7152f, 0.0722f ) );
		stars *= transmittance * saturate( 1.0f - skyLum * 4.0f );
		if( atmoColor.w > 0.0f )
		{
			const float mu = dot( atmoDir, atmoSunDir.xyz );
			const float disk = smoothstep( 0.99994517f, 0.99996916f, mu );
			stars += disk * 30.0f * transmittance;
		}
	}

	// Glow of the next nearest planets: the stars behind them are dimmed by their air
	float3 extraTransmittance;
	inscatter += planetAtmosphere( atmoDir, atmoCentre1, atmoRadii1, atmoSunDir1, atmoColor1, atmoSunset1, extraTransmittance );
	stars *= extraTransmittance;
	inscatter += planetAtmosphere( atmoDir, atmoCentre2, atmoRadii2, atmoSunDir2, atmoColor2, atmoSunset2, extraTransmittance );
	stars *= extraTransmittance;
	inscatter += planetAtmosphere( atmoDir, atmoCentre3, atmoRadii3, atmoSunDir3, atmoColor3, atmoSunset3, extraTransmittance );
	stars *= extraTransmittance;

	return stars + inscatter;
}