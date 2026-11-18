// ============================================================================
// WATER VOLUME POST-PROCESS (D3D11)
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

struct PS_INPUT
{
	float2 uv0 : TEXCOORD0;
};

Texture2D<float4> sceneTexture       : register(t0);
Texture2D<float4> waterVolumeTexture : register(t1);
Texture2D<float>  depthTexture       : register(t2);

SamplerState sceneSampler       : register(s0);
SamplerState waterVolumeSampler : register(s1);
SamplerState depthSampler       : register(s2);

// Auto params
uniform float timeSeconds;
uniform float farClipDistance;
uniform float4 viewportSize;
uniform float3 cameraPosition;
uniform float fov;
// Set from C++ (WorkspaceBaseComponent), same as SSAO / underwater
uniform float2 projectionParams;
// Real projection matrix rows for the depth, see getLinearDepth
uniform float4 depthLinearization;
// Shared look, set from C++ (WaterVolumeComponent)
uniform float3 waterTint;
uniform float3 deepWaterTint;
uniform float fogDensity;
uniform float deepThickness;
uniform float absorption;
uniform float distortion;
uniform float causticStrength;
uniform float surfaceLineStrength;
// 2D water surface, set from C++ (WaterSurface2DComponent). surfaceParams.x = 1 while a surface drives the waterline.
uniform float4 surfaceParams;
// minX, maxX, bottomY, restY of the pool in world space
uniform float4 surfaceRange;
// Camera axes in world space, to rebuild world positions from the view depth
uniform float3 surfaceCameraRight;
uniform float3 surfaceCameraUp;
uniform float3 surfaceCameraForward;
// 64 surface displacements (relative to restY), evenly spread from minX to maxX
uniform float4 surfaceHeights[16];

// ============================================================================
// UTILITY FUNCTIONS
// ============================================================================

float hash(float2 p)
{
	return frac(sin(dot(p, float2(127.1f, 311.7f))) * 43758.5453f);
}

