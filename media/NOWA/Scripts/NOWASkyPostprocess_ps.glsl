#version ogre_glsl_ver_330

vulkan_layout( ogre_t0 ) uniform textureCube skyCubemap;
vulkan( layout( ogre_s0 ) uniform sampler cubeSampler );

vulkan( layout( ogre_P0 ) uniform Params { )
	// Scales the LDR cubemap into the HDR luminance range of the scene.
	uniform float hdrSkyPower;
	// Inverse orientation of the universe frame (quaternion x, y, z, w), set by UniversumComponent
	// while the universe is rotated around the ship in free flight. All zero (never set) = no rotation.
	uniform vec4 skyRotation;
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

void main()
{
	vec3 dir = rotateSkyDir( inPs.cameraDir, skyRotation );
	//Cubemaps are left-handed
	fragColour = texture( vkSamplerCube( skyCubemap, cubeSampler ),
						  vec3( dir.xy, -dir.z ) );
	fragColour.xyz *= hdrSkyPower;
}