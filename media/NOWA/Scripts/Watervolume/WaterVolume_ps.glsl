#version ogre_glsl_ver_330

// ============================================================================
// WATER VOLUME POST-PROCESS (GL3+ and Vulkan)
//
// Applies the underwater look ONLY where a WaterVolumeComponent wrote into
// rt_waterVolume (render queue 17). Channel layout of rt_waterVolume:
//   R = 1 inside a water volume, 0 outside
//   G = view depth of the volume's front / farClipDistance
//   B = view depth of the volume's back  / farClipDistance
//   A = per volume intensity
// Thickness of the water between viewer and pixel:
//   min(sceneDepth, backDepth) - frontDepth
// so the effect is correct for a camera OUTSIDE the water (2.5D side view).
// Independent from Ocean/UnderwaterPost (camera-below-ocean, fullscreen).
// ============================================================================

vulkan_layout( ogre_t0 ) uniform texture2D sceneTexture;
vulkan_layout( ogre_t1 ) uniform texture2D waterVolumeTexture;
vulkan_layout( ogre_t2 ) uniform texture2D depthTexture;

vulkan( layout( ogre_s0 ) uniform sampler sceneSampler );
vulkan( layout( ogre_s1 ) uniform sampler waterVolumeSampler );
vulkan( layout( ogre_s2 ) uniform sampler depthSampler );

vulkan_layout( location = 0 )
in block
{
	vec2 uv0;
} inPs;

vulkan( layout( ogre_P0 ) uniform Params { )
	// Auto params
	uniform float timeSeconds;
	uniform float farClipDistance;
	uniform vec4 viewportSize;
	uniform vec3 cameraPosition;
	uniform float fov;
	// Set from C++ (WorkspaceBaseComponent), same as SSAO / underwater
	uniform vec2 projectionParams;
	// Shared look, set from C++ (WaterVolumeComponent)
	uniform vec3 waterTint;
	uniform vec3 deepWaterTint;
	uniform float fogDensity;
	uniform float deepThickness;
	uniform float absorption;
	uniform float distortion;
	uniform float causticStrength;
	uniform float surfaceLineStrength;
vulkan( }; )

vulkan_layout( location = 0 )
out vec4 fragColour;

// ============================================================================
// UTILITY FUNCTIONS
// ============================================================================

