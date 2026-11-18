#version ogre_glsl_ver_330

// ============================================================================
// WATER VOLUME POST-PROCESS (GL3+ and Vulkan)
//
// Applies the underwater look ONLY where a WaterVolumeComponent wrote into
// rt_waterVolume (render queue 17). Channel layout of rt_waterVolume:
//   R = 1 inside a still water volume, 0 outside. A flowing volume (waterfall) writes
//       R = 1 - 0.4 * flowSpeed / 20, so R > 0.5 is always water and the flow speed is decoded from it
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
	// Real projection matrix rows for the depth, see getLinearDepth
	uniform vec4 depthLinearization;
	// Shared look, set from C++ (WaterVolumeComponent)
	uniform vec3 waterTint;
	uniform vec3 deepWaterTint;
	uniform float fogDensity;
	uniform float deepThickness;
	uniform float absorption;
	uniform float distortion;
	uniform float causticStrength;
	uniform float surfaceLineStrength;
	// 2D water surface, set from C++ (WaterSurface2DComponent). surfaceParams.x = 1 while a surface drives the waterline.
	uniform vec4 surfaceParams;
	// minX, maxX, bottomY, restY of the pool in world space
	uniform vec4 surfaceRange;
	// Camera axes in world space, to rebuild world positions from the view depth
	uniform vec3 surfaceCameraRight;
	uniform vec3 surfaceCameraUp;
	uniform vec3 surfaceCameraForward;
	// 64 surface displacements (relative to restY), evenly spread from minX to maxX
	uniform vec4 surfaceHeights[16];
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

// Random point of a cell, 0..1
vec2 hash2(vec2 p)
{
	p = vec2(dot(p, vec2(127.1, 311.7)), dot(p, vec2(269.5, 183.3)));
	return fract(sin(p) * 43758.5453);
}

// Distance to the border between two cells (second nearest minus nearest point, Worley F2 - F1). 0 on the border. The points
// wander around in their cells, so the net moves like light focused by the waves.
float cellBorder(vec2 p, float time)
{
	vec2 cell = floor(p);
	vec2 local = p - cell;
	float nearest = 8.0;
	float secondNearest = 8.0;
	for (int y = -1; y <= 1; y++)
	{
		for (int x = -1; x <= 1; x++)
		{
			vec2 neighbour = vec2(float(x), float(y));
			vec2 cellRandom = hash2(cell + neighbour);
			vec2 cellPoint = vec2(0.5, 0.5) + 0.42 * sin(time * 0.9 + 6.2831 * cellRandom);
			vec2 toPoint = neighbour + cellPoint - local;
			float squaredDistance = dot(toPoint, toPoint);
			if (squaredDistance < nearest)
			{
				secondNearest = nearest;
				nearest = squaredDistance;
			}
			else if (squaredDistance < secondNearest)
			{
				secondNearest = squaredDistance;
			}
		}
	}
	return sqrt(secondNearest) - sqrt(nearest);
}

// Caustic pattern on a plane, p = the two world coordinates of that plane. Soft glowing lines (a net) like light focused by the
// waves: two nets of different size and speed over each other, the coordinates bent so the lines are not straight. A slow, large
// noise makes the net brighter in some places and weaker in others, so it does not look like an even grid or cracked ice.
float getCaustic(vec2 p, float time)
{
	vec2 q = p * 2.2;
	q = q + 0.25 * sin(vec2(q.y, q.x) * 1.3 + vec2(time * 0.6, time * 0.5));
	float border1 = cellBorder(q, time * 0.8);
	float border2 = cellBorder(q * 1.6 + vec2(3.1, 7.7), time * 1.1);
	// Wide soft falloff, cubed: a bright core that glows out instead of a hard white edge
	float line1 = 1.0 - smoothstep(0.0, 0.3, border1);
	float line2 = 1.0 - smoothstep(0.0, 0.26, border2);
	float net = line1 * line1 * line1 * 0.7 + line2 * line2 * line2 * 0.45;
	float patches = 0.4 + 0.6 * valueNoise(p * 0.35 + vec2(time * 0.05, -time * 0.04));
	return net * patches * 1.1;
}

