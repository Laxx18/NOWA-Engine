#version ogre_glsl_ver_330

vulkan_layout( ogre_t0 ) uniform textureCube skyCubemap;
vulkan( layout( ogre_s0 ) uniform sampler cubeSampler );

vulkan( layout( ogre_P0 ) uniform Params { )
	// Scales the LDR cubemap into the HDR luminance range of the scene.
	uniform float hdrSkyPower;
	// Inverse orientation of the universe frame (quaternion x, y, z, w), set by UniversumComponent
	// while the universe is rotated around the ship in free flight. All zero (never set) = no rotation.
	uniform vec4 skyRotation;
	// Planet atmosphere, set by UniversumComponent. All zero (never set) = no atmosphere.
	// atmoCentre: xyz = planet centre relative to camera, w > 0 = enabled
	// atmoRadii: x = planet radius, y = atmosphere radius, z = scale height, w = intensity
	// atmoSunDir: xyz = direction towards the sun, w = density
	// atmoColor: xyz = rayleigh colour, w > 0 = draw sun disk
	// atmoSunset: xyz = mie tint when the sun is low
	uniform vec4 atmoCentre;
	uniform vec4 atmoRadii;
	uniform vec4 atmoSunDir;
	uniform vec4 atmoColor;
	uniform vec4 atmoSunset;
	// Further planets (the next nearest after atmoCentre), only their glow: same meaning, w of atmoCentreN > 0 = enabled.
	uniform vec4 atmoCentre1;
	uniform vec4 atmoRadii1;
	uniform vec4 atmoSunDir1;
	uniform vec4 atmoColor1;
	uniform vec4 atmoSunset1;
	uniform vec4 atmoCentre2;
	uniform vec4 atmoRadii2;
	uniform vec4 atmoSunDir2;
	uniform vec4 atmoColor2;
	uniform vec4 atmoSunset2;
	uniform vec4 atmoCentre3;
	uniform vec4 atmoRadii3;
	uniform vec4 atmoSunDir3;
	uniform vec4 atmoColor3;
	uniform vec4 atmoSunset3;
vulkan( }; )

vulkan_layout( location = 0 )
in block
{
    vec3 cameraDir;
} inPs;

vulkan_layout( location = 0 ) out vec4 fragColour;

vec3 rotateSkyDir( vec3 v, vec4 q )
{
	return v + 2.0 * cross( q.xyz, cross( q.xyz, v ) + q.w * v );
}

vec3 planetAtmosphere( vec3 d, vec4 centre, vec4 radii, vec4 sunDirDensity, vec4 colour, vec4 sunset, out vec3 transmittance )
{
	transmittance = vec3( 1.0, 1.0, 1.0 );
	if( centre.w <= 0.0 )
		return vec3( 0.0, 0.0, 0.0 );

	vec3 c = centre.xyz;
	float rp = radii.x;
	float ra = radii.y;
	float h = max( radii.z, 1.0 );
	float density = sunDirDensity.w;
	vec3 sunDir = sunDirDensity.xyz;

	float b = dot( d, c );
	float cc = dot( c, c );
	float disc = b * b - ( cc - ra * ra );
	if( disc <= 0.0 )
		return vec3( 0.0, 0.0, 0.0 );

	float sq = sqrt( disc );
	float t0 = max( b - sq, 0.0 );
	float t1 = b + sq;
	if( t1 <= 0.0 )
		return vec3( 0.0, 0.0, 0.0 );

	float discP = b * b - ( cc - rp * rp );
	if( discP > 0.0 )
	{
		float tp = b - sqrt( discP );
		if( tp > 0.0 )
			t1 = min( t1, tp );
	}

	vec3 betaR = colour.xyz * ( 0.8 * density / h );
	float betaM = 0.04 * density / h;
	vec3 betaE = betaR + vec3( betaM );

	float ds = ( t1 - t0 ) / 8.0;
	float od = 0.0;
	vec3 sum = vec3( 0.0, 0.0, 0.0 );
	for( int i = 0; i < 8; ++i )
	{
		float t = t0 + ( float( i ) + 0.5 ) * ds;
		vec3 pos = d * t - c;
		float r = max( length( pos ), 0.001 );
		float dens = exp( -max( r - rp, 0.0 ) / h );
		od += dens * ds * 0.5;
		float cosS = dot( pos / r, sunDir );
		float odSun = h * dens / max( cosS + 0.15, 0.03 );
		float shadow = smoothstep( 0.0, 1.0, clamp( ( cosS + 0.12 ) / 0.14, 0.0, 1.0 ) );
		sum += dens * ds * shadow * exp( -betaE * ( od + odSun ) );
		od += dens * ds * 0.5;
	}

	float mu = dot( d, sunDir );
	float phaseR = 0.0596831 * ( 1.0 + mu * mu );
	float g = 0.8;
	float phaseM = 0.0795775 * ( 1.0 - g * g ) / pow( max( 1.0 + g * g - 2.0 * g * mu, 0.0001 ), 1.5 );
	float lowSun = 1.0 - clamp( dot( normalize( -c ), sunDir ) / 0.35, 0.0, 1.0 );
	vec3 mieTint = mix( vec3( 1.0, 1.0, 1.0 ), sunset.xyz, lowSun );

	transmittance = exp( -betaE * od );
	return radii.w * sum * ( betaR * phaseR + vec3( betaM * phaseM ) * mieTint );
}

void main()
{
	vec3 dir = rotateSkyDir( inPs.cameraDir, skyRotation );
	//Cubemaps are left-handed
	fragColour = texture( vkSamplerCube( skyCubemap, cubeSampler ),
						  vec3( dir.xy, -dir.z ) );
	fragColour.xyz *= hdrSkyPower;

	// Atmosphere is computed in world space (unrotated), the planet centre is world relative
	vec3 atmoDir = normalize( inPs.cameraDir );
	vec3 transmittance;
	vec3 inscatter = planetAtmosphere( atmoDir, atmoCentre, atmoRadii, atmoSunDir, atmoColor, atmoSunset, transmittance );
	if( atmoCentre.w > 0.0 )
	{
		// Daylight sky hides the stars
		float skyLum = dot( inscatter, vec3( 0.2126, 0.7152, 0.0722 ) );
		fragColour.xyz *= transmittance * clamp( 1.0 - skyLum * 4.0, 0.0, 1.0 );
		if( atmoColor.w > 0.0 )
		{
			float mu = dot( atmoDir, atmoSunDir.xyz );
			float disk = smoothstep( 0.99994517, 0.99996916, mu );
			fragColour.xyz += disk * 30.0 * transmittance;
		}
	}

	// Glow of the next nearest planets: the stars behind them are dimmed by their air
	vec3 extraTransmittance;
	inscatter += planetAtmosphere( atmoDir, atmoCentre1, atmoRadii1, atmoSunDir1, atmoColor1, atmoSunset1, extraTransmittance );
	fragColour.xyz *= extraTransmittance;
	inscatter += planetAtmosphere( atmoDir, atmoCentre2, atmoRadii2, atmoSunDir2, atmoColor2, atmoSunset2, extraTransmittance );
	fragColour.xyz *= extraTransmittance;
	inscatter += planetAtmosphere( atmoDir, atmoCentre3, atmoRadii3, atmoSunDir3, atmoColor3, atmoSunset3, extraTransmittance );
	fragColour.xyz *= extraTransmittance;

	fragColour.xyz += inscatter;
}