float hash(vec2 p)
{
	return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

float valueNoise(vec2 p)
{
	vec2 i = floor(p);
	vec2 f = fract(p);
	f = f * f * (3.0 - 2.0 * f);

	float a = hash(i);
	float b = hash(i + vec2(1.0, 0.0));
	float c = hash(i + vec2(0.0, 1.0));
	float d = hash(i + vec2(1.0, 1.0));

	return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

// Same depth linearization as SSAO / underwater: projectionParams.y was divided by farClipDistance on the C++ side
float getLinearDepth(float rawDepth)
{
	float denom = rawDepth - projectionParams.x;
	if (abs(denom) < 0.0001)
	{
		denom = 0.0001;
	}
	return (projectionParams.y / denom) * farClipDistance;
}

vec4 sampleWaterVolume(vec2 uv)
{
	return texture(vkSampler2D(waterVolumeTexture, waterVolumeSampler), uv);
}

// ============================================================================
// MAIN
// ============================================================================

void main()
{
	vec2 uv = inPs.uv0;

	vec3 sceneColour = texture(vkSampler2D(sceneTexture, sceneSampler), uv).rgb;

	// Animated waterline: the mask is looked up with a small vertical wave offset, so the volume's top edge waves
	// instead of showing the straight edge of the box. (Assumes uv.y = 0 at the top of the screen.)
	float surfaceWave = sin(uv.x * 38.0 + timeSeconds * 2.1) * 0.6 + sin(uv.x * 83.0 - timeSeconds * 3.3) * 0.4;
	vec2 maskUv = vec2(uv.x, uv.y + surfaceWave * distortion * 0.6);

	vec4 volume = sampleWaterVolume(maskUv);

	// Outside every water volume: scene untouched. Coherent over large screen areas, so this early out is cheap.
	if (volume.r < 0.5)
	{
		fragColour = vec4(sceneColour, 1.0);
		return;
	}

	float intensity = volume.a;
	float frontDepth = volume.g * farClipDistance;
	float backDepth = volume.b * farClipDistance;

	float sceneDepth = getLinearDepth(texture(vkSampler2D(depthTexture, depthSampler), uv).x);

	// Water between viewer and pixel: from the front of the volume to whatever comes first, the geometry or the back
	float thickness = clamp(min(sceneDepth, backDepth) - frontDepth, 0.0, farClipDistance);

	// ------------------------------------------------------------------------
	// WAVE DISTORTION
	// ------------------------------------------------------------------------
	float wave1 = sin(uv.x * 15.0 + timeSeconds * 0.8) * cos(uv.y * 12.0 - timeSeconds * 0.6);
	float wave2 = cos(uv.x * 20.0 - timeSeconds * 0.7) * sin(uv.y * 18.0 + timeSeconds * 0.75);
	float wave3 = sin((uv.x + uv.y) * 25.0 + timeSeconds * 1.2);

	vec2 offset = vec2(wave1 * 0.5 + wave2 * 0.3 + wave3 * 0.2, wave2 * 0.5 + wave1 * 0.3 + wave3 * 0.2) * distortion * intensity;

	// Never pull colour from outside the water - that would smear the dry scene above the waterline into the water
	offset *= step(0.5, sampleWaterVolume(uv + offset).r);

	// Slight per channel refraction, like Distortion_ps
	vec3 colour;
	colour.r = texture(vkSampler2D(sceneTexture, sceneSampler), uv + offset * 0.80).r;
	colour.g = texture(vkSampler2D(sceneTexture, sceneSampler), uv + offset * 0.90).g;
	colour.b = texture(vkSampler2D(sceneTexture, sceneSampler), uv + offset).b;

	// ------------------------------------------------------------------------
	// LIGHT ABSORPTION - red is absorbed first, blue travels furthest
	// ------------------------------------------------------------------------
	vec3 transmitted = exp(-vec3(0.4, 0.15, 0.05) * absorption * thickness);
	transmitted = max(transmitted, vec3(0.1, 0.2, 0.4));
	colour *= mix(vec3(1.0), transmitted, intensity);

	// ------------------------------------------------------------------------
	// FOG - by water thickness, not by camera distance
	// ------------------------------------------------------------------------
	float fogFactor = (1.0 - exp(-fogDensity * thickness)) * intensity;
	vec3 fogColour = mix(waterTint, deepWaterTint, clamp(thickness / max(deepThickness, 0.001), 0.0, 1.0));
	colour = mix(colour, fogColour, fogFactor);

	// ------------------------------------------------------------------------
	// CAUSTICS - only on geometry INSIDE the volume (not on the background seen through it), anchored in world X/Y so they
	// do not slide along when the camera scrolls. World X/Y reconstruction assumes a camera looking along -Z without
	// rotation (2.5D side view).
	// ------------------------------------------------------------------------
	float insideVolume = step(sceneDepth, backDepth);
	float tanHalfFov = tan(fov * 0.5);
	float aspect = viewportSize.x / viewportSize.y;
	vec2 worldXY = cameraPosition.xy + vec2((uv.x * 2.0 - 1.0) * tanHalfFov * aspect, (1.0 - uv.y * 2.0) * tanHalfFov) * sceneDepth;

	vec2 causticUv = worldXY * 1.5;
	float c1 = valueNoise(causticUv + vec2(timeSeconds * 0.35, timeSeconds * 0.25));
	float c2 = valueNoise(causticUv * 1.3 - vec2(timeSeconds * 0.30, -timeSeconds * 0.40));
	float caustic = pow((c1 + c2) * 0.5, 3.0) * 4.0;
	colour += caustic * causticStrength * intensity * insideVolume * vec3(0.5, 0.7, 0.9);

	// ------------------------------------------------------------------------
	// WATERLINE - thin highlight where the pixel a few texels above is no longer water
	// ------------------------------------------------------------------------
	float waterAbove = step(0.5, sampleWaterVolume(maskUv - vec2(0.0, 2.0 * viewportSize.w)).r);
	colour += (1.0 - waterAbove) * surfaceLineStrength * intensity * vec3(0.8, 0.95, 1.0);

	fragColour = vec4(colour, 1.0);
}