float valueNoise(float2 p)
{
	float2 i = floor(p);
	float2 f = frac(p);
	f = f * f * (3.0f - 2.0f * f);

	float a = hash(i);
	float b = hash(i + float2(1.0f, 0.0f));
	float c = hash(i + float2(0.0f, 1.0f));
	float d = hash(i + float2(1.0f, 1.0f));

	return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// Random point of a cell, 0..1
float2 hash2(float2 p)
{
	p = float2(dot(p, float2(127.1f, 311.7f)), dot(p, float2(269.5f, 183.3f)));
	return frac(sin(p) * 43758.5453f);
}

// Distance to the border between two cells (second nearest minus nearest point, Worley F2 - F1). 0 on the border. The points
// wander around in their cells, so the net moves like light focused by the waves.
float cellBorder(float2 p, float time)
{
	float2 cell = floor(p);
	float2 local = p - cell;
	float nearest = 8.0f;
	float secondNearest = 8.0f;
	for (int y = -1; y <= 1; y++)
	{
		for (int x = -1; x <= 1; x++)
		{
			float2 neighbour = float2(float(x), float(y));
			float2 cellRandom = hash2(cell + neighbour);
			float2 cellPoint = float2(0.5f, 0.5f) + 0.42f * sin(time * 0.9f + 6.2831f * cellRandom);
			float2 toPoint = neighbour + cellPoint - local;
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
float getCaustic(float2 p, float time)
{
	float2 q = p * 2.2f;
	q = q + 0.25f * sin(float2(q.y, q.x) * 1.3f + float2(time * 0.6f, time * 0.5f));
	float border1 = cellBorder(q, time * 0.8f);
	float border2 = cellBorder(q * 1.6f + float2(3.1f, 7.7f), time * 1.1f);
	// Wide soft falloff, cubed: a bright core that glows out instead of a hard white edge
	float line1 = 1.0f - smoothstep(0.0f, 0.3f, border1);
	float line2 = 1.0f - smoothstep(0.0f, 0.26f, border2);
	float net = line1 * line1 * line1 * 0.7f + line2 * line2 * line2 * 0.45f;
	float patches = 0.4f + 0.6f * valueNoise(p * 0.35f + float2(time * 0.05f, -time * 0.04f));
	return net * patches * 1.1f;
}

// Same depth linearization as SSAO / underwater: projectionParams.y was divided by farClipDistance on the C++ side
// Attention: the projectionParams formula is only right for a plain perspective camera. FollowCamera2D blends towards an orthographic
// projection at the edges of a level (custom projection matrix, getProjectionType still says perspective). There the depth came out
// as nonsense (near 0), the water got no fog and no absorption at all and looked completely different than in the middle of the level.
// depthLinearization = (m22, m23, m32, m33) of the real projection matrix (with the depth range of the render system), set every frame from
// C++. raw = (m22 * z + m23) / (m32 * z + m33) with view z = -depth, solved for depth. Right for perspective, orthographic and every blend.
float getLinearDepth(float rawDepth)
{
	if (dot(depthLinearization, depthLinearization) > 0.0f)
	{
		float matrixDenom = rawDepth * depthLinearization.z - depthLinearization.x;
		if (abs(matrixDenom) < 0.000001f)
		{
			matrixDenom = 0.000001f;
		}
		return (rawDepth * depthLinearization.w - depthLinearization.y) / matrixDenom;
	}

	float denom = rawDepth - projectionParams.x;
	if (abs(denom) < 0.0001f)
	{
		denom = 0.0001f;
	}
	return (projectionParams.y / denom) * farClipDistance;
}

float4 sampleWaterVolume(float2 uv)
{
	return waterVolumeTexture.Sample(waterVolumeSampler, uv);
}

float getSurfaceHeight(int index)
{
	float4 heights = surfaceHeights[index / 4];
	int component = index - (index / 4) * 4;
	float4 pick = float4(component == 0 ? 1.0f : 0.0f, component == 1 ? 1.0f : 0.0f, component == 2 ? 1.0f : 0.0f, component == 3 ? 1.0f : 0.0f);
	return dot(heights, pick);
}

// World Y of the simulated water surface at world X
float getSurfaceY(float worldX)
{
	float t = saturate((worldX - surfaceRange.x) / max(surfaceRange.y - surfaceRange.x, 0.0001f)) * 63.0f;
	int i0 = (int)floor(t);
	int i1 = min(i0 + 1, 63);
	return surfaceRange.w + lerp(getSurfaceHeight(i0), getSurfaceHeight(i1), t - (float)i0);
}

// ============================================================================
// MAIN
// ============================================================================

float4 main(PS_INPUT inPs) : SV_Target
{
	float2 uv = inPs.uv0;

	// Caustic projection (see CAUSTICS below), computed before any early out: the screen space derivatives need every pixel of the 2x2 quad.
	// The world position of the visible geometry is rebuilt with the real camera axes (the camera of the 2.5D view is tilted), its normal
	// comes from the derivatives. The caustics are projected onto the plane the geometry faces (triplanar): the pool floor gets the same
	// pattern as a wall or the front, instead of long rays (projected in X/Y, a floor stretched the pattern along Z) and a hard seam
	// where the floor meets a side wall of the pool.
	float3 causticRight = surfaceCameraRight;
	float3 causticUp = surfaceCameraUp;
	float3 causticForward = surfaceCameraForward;
	if (dot(causticForward, causticForward) < 0.25f)
	{
		// No water surface sets the camera axes: a camera looking along -Z without rotation
		causticRight = float3(1.0f, 0.0f, 0.0f);
		causticUp = float3(0.0f, 1.0f, 0.0f);
		causticForward = float3(0.0f, 0.0f, -1.0f);
	}
	float causticTanHalfFov = tan(fov * 0.5f);
	float causticAspect = viewportSize.x / viewportSize.y;
	float causticDepth = getLinearDepth(depthTexture.Sample(depthSampler, uv).x);
	float3 causticWorld = cameraPosition + (causticForward + causticRight * ((uv.x * 2.0f - 1.0f) * causticTanHalfFov * causticAspect) + causticUp * ((1.0f - uv.y * 2.0f) * causticTanHalfFov)) * causticDepth;
	float3 causticNormal = cross(ddx(causticWorld), ddy(causticWorld));
	float3 causticWeights = float3(0.0f, 0.0f, 1.0f);
	if (dot(causticNormal, causticNormal) > 1e-12f)
	{
		causticWeights = abs(normalize(causticNormal));
		causticWeights = causticWeights * causticWeights * causticWeights * causticWeights;
		causticWeights = causticWeights / max(causticWeights.x + causticWeights.y + causticWeights.z, 0.0001f);
	}

	float3 sceneColour = sceneTexture.Sample(sceneSampler, uv).rgb;

	// While a WaterSurface2DComponent drives the waterline, the mask is sampled unshifted and the surface clips it below.
	bool surfaceActive = surfaceParams.x > 0.5f;

	// Animated waterline: the mask is looked up with a small vertical wave offset, so the volume's top edge waves
	// instead of showing the straight edge of the box. (Assumes uv.y = 0 at the top of the screen.)
	float surfaceWave = sin(uv.x * 38.0f + timeSeconds * 2.1f) * 0.6f + sin(uv.x * 83.0f - timeSeconds * 3.3f) * 0.4f;
	float2 maskUv = float2(uv.x, uv.y + (surfaceActive ? 0.0f : surfaceWave * distortion * 0.6f));

	float4 volume = sampleWaterVolume(maskUv);

	// Waterfall rim: the left and right edge of a flowing volume bulges and wobbles chaotically instead of running down the straight edge
	// of the box. The mask is looked up a second time, shifted sideways by noise which falls down with the water (about +-18 pixels).
	// Only where flowing water is involved, so the sides of a still pool stay straight.
	float rimNoise = (valueNoise(float2(uv.x * 4.0f, uv.y * 6.0f - timeSeconds * 2.2f)) - 0.5f) * 1.3f
		+ (valueNoise(float2(uv.x * 11.0f + 7.0f, uv.y * 19.0f - timeSeconds * 5.0f)) - 0.5f) * 0.7f;
	float2 rimUv = maskUv + float2(rimNoise * 18.0f * viewportSize.z, 0.0f);
	float4 rimVolume = sampleWaterVolume(rimUv);
	bool flowingHere = volume.r > 0.5f && volume.r < 0.9995f;
	bool flowingRim = rimVolume.r > 0.5f && rimVolume.r < 0.9995f;
	// Where the foamy rim is looked up, follows the wobbling edge
	float2 edgeUv = uv;
	if (flowingHere || flowingRim)
	{
		volume = rimVolume;
		edgeUv = rimUv;
	}

	// Outside every water volume: scene untouched. Coherent over large screen areas, so this early out is cheap.
	if (volume.r < 0.5f)
	{
		return float4(sceneColour, 1.0f);
	}

	float intensity = volume.a;
	float frontDepth = volume.g * farClipDistance;
	float backDepth = volume.b * farClipDistance;

	float sceneDepth = getLinearDepth(depthTexture.Sample(depthSampler, uv).x);

	float tanHalfFov = tan(fov * 0.5f);
	float aspect = viewportSize.x / viewportSize.y;
	float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);

	// ------------------------------------------------------------------------
	// FLOW (waterfall) - decoded from the mask channel, 0 for still water. Streaks are anchored in world X/Y on the front of the
	// volume and scroll down with the flow speed. Assumes a camera looking along -Z (2.5D side view), like the caustics.
	// ------------------------------------------------------------------------
	float flowSpeed = saturate((1.0f - volume.r) / 0.4f) * 20.0f;
	float flowAmount = saturate(flowSpeed * 0.5f);
	float2 flowXY = cameraPosition.xy + float2(ndc.x * tanHalfFov * aspect, ndc.y * tanHalfFov) * frontDepth;
	float flowScroll = timeSeconds * flowSpeed;
	float flowNoise1 = valueNoise(float2(flowXY.x * 2.5f, (flowXY.y + flowScroll) * 0.18f));
	float flowNoise2 = valueNoise(float2(flowXY.x * 6.0f + 13.0f, (flowXY.y + flowScroll * 1.35f) * 0.35f));

	// ------------------------------------------------------------------------
	// 2D WATER SURFACE - everything above the simulated surface is dry. The world position on the front of the volume is
	// rebuilt from its view depth and compared with the surface height at that X. surfaceDistance = pixels below the surface.
	// ------------------------------------------------------------------------
	float surfaceInRange = 0.0f;
	float surfaceDistance = 1000.0f;
	// The top face of the water seen from above: the WaterSurface2DComponent already drew the lit, coloured surface there. Full fog and
	// absorption over it washed the surface out (only flat blue left), so they are weaker there.
	float topFaceDamp = 1.0f;
	if (surfaceActive)
	{
		// Where the view ray of this pixel enters the box (front face, top face or a side face).
		// Attention: formerly the view depth of the NEAREST box corner was used for the whole box. The 2.5D camera is pitched (-5 degrees),
		// so the front face of a tall waterfall does not lie at one view depth: about 2.5 m off over 29 m (Level2). The position came out too
		// high, the upper part of the waterfall counted as dry and a second waterline ran across it. The planes come from the surface:
		// front Z, top, minX / maxX and bottom of the box.
		float3 rayDirection = surfaceCameraForward + surfaceCameraRight * (ndc.x * tanHalfFov * aspect) + surfaceCameraUp * (ndc.y * tanHalfFov);
		float entryDepth = -1000000.0f;
		if (rayDirection.z < -0.00001f)
		{
			entryDepth = max(entryDepth, (surfaceParams.y - cameraPosition.z) / rayDirection.z);
		}
		if (abs(rayDirection.x) > 0.00001f)
		{
			entryDepth = max(entryDepth, ((rayDirection.x > 0.0f ? surfaceRange.x : surfaceRange.y) - cameraPosition.x) / rayDirection.x);
		}
		if (abs(rayDirection.y) > 0.00001f)
		{
			entryDepth = max(entryDepth, ((rayDirection.y < 0.0f ? surfaceParams.z : surfaceRange.z) - cameraPosition.y) / rayDirection.y);
		}
		// Another volume than the one of the surface (it keeps the front depth of its mask) or a camera inside the box: the mask depth counts.
		float surfaceDepth = frontDepth;
		if (entryDepth > 0.0f && entryDepth > frontDepth - 0.5f && entryDepth < backDepth + 0.5f)
		{
			surfaceDepth = entryDepth;
		}
		float3 frontWorld = cameraPosition + rayDirection * surfaceDepth;

		// The top face of the box, seen from above: the world position lies at the height of the box top (surfaceParams.z) and behind
		// the front (surfaceParams.y = front Z). It is water as a whole (the surface lies only the headroom below it, a comparison with the
		// waves there gave streaks), the WaterSurface2DComponent draws its textured top over it. The front and side faces get the waterline,
		// also beyond the X range of the surface (the side faces), there the height of the first or last column counts.
		bool onTopFace = frontWorld.y > surfaceParams.z - 0.05f && frontWorld.z < surfaceParams.y - 0.05f;
		if (onTopFace)
		{
			topFaceDamp = 0.35f;
		}
		if (false == onTopFace && frontWorld.y >= surfaceRange.z - 0.05f)
		{
			float worldPerPixel = max(2.0f * tanHalfFov * surfaceDepth * viewportSize.w, 0.00001f);
			surfaceDistance = (getSurfaceY(frontWorld.x) - frontWorld.y) / worldPerPixel;
			if (surfaceDistance < 0.0f)
			{
				return float4(sceneColour, 1.0f);
			}
			surfaceInRange = 1.0f;
		}
	}

	// Water between viewer and pixel: from the front of the volume to whatever comes first, the geometry or the back
	float thickness = clamp(min(sceneDepth, backDepth) - frontDepth, 0.0f, farClipDistance);

	// Geometry right behind the front of the water (the player, enemies, items in a waterfall): 1 up to 1.5 m behind the front, 0 from 3 m on.
	// The background further behind keeps the full flow look, bodies close behind the front stay readable instead of being smeared
	// and washed out by the falling water.
	// Attention: formerly 1 only for geometry up to 1.5 m behind the front and 0 from 3 m on, so the background behind a waterfall got the
	// full white streaks and the strong flow distortion. At the level edges the depth was decoded wrongly (near 0), there it was 1 everywhere:
	// darker water with gentle streaks, the look Lax wants. Now the depth is right everywhere, so that look is kept on purpose: 1 everywhere.
	float bodyClarity = 1.0f;

	// ------------------------------------------------------------------------
	// WAVE DISTORTION
	// ------------------------------------------------------------------------
	float wave1 = sin(uv.x * 15.0f + timeSeconds * 0.8f) * cos(uv.y * 12.0f - timeSeconds * 0.6f);
	float wave2 = cos(uv.x * 20.0f - timeSeconds * 0.7f) * sin(uv.y * 18.0f + timeSeconds * 0.75f);
	float wave3 = sin((uv.x + uv.y) * 25.0f + timeSeconds * 1.2f);

	float2 offset = float2(wave1 * 0.5f + wave2 * 0.3f + wave3 * 0.2f, wave2 * 0.5f + wave1 * 0.3f + wave3 * 0.2f) * distortion * intensity;
	// Falling water: stronger sideways ripples that run down with the streaks
	offset.x += (flowNoise1 - 0.5f) * distortion * 3.0f * intensity * flowAmount * (1.0f - 0.8f * bodyClarity);

	// Never pull colour from outside the water - that would smear the dry scene above the waterline into the water
	offset *= step(0.5f, sampleWaterVolume(uv + offset).r);
	// Never pull colour across a depth edge: the background would shine through a body in the water, and a body would leave a ghost
	// copy of itself on the background next to it
	float offsetDepth = getLinearDepth(depthTexture.Sample(depthSampler, uv + offset).x);
	offset *= step(abs(offsetDepth - sceneDepth), 0.5f + sceneDepth * 0.01f);
	// Same just below the simulated surface, the dry scene lies right above it
	offset *= saturate(surfaceDistance / 6.0f);

	// Slight per channel refraction, like Distortion_ps
	float3 colour;
	colour.r = sceneTexture.Sample(sceneSampler, uv + offset * 0.80f).r;
	colour.g = sceneTexture.Sample(sceneSampler, uv + offset * 0.90f).g;
	colour.b = sceneTexture.Sample(sceneSampler, uv + offset).b;

	// ------------------------------------------------------------------------
	// CAUSTICS - only on geometry INSIDE the volume (not on the background seen through it), anchored in world space so they
	// do not slide along when the camera scrolls. Projected onto the plane the geometry faces, see causticWeights at the top.
	// ------------------------------------------------------------------------
	float insideVolume = step(sceneDepth, backDepth);
	// Only the planes the geometry really faces (the net is not cheap): a floor or a front costs one plane, an edge two
	float caustic = 0.0f;
	if (insideVolume > 0.5f)
	{
		if (causticWeights.x > 0.02f)
		{
			caustic += causticWeights.x * getCaustic(causticWorld.zy, timeSeconds);
		}
		if (causticWeights.y > 0.02f)
		{
			caustic += causticWeights.y * getCaustic(causticWorld.xz, timeSeconds);
		}
		if (causticWeights.z > 0.02f)
		{
			caustic += causticWeights.z * getCaustic(causticWorld.xy, timeSeconds);
		}
	}
	// Light on the geometry, so it multiplies its colour (bright on sand, weak on dark rock), and it comes BEFORE absorption and fog:
	// the net lies on the floor and is dimmed by the water above it like everything else. Added after the fog it shone through at full
	// strength and the floor looked like dry sand with a white net on it.
	colour *= float3(1.0f, 1.0f, 1.0f) + caustic * causticStrength * intensity * insideVolume * float3(1.0f, 1.2f, 1.35f);

	// ------------------------------------------------------------------------
	// LIGHT ABSORPTION - red is absorbed first, blue travels furthest
	// ------------------------------------------------------------------------
	float3 transmitted = exp(-float3(0.4f, 0.15f, 0.05f) * absorption * thickness);
	transmitted = max(transmitted, float3(0.1f, 0.2f, 0.4f));
	colour *= lerp(float3(1.0f, 1.0f, 1.0f), transmitted, intensity * topFaceDamp);

	// ------------------------------------------------------------------------
	// FOG - by water thickness, not by camera distance
	// ------------------------------------------------------------------------
	float fogFactor = (1.0f - exp(-fogDensity * thickness)) * intensity * topFaceDamp;
	float3 fogColour = lerp(waterTint, deepWaterTint, saturate(thickness / max(deepThickness, 0.001f)));
	colour = lerp(colour, fogColour, fogFactor);

	// ------------------------------------------------------------------------
	// WATERFALL STREAKS AND EDGES - only for flowing volumes. Long bright streaks that fall down, and a foamy rim where the
	// water ends left or right.
	// ------------------------------------------------------------------------
	if (flowAmount > 0.0f)
	{
		float streak = pow(flowNoise1, 3.0f) * 0.9f + pow(flowNoise2, 4.0f) * 0.7f;
		colour = lerp(colour, float3(0.85f, 0.95f, 1.0f), saturate(streak * 0.6f) * 0.8f * intensity * flowAmount * (1.0f - 0.7f * bodyClarity));

		float edgeOffset = 6.0f * viewportSize.z;
		float waterLeft = step(0.5f, sampleWaterVolume(edgeUv - float2(edgeOffset, 0.0f)).r);
		float waterRight = step(0.5f, sampleWaterVolume(edgeUv + float2(edgeOffset, 0.0f)).r);
		float edge = 1.0f - waterLeft * waterRight;
		colour = lerp(colour, float3(0.9f, 0.97f, 1.0f), edge * (0.35f + 0.3f * flowNoise2) * intensity * flowAmount);
	}

	// ------------------------------------------------------------------------
	// WATERLINE - thin highlight where the pixel a few texels above is no longer water, or along the simulated surface
	// ------------------------------------------------------------------------
	float waterAbove = step(0.5f, sampleWaterVolume(maskUv - float2(0.0f, 2.0f * viewportSize.w)).r);
	float surfaceLine = 1.0f - smoothstep(0.0f, 3.0f, surfaceDistance);
	float waterLine = lerp(1.0f - waterAbove, surfaceLine, surfaceInRange);
	colour += waterLine * surfaceLineStrength * intensity * float3(0.8f, 0.95f, 1.0f);

	return float4(colour, 1.0f);
}