// Same depth linearization as SSAO / underwater: projectionParams.y was divided by farClipDistance on the C++ side
// Attention: the projectionParams formula is only right for a plain perspective camera. FollowCamera2D blends towards an orthographic
// projection at the edges of a level (custom projection matrix, getProjectionType still says perspective). There the depth came out
// as nonsense (near 0), the water got no fog and no absorption at all and looked completely different than in the middle of the level.
// depthLinearization = (m22, m23, m32, m33) of the real projection matrix (with the depth range of the render system), set every frame from
// C++. raw = (m22 * z + m23) / (m32 * z + m33) with view z = -depth, solved for depth. Right for perspective, orthographic and every blend.
float getLinearDepth(float rawDepth)
{
	if (dot(depthLinearization, depthLinearization) > 0.0)
	{
		float matrixDenom = rawDepth * depthLinearization.z - depthLinearization.x;
		if (abs(matrixDenom) < 0.000001)
		{
			matrixDenom = 0.000001;
		}
		return (rawDepth * depthLinearization.w - depthLinearization.y) / matrixDenom;
	}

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

float getSurfaceHeight(int index)
{
	vec4 heights = surfaceHeights[index / 4];
	int component = index - (index / 4) * 4;
	vec4 pick = vec4(component == 0 ? 1.0 : 0.0, component == 1 ? 1.0 : 0.0, component == 2 ? 1.0 : 0.0, component == 3 ? 1.0 : 0.0);
	return dot(heights, pick);
}

// World Y of the simulated water surface at world X
float getSurfaceY(float worldX)
{
	float t = clamp((worldX - surfaceRange.x) / max(surfaceRange.y - surfaceRange.x, 0.0001), 0.0, 1.0) * 63.0;
	int i0 = int(floor(t));
	int i1 = min(i0 + 1, 63);
	return surfaceRange.w + mix(getSurfaceHeight(i0), getSurfaceHeight(i1), t - float(i0));
}

// ============================================================================
// MAIN
// ============================================================================

void main()
{
	vec2 uv = inPs.uv0;

	// Caustic projection (see CAUSTICS below), computed before any early out: the screen space derivatives need every pixel of the 2x2 quad.
	// The world position of the visible geometry is rebuilt with the real camera axes (the camera of the 2.5D view is tilted), its normal
	// comes from the derivatives. The caustics are projected onto the plane the geometry faces (triplanar): the pool floor gets the same
	// pattern as a wall or the front, instead of long rays (projected in X/Y, a floor stretched the pattern along Z) and a hard seam
	// where the floor meets a side wall of the pool.
	vec3 causticRight = surfaceCameraRight;
	vec3 causticUp = surfaceCameraUp;
	vec3 causticForward = surfaceCameraForward;
	if (dot(causticForward, causticForward) < 0.25)
	{
		// No water surface sets the camera axes: a camera looking along -Z without rotation
		causticRight = vec3(1.0, 0.0, 0.0);
		causticUp = vec3(0.0, 1.0, 0.0);
		causticForward = vec3(0.0, 0.0, -1.0);
	}
	float causticTanHalfFov = tan(fov * 0.5);
	float causticAspect = viewportSize.x / viewportSize.y;
	float causticDepth = getLinearDepth(texture(vkSampler2D(depthTexture, depthSampler), uv).x);
	vec3 causticWorld = cameraPosition + (causticForward + causticRight * ((uv.x * 2.0 - 1.0) * causticTanHalfFov * causticAspect) + causticUp * ((1.0 - uv.y * 2.0) * causticTanHalfFov)) * causticDepth;
	vec3 causticNormal = cross(dFdx(causticWorld), dFdy(causticWorld));
	vec3 causticWeights = vec3(0.0, 0.0, 1.0);
	if (dot(causticNormal, causticNormal) > 1e-12)
	{
		causticWeights = abs(normalize(causticNormal));
		causticWeights = causticWeights * causticWeights * causticWeights * causticWeights;
		causticWeights = causticWeights / max(causticWeights.x + causticWeights.y + causticWeights.z, 0.0001);
	}

	vec3 sceneColour = texture(vkSampler2D(sceneTexture, sceneSampler), uv).rgb;

	// While a WaterSurface2DComponent drives the waterline, the mask is sampled unshifted and the surface clips it below.
	bool surfaceActive = surfaceParams.x > 0.5;

	// Animated waterline: the mask is looked up with a small vertical wave offset, so the volume's top edge waves
	// instead of showing the straight edge of the box. (Assumes uv.y = 0 at the top of the screen.)
	float surfaceWave = sin(uv.x * 38.0 + timeSeconds * 2.1) * 0.6 + sin(uv.x * 83.0 - timeSeconds * 3.3) * 0.4;
	vec2 maskUv = vec2(uv.x, uv.y + (surfaceActive ? 0.0 : surfaceWave * distortion * 0.6));

	vec4 volume = sampleWaterVolume(maskUv);

	// Waterfall rim: the left and right edge of a flowing volume bulges and wobbles chaotically instead of running down the straight edge
	// of the box. The mask is looked up a second time, shifted sideways by noise which falls down with the water (about +-18 pixels).
	// Only where flowing water is involved, so the sides of a still pool stay straight.
	float rimNoise = (valueNoise(vec2(uv.x * 4.0, uv.y * 6.0 - timeSeconds * 2.2)) - 0.5) * 1.3
		+ (valueNoise(vec2(uv.x * 11.0 + 7.0, uv.y * 19.0 - timeSeconds * 5.0)) - 0.5) * 0.7;
	vec2 rimUv = maskUv + vec2(rimNoise * 18.0 * viewportSize.z, 0.0);
	vec4 rimVolume = sampleWaterVolume(rimUv);
	bool flowingHere = volume.r > 0.5 && volume.r < 0.9995;
	bool flowingRim = rimVolume.r > 0.5 && rimVolume.r < 0.9995;
	// Where the foamy rim is looked up, follows the wobbling edge
	vec2 edgeUv = uv;
	if (flowingHere || flowingRim)
	{
		volume = rimVolume;
		edgeUv = rimUv;
	}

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

	float tanHalfFov = tan(fov * 0.5);
	float aspect = viewportSize.x / viewportSize.y;
	vec2 ndc = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);

	// ------------------------------------------------------------------------
	// FLOW (waterfall) - decoded from the mask channel, 0 for still water. Streaks are anchored in world X/Y on the front of the
	// volume and scroll down with the flow speed. Assumes a camera looking along -Z (2.5D side view), like the caustics.
	// ------------------------------------------------------------------------
	float flowSpeed = clamp((1.0 - volume.r) / 0.4, 0.0, 1.0) * 20.0;
	float flowAmount = clamp(flowSpeed * 0.5, 0.0, 1.0);
	vec2 flowXY = cameraPosition.xy + vec2(ndc.x * tanHalfFov * aspect, ndc.y * tanHalfFov) * frontDepth;
	float flowScroll = timeSeconds * flowSpeed;
	float flowNoise1 = valueNoise(vec2(flowXY.x * 2.5, (flowXY.y + flowScroll) * 0.18));
	float flowNoise2 = valueNoise(vec2(flowXY.x * 6.0 + 13.0, (flowXY.y + flowScroll * 1.35) * 0.35));

	// ------------------------------------------------------------------------
	// 2D WATER SURFACE - everything above the simulated surface is dry. The world position on the front of the volume is
	// rebuilt from its view depth and compared with the surface height at that X. surfaceDistance = pixels below the surface.
	// ------------------------------------------------------------------------
	float surfaceInRange = 0.0;
	float surfaceDistance = 1000.0;
	// The top face of the water seen from above: the WaterSurface2DComponent already drew the lit, coloured surface there. Full fog and
	// absorption over it washed the surface out (only flat blue left), so they are weaker there.
	float topFaceDamp = 1.0;
	if (surfaceActive)
	{
		// Where the view ray of this pixel enters the box (front face, top face or a side face).
		// Attention: formerly the view depth of the NEAREST box corner was used for the whole box. The 2.5D camera is pitched (-5 degrees),
		// so the front face of a tall waterfall does not lie at one view depth: about 2.5 m off over 29 m (Level2). The position came out too
		// high, the upper part of the waterfall counted as dry and a second waterline ran across it. The planes come from the surface:
		// front Z, top, minX / maxX and bottom of the box.
		vec3 rayDirection = surfaceCameraForward + surfaceCameraRight * (ndc.x * tanHalfFov * aspect) + surfaceCameraUp * (ndc.y * tanHalfFov);
		float entryDepth = -1000000.0;
		if (rayDirection.z < -0.00001)
		{
			entryDepth = max(entryDepth, (surfaceParams.y - cameraPosition.z) / rayDirection.z);
		}
		if (abs(rayDirection.x) > 0.00001)
		{
			entryDepth = max(entryDepth, ((rayDirection.x > 0.0 ? surfaceRange.x : surfaceRange.y) - cameraPosition.x) / rayDirection.x);
		}
		if (abs(rayDirection.y) > 0.00001)
		{
			entryDepth = max(entryDepth, ((rayDirection.y < 0.0 ? surfaceParams.z : surfaceRange.z) - cameraPosition.y) / rayDirection.y);
		}
		// Another volume than the one of the surface (it keeps the front depth of its mask) or a camera inside the box: the mask depth counts.
		float surfaceDepth = frontDepth;
		if (entryDepth > 0.0 && entryDepth > frontDepth - 0.5 && entryDepth < backDepth + 0.5)
		{
			surfaceDepth = entryDepth;
		}
		vec3 frontWorld = cameraPosition + rayDirection * surfaceDepth;

		// The top face of the box, seen from above: the world position lies at the height of the box top (surfaceParams.z) and behind
		// the front (surfaceParams.y = front Z). It is water as a whole (the surface lies only the headroom below it, a comparison with the
		// waves there gave streaks), the WaterSurface2DComponent draws its textured top over it. The front and side faces get the waterline,
		// also beyond the X range of the surface (the side faces), there the height of the first or last column counts.
		bool onTopFace = frontWorld.y > surfaceParams.z - 0.05 && frontWorld.z < surfaceParams.y - 0.05;
		if (onTopFace)
		{
			topFaceDamp = 0.35;
		}
		if (!onTopFace && frontWorld.y >= surfaceRange.z - 0.05)
		{
			float worldPerPixel = max(2.0 * tanHalfFov * surfaceDepth * viewportSize.w, 0.00001);
			surfaceDistance = (getSurfaceY(frontWorld.x) - frontWorld.y) / worldPerPixel;
			if (surfaceDistance < 0.0)
			{
				fragColour = vec4(sceneColour, 1.0);
				return;
			}
			surfaceInRange = 1.0;
		}
	}

	// Water between viewer and pixel: from the front of the volume to whatever comes first, the geometry or the back
	float thickness = clamp(min(sceneDepth, backDepth) - frontDepth, 0.0, farClipDistance);

	// Geometry right behind the front of the water (the player, enemies, items in a waterfall): 1 up to 1.5 m behind the front, 0 from 3 m on.
	// The background further behind keeps the full flow look, bodies close behind the front stay readable instead of being smeared
	// and washed out by the falling water.
	// Attention: formerly 1 only for geometry up to 1.5 m behind the front and 0 from 3 m on, so the background behind a waterfall got the
	// full white streaks and the strong flow distortion. At the level edges the depth was decoded wrongly (near 0), there it was 1 everywhere:
	// darker water with gentle streaks, the look Lax wants. Now the depth is right everywhere, so that look is kept on purpose: 1 everywhere.
	float bodyClarity = 1.0;

	// ------------------------------------------------------------------------
	// WAVE DISTORTION
	// ------------------------------------------------------------------------
	float wave1 = sin(uv.x * 15.0 + timeSeconds * 0.8) * cos(uv.y * 12.0 - timeSeconds * 0.6);
	float wave2 = cos(uv.x * 20.0 - timeSeconds * 0.7) * sin(uv.y * 18.0 + timeSeconds * 0.75);
	float wave3 = sin((uv.x + uv.y) * 25.0 + timeSeconds * 1.2);

	vec2 offset = vec2(wave1 * 0.5 + wave2 * 0.3 + wave3 * 0.2, wave2 * 0.5 + wave1 * 0.3 + wave3 * 0.2) * distortion * intensity;
	// Falling water: stronger sideways ripples that run down with the streaks
	offset.x += (flowNoise1 - 0.5) * distortion * 3.0 * intensity * flowAmount * (1.0 - 0.8 * bodyClarity);

	// Never pull colour from outside the water - that would smear the dry scene above the waterline into the water
	offset *= step(0.5, sampleWaterVolume(uv + offset).r);
	// Never pull colour across a depth edge: the background would shine through a body in the water, and a body would leave a ghost
	// copy of itself on the background next to it
	float offsetDepth = getLinearDepth(texture(vkSampler2D(depthTexture, depthSampler), uv + offset).x);
	offset *= step(abs(offsetDepth - sceneDepth), 0.5 + sceneDepth * 0.01);
	// Same just below the simulated surface, the dry scene lies right above it
	offset *= clamp(surfaceDistance / 6.0, 0.0, 1.0);

	// Slight per channel refraction, like Distortion_ps
	vec3 colour;
	colour.r = texture(vkSampler2D(sceneTexture, sceneSampler), uv + offset * 0.80).r;
	colour.g = texture(vkSampler2D(sceneTexture, sceneSampler), uv + offset * 0.90).g;
	colour.b = texture(vkSampler2D(sceneTexture, sceneSampler), uv + offset).b;

	// ------------------------------------------------------------------------
	// CAUSTICS - only on geometry INSIDE the volume (not on the background seen through it), anchored in world space so they
	// do not slide along when the camera scrolls. Projected onto the plane the geometry faces, see causticWeights at the top.
	// ------------------------------------------------------------------------
	float insideVolume = step(sceneDepth, backDepth);
	// Only the planes the geometry really faces (the net is not cheap): a floor or a front costs one plane, an edge two
	float caustic = 0.0;
	if (insideVolume > 0.5)
	{
		if (causticWeights.x > 0.02)
		{
			caustic += causticWeights.x * getCaustic(causticWorld.zy, timeSeconds);
		}
		if (causticWeights.y > 0.02)
		{
			caustic += causticWeights.y * getCaustic(causticWorld.xz, timeSeconds);
		}
		if (causticWeights.z > 0.02)
		{
			caustic += causticWeights.z * getCaustic(causticWorld.xy, timeSeconds);
		}
	}
	// Light on the geometry, so it multiplies its colour (bright on sand, weak on dark rock), and it comes BEFORE absorption and fog:
	// the net lies on the floor and is dimmed by the water above it like everything else. Added after the fog it shone through at full
	// strength and the floor looked like dry sand with a white net on it.
	colour *= vec3(1.0, 1.0, 1.0) + caustic * causticStrength * intensity * insideVolume * vec3(1.0, 1.2, 1.35);

	// ------------------------------------------------------------------------
	// LIGHT ABSORPTION - red is absorbed first, blue travels furthest
	// ------------------------------------------------------------------------
	vec3 transmitted = exp(-vec3(0.4, 0.15, 0.05) * absorption * thickness);
	transmitted = max(transmitted, vec3(0.1, 0.2, 0.4));
	colour *= mix(vec3(1.0), transmitted, intensity * topFaceDamp);

	// ------------------------------------------------------------------------
	// FOG - by water thickness, not by camera distance
	// ------------------------------------------------------------------------
	float fogFactor = (1.0 - exp(-fogDensity * thickness)) * intensity * topFaceDamp;
	vec3 fogColour = mix(waterTint, deepWaterTint, clamp(thickness / max(deepThickness, 0.001), 0.0, 1.0));
	colour = mix(colour, fogColour, fogFactor);

	// ------------------------------------------------------------------------
	// WATERFALL STREAKS AND EDGES - only for flowing volumes. Long bright streaks that fall down, and a foamy rim where the
	// water ends left or right.
	// ------------------------------------------------------------------------
	if (flowAmount > 0.0)
	{
		float streak = pow(flowNoise1, 3.0) * 0.9 + pow(flowNoise2, 4.0) * 0.7;
		colour = mix(colour, vec3(0.85, 0.95, 1.0), clamp(streak * 0.6, 0.0, 1.0) * 0.8 * intensity * flowAmount * (1.0 - 0.7 * bodyClarity));

		float edgeOffset = 6.0 * viewportSize.z;
		float waterLeft = step(0.5, sampleWaterVolume(edgeUv - vec2(edgeOffset, 0.0)).r);
		float waterRight = step(0.5, sampleWaterVolume(edgeUv + vec2(edgeOffset, 0.0)).r);
		float edge = 1.0 - waterLeft * waterRight;
		colour = mix(colour, vec3(0.9, 0.97, 1.0), edge * (0.35 + 0.3 * flowNoise2) * intensity * flowAmount);
	}

	// ------------------------------------------------------------------------
	// WATERLINE - thin highlight where the pixel a few texels above is no longer water, or along the simulated surface
	// ------------------------------------------------------------------------
	float waterAbove = step(0.5, sampleWaterVolume(maskUv - vec2(0.0, 2.0 * viewportSize.w)).r);
	float surfaceLine = 1.0 - smoothstep(0.0, 3.0, surfaceDistance);
	float waterLine = mix(1.0 - waterAbove, surfaceLine, surfaceInRange);
	colour += waterLine * surfaceLineStrength * intensity * vec3(0.8, 0.95, 1.0);

	fragColour = vec4(colour, 1.0);
}
