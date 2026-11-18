// ============================================================================
// WATER VOLUME POST-PROCESS (Metal)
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

#include <metal_stdlib>
using namespace metal;

struct PS_INPUT
{
	float2 uv0;
};

struct Params
{
	// Auto params
	float timeSeconds;
	float farClipDistance;
	float4 viewportSize;
	float3 cameraPosition;
	float fov;
	// Set from C++ (WorkspaceBaseComponent), same as SSAO / underwater
	float2 projectionParams;
	// Real projection matrix rows for the depth, see getLinearDepth
	float4 depthLinearization;
	// Shared look, set from C++ (WaterVolumeComponent)
	float3 waterTint;
	float3 deepWaterTint;
	float fogDensity;
	float deepThickness;
	float absorption;
	float distortion;
	float causticStrength;
	float surfaceLineStrength;
	// 2D water surface, set from C++ (WaterSurface2DComponent). surfaceParams.x = 1 while a surface drives the waterline.
	float4 surfaceParams;
	// minX, maxX, bottomY, restY of the pool in world space
	float4 surfaceRange;
	// Camera axes in world space, to rebuild world positions from the view depth
	float3 surfaceCameraRight;
	float3 surfaceCameraUp;
	float3 surfaceCameraForward;
	// 64 surface displacements (relative to restY), evenly spread from minX to maxX
	float4 surfaceHeights[16];
};

// ============================================================================
// UTILITY FUNCTIONS
// ============================================================================

float hash(float2 p)
{
	return fract(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}

float valueNoise(float2 p)
{
	float2 i = floor(p);
	float2 f = fract(p);
	f = f * f * (3.0 - 2.0 * f);

	float a = hash(i);
	float b = hash(i + float2(1.0, 0.0));
	float c = hash(i + float2(0.0, 1.0));
	float d = hash(i + float2(1.0, 1.0));

	return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

// Random point of a cell, 0..1
float2 hash2(float2 p)
{
	p = float2(dot(p, float2(127.1, 311.7)), dot(p, float2(269.5, 183.3)));
	return fract(sin(p) * 43758.5453);
}

// Distance to the border between two cells (second nearest minus nearest point, Worley F2 - F1). 0 on the border. The points
// wander around in their cells, so the net moves like light focused by the waves.
float cellBorder(float2 p, float time)
{
	float2 cell = floor(p);
	float2 local = p - cell;
	float nearest = 8.0;
	float secondNearest = 8.0;
	for (int y = -1; y <= 1; y++)
	{
		for (int x = -1; x <= 1; x++)
		{
			float2 neighbour = float2(float(x), float(y));
			float2 cellRandom = hash2(cell + neighbour);
			float2 cellPoint = float2(0.5, 0.5) + 0.42 * sin(time * 0.9 + 6.2831 * cellRandom);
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
	float2 q = p * 2.2;
	q = q + 0.25 * sin(float2(q.y, q.x) * 1.3 + float2(time * 0.6, time * 0.5));
	float border1 = cellBorder(q, time * 0.8);
	float border2 = cellBorder(q * 1.6 + float2(3.1, 7.7), time * 1.1);
	// Wide soft falloff, cubed: a bright core that glows out instead of a hard white edge
	float line1 = 1.0 - smoothstep(0.0, 0.3, border1);
	float line2 = 1.0 - smoothstep(0.0, 0.26, border2);
	float net = line1 * line1 * line1 * 0.7 + line2 * line2 * line2 * 0.45;
	float patches = 0.4 + 0.6 * valueNoise(p * 0.35 + float2(time * 0.05, -time * 0.04));
	return net * patches * 1.1;
}

// Same depth linearization as SSAO / underwater: projectionParams.y was divided by farClipDistance on the C++ side
// Attention: the projectionParams formula is only right for a plain perspective camera. FollowCamera2D blends towards an orthographic
// projection at the edges of a level (custom projection matrix, getProjectionType still says perspective). There the depth came out
// as nonsense (near 0), the water got no fog and no absorption at all and looked completely different than in the middle of the level.
// depthLinearization = (m22, m23, m32, m33) of the real projection matrix (with the depth range of the render system), set every frame from
// C++. raw = (m22 * z + m23) / (m32 * z + m33) with view z = -depth, solved for depth. Right for perspective, orthographic and every blend.
float getLinearDepth(float rawDepth, float2 projectionParams, float4 depthLinearization, float farClipDistance)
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

float getSurfaceHeight(int index, constant Params &p)
{
	float4 heights = p.surfaceHeights[index / 4];
	int component = index - (index / 4) * 4;
	float4 pick = float4(component == 0 ? 1.0 : 0.0, component == 1 ? 1.0 : 0.0, component == 2 ? 1.0 : 0.0, component == 3 ? 1.0 : 0.0);
	return dot(heights, pick);
}

// World Y of the simulated water surface at world X
float getSurfaceY(float worldX, constant Params &p)
{
	float t = saturate((worldX - p.surfaceRange.x) / max(p.surfaceRange.y - p.surfaceRange.x, 0.0001)) * 63.0;
	int i0 = int(floor(t));
	int i1 = min(i0 + 1, 63);
	return p.surfaceRange.w + mix(getSurfaceHeight(i0, p), getSurfaceHeight(i1, p), t - float(i0));
}

// ============================================================================
// MAIN
// ============================================================================

fragment float4 main_metal
(
	PS_INPUT inPs [[stage_in]],
	texture2d<float> sceneTexture       [[texture(0)]],
	texture2d<float> waterVolumeTexture [[texture(1)]],
	depth2d<float>   depthTexture       [[texture(2)]],
	sampler sceneSampler       [[sampler(0)]],
	sampler waterVolumeSampler [[sampler(1)]],
	sampler depthSampler       [[sampler(2)]],
	constant Params &p [[buffer(PARAMETER_SLOT)]]
)
{
	float2 uv = inPs.uv0;

	// Caustic projection (see CAUSTICS below), computed before any early out: the screen space derivatives need every pixel of the 2x2 quad.
	// The world position of the visible geometry is rebuilt with the real camera axes (the camera of the 2.5D view is tilted), its normal
	// comes from the derivatives. The caustics are projected onto the plane the geometry faces (triplanar): the pool floor gets the same
	// pattern as a wall or the front, instead of long rays (projected in X/Y, a floor stretched the pattern along Z) and a hard seam
	// where the floor meets a side wall of the pool.
	float3 causticRight = p.surfaceCameraRight;
	float3 causticUp = p.surfaceCameraUp;
	float3 causticForward = p.surfaceCameraForward;
	if (dot(causticForward, causticForward) < 0.25)
	{
		// No water surface sets the camera axes: a camera looking along -Z without rotation
		causticRight = float3(1.0, 0.0, 0.0);
		causticUp = float3(0.0, 1.0, 0.0);
		causticForward = float3(0.0, 0.0, -1.0);
	}
	float causticTanHalfFov = tan(p.fov * 0.5);
	float causticAspect = p.viewportSize.x / p.viewportSize.y;
	float causticDepth = getLinearDepth(depthTexture.sample(depthSampler, uv), p.projectionParams, p.depthLinearization, p.farClipDistance);
	float3 causticWorld = p.cameraPosition + (causticForward + causticRight * ((uv.x * 2.0 - 1.0) * causticTanHalfFov * causticAspect) + causticUp * ((1.0 - uv.y * 2.0) * causticTanHalfFov)) * causticDepth;
	float3 causticNormal = cross(dfdx(causticWorld), dfdy(causticWorld));
	float3 causticWeights = float3(0.0, 0.0, 1.0);
	if (dot(causticNormal, causticNormal) > 1e-12)
	{
		causticWeights = abs(normalize(causticNormal));
		causticWeights = causticWeights * causticWeights * causticWeights * causticWeights;
		causticWeights = causticWeights / max(causticWeights.x + causticWeights.y + causticWeights.z, 0.0001);
	}

	float3 sceneColour = sceneTexture.sample(sceneSampler, uv).rgb;

	// While a WaterSurface2DComponent drives the waterline, the mask is sampled unshifted and the surface clips it below.
	bool surfaceActive = p.surfaceParams.x > 0.5;

	// Animated waterline: the mask is looked up with a small vertical wave offset, so the volume's top edge waves
	// instead of showing the straight edge of the box. (Assumes uv.y = 0 at the top of the screen.)
	float surfaceWave = sin(uv.x * 38.0 + p.timeSeconds * 2.1) * 0.6 + sin(uv.x * 83.0 - p.timeSeconds * 3.3) * 0.4;
	float2 maskUv = float2(uv.x, uv.y + (surfaceActive ? 0.0 : surfaceWave * p.distortion * 0.6));

	float4 volume = waterVolumeTexture.sample(waterVolumeSampler, maskUv);

	// Waterfall rim: the left and right edge of a flowing volume bulges and wobbles chaotically instead of running down the straight edge
	// of the box. The mask is looked up a second time, shifted sideways by noise which falls down with the water (about +-18 pixels).
	// Only where flowing water is involved, so the sides of a still pool stay straight.
	float rimNoise = (valueNoise(float2(uv.x * 4.0, uv.y * 6.0 - p.timeSeconds * 2.2)) - 0.5) * 1.3
		+ (valueNoise(float2(uv.x * 11.0 + 7.0, uv.y * 19.0 - p.timeSeconds * 5.0)) - 0.5) * 0.7;
	float2 rimUv = maskUv + float2(rimNoise * 18.0 * p.viewportSize.z, 0.0);
	float4 rimVolume = waterVolumeTexture.sample(waterVolumeSampler, rimUv);
	bool flowingHere = volume.r > 0.5 && volume.r < 0.9995;
	bool flowingRim = rimVolume.r > 0.5 && rimVolume.r < 0.9995;
	// Where the foamy rim is looked up, follows the wobbling edge
	float2 edgeUv = uv;
	if (flowingHere || flowingRim)
	{
		volume = rimVolume;
		edgeUv = rimUv;
	}

	// Outside every water volume: scene untouched. Coherent over large screen areas, so this early out is cheap.
	if (volume.r < 0.5)
	{
		return float4(sceneColour, 1.0);
	}

	float intensity = volume.a;
	float frontDepth = volume.g * p.farClipDistance;
	float backDepth = volume.b * p.farClipDistance;

	float sceneDepth = getLinearDepth(depthTexture.sample(depthSampler, uv), p.projectionParams, p.depthLinearization, p.farClipDistance);

	float tanHalfFov = tan(p.fov * 0.5);
	float aspect = p.viewportSize.x / p.viewportSize.y;
	float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);

	// ------------------------------------------------------------------------
	// FLOW (waterfall) - decoded from the mask channel, 0 for still water. Streaks are anchored in world X/Y on the front of the
	// volume and scroll down with the flow speed. Assumes a camera looking along -Z (2.5D side view), like the caustics.
	// ------------------------------------------------------------------------
	float flowSpeed = saturate((1.0 - volume.r) / 0.4) * 20.0;
	float flowAmount = saturate(flowSpeed * 0.5);
	float2 flowXY = p.cameraPosition.xy + float2(ndc.x * tanHalfFov * aspect, ndc.y * tanHalfFov) * frontDepth;
	float flowScroll = p.timeSeconds * flowSpeed;
	float flowNoise1 = valueNoise(float2(flowXY.x * 2.5, (flowXY.y + flowScroll) * 0.18));
	float flowNoise2 = valueNoise(float2(flowXY.x * 6.0 + 13.0, (flowXY.y + flowScroll * 1.35) * 0.35));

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
		float3 rayDirection = p.surfaceCameraForward + p.surfaceCameraRight * (ndc.x * tanHalfFov * aspect) + p.surfaceCameraUp * (ndc.y * tanHalfFov);
		float entryDepth = -1000000.0;
		if (rayDirection.z < -0.00001)
		{
			entryDepth = max(entryDepth, (p.surfaceParams.y - p.cameraPosition.z) / rayDirection.z);
		}
		if (abs(rayDirection.x) > 0.00001)
		{
			entryDepth = max(entryDepth, ((rayDirection.x > 0.0 ? p.surfaceRange.x : p.surfaceRange.y) - p.cameraPosition.x) / rayDirection.x);
		}
		if (abs(rayDirection.y) > 0.00001)
		{
			entryDepth = max(entryDepth, ((rayDirection.y < 0.0 ? p.surfaceParams.z : p.surfaceRange.z) - p.cameraPosition.y) / rayDirection.y);
		}
		// Another volume than the one of the surface (it keeps the front depth of its mask) or a camera inside the box: the mask depth counts.
		float surfaceDepth = frontDepth;
		if (entryDepth > 0.0 && entryDepth > frontDepth - 0.5 && entryDepth < backDepth + 0.5)
		{
			surfaceDepth = entryDepth;
		}
		float3 frontWorld = p.cameraPosition + rayDirection * surfaceDepth;

		// The top face of the box, seen from above: the world position lies at the height of the box top (p.surfaceParams.z) and behind
		// the front (p.surfaceParams.y = front Z). It is water as a whole (the surface lies only the headroom below it, a comparison with the
		// waves there gave streaks), the WaterSurface2DComponent draws its textured top over it. The front and side faces get the waterline,
		// also beyond the X range of the surface (the side faces), there the height of the first or last column counts.
		bool onTopFace = frontWorld.y > p.surfaceParams.z - 0.05 && frontWorld.z < p.surfaceParams.y - 0.05;
		if (onTopFace)
		{
			topFaceDamp = 0.35;
		}
		if (!onTopFace && frontWorld.y >= p.surfaceRange.z - 0.05)
		{
			float worldPerPixel = max(2.0 * tanHalfFov * surfaceDepth * p.viewportSize.w, 0.00001);
			surfaceDistance = (getSurfaceY(frontWorld.x, p) - frontWorld.y) / worldPerPixel;
			if (surfaceDistance < 0.0)
			{
				return float4(sceneColour, 1.0);
			}
			surfaceInRange = 1.0;
		}
	}

	// Water between viewer and pixel: from the front of the volume to whatever comes first, the geometry or the back
	float thickness = clamp(min(sceneDepth, backDepth) - frontDepth, 0.0, p.farClipDistance);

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
	float wave1 = sin(uv.x * 15.0 + p.timeSeconds * 0.8) * cos(uv.y * 12.0 - p.timeSeconds * 0.6);
	float wave2 = cos(uv.x * 20.0 - p.timeSeconds * 0.7) * sin(uv.y * 18.0 + p.timeSeconds * 0.75);
	float wave3 = sin((uv.x + uv.y) * 25.0 + p.timeSeconds * 1.2);

	float2 offset = float2(wave1 * 0.5 + wave2 * 0.3 + wave3 * 0.2, wave2 * 0.5 + wave1 * 0.3 + wave3 * 0.2) * p.distortion * intensity;
	// Falling water: stronger sideways ripples that run down with the streaks
	offset.x += (flowNoise1 - 0.5) * p.distortion * 3.0 * intensity * flowAmount * (1.0 - 0.8 * bodyClarity);

	// Never pull colour from outside the water - that would smear the dry scene above the waterline into the water
	offset *= step(0.5, waterVolumeTexture.sample(waterVolumeSampler, uv + offset).r);
	// Never pull colour across a depth edge: the background would shine through a body in the water, and a body would leave a ghost
	// copy of itself on the background next to it
	float offsetDepth = getLinearDepth(depthTexture.sample(depthSampler, uv + offset), p.projectionParams, p.depthLinearization, p.farClipDistance);
	offset *= step(abs(offsetDepth - sceneDepth), 0.5 + sceneDepth * 0.01);
	// Same just below the simulated surface, the dry scene lies right above it
	offset *= saturate(surfaceDistance / 6.0);

	// Slight per channel refraction, like Distortion_ps
	float3 colour;
	colour.r = sceneTexture.sample(sceneSampler, uv + offset * 0.80).r;
	colour.g = sceneTexture.sample(sceneSampler, uv + offset * 0.90).g;
	colour.b = sceneTexture.sample(sceneSampler, uv + offset).b;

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
			caustic += causticWeights.x * getCaustic(causticWorld.zy, p.timeSeconds);
		}
		if (causticWeights.y > 0.02)
		{
			caustic += causticWeights.y * getCaustic(causticWorld.xz, p.timeSeconds);
		}
		if (causticWeights.z > 0.02)
		{
			caustic += causticWeights.z * getCaustic(causticWorld.xy, p.timeSeconds);
		}
	}
	// Light on the geometry, so it multiplies its colour (bright on sand, weak on dark rock), and it comes BEFORE absorption and fog:
	// the net lies on the floor and is dimmed by the water above it like everything else. Added after the fog it shone through at full
	// strength and the floor looked like dry sand with a white net on it.
	colour *= float3(1.0, 1.0, 1.0) + caustic * p.causticStrength * intensity * insideVolume * float3(1.0, 1.2, 1.35);

	// ------------------------------------------------------------------------
	// LIGHT ABSORPTION - red is absorbed first, blue travels furthest
	// ------------------------------------------------------------------------
	float3 transmitted = exp(-float3(0.4, 0.15, 0.05) * p.absorption * thickness);
	transmitted = max(transmitted, float3(0.1, 0.2, 0.4));
	colour *= mix(float3(1.0), transmitted, intensity * topFaceDamp);

	// ------------------------------------------------------------------------
	// FOG - by water thickness, not by camera distance
	// ------------------------------------------------------------------------
	float fogFactor = (1.0 - exp(-p.fogDensity * thickness)) * intensity * topFaceDamp;
	float3 fogColour = mix(p.waterTint, p.deepWaterTint, saturate(thickness / max(p.deepThickness, 0.001)));
	colour = mix(colour, fogColour, fogFactor);

	// ------------------------------------------------------------------------
	// WATERFALL STREAKS AND EDGES - only for flowing volumes. Long bright streaks that fall down, and a foamy rim where the
	// water ends left or right.
	// ------------------------------------------------------------------------
	if (flowAmount > 0.0)
	{
		float streak = pow(flowNoise1, 3.0) * 0.9 + pow(flowNoise2, 4.0) * 0.7;
		colour = mix(colour, float3(0.85, 0.95, 1.0), saturate(streak * 0.6) * 0.8 * intensity * flowAmount * (1.0 - 0.7 * bodyClarity));

		float edgeOffset = 6.0 * p.viewportSize.z;
		float waterLeft = step(0.5, waterVolumeTexture.sample(waterVolumeSampler, edgeUv - float2(edgeOffset, 0.0)).r);
		float waterRight = step(0.5, waterVolumeTexture.sample(waterVolumeSampler, edgeUv + float2(edgeOffset, 0.0)).r);
		float edge = 1.0 - waterLeft * waterRight;
		colour = mix(colour, float3(0.9, 0.97, 1.0), edge * (0.35 + 0.3 * flowNoise2) * intensity * flowAmount);
	}

	// ------------------------------------------------------------------------
	// WATERLINE - thin highlight where the pixel a few texels above is no longer water, or along the simulated surface
	// ------------------------------------------------------------------------
	float waterAbove = step(0.5, waterVolumeTexture.sample(waterVolumeSampler, maskUv - float2(0.0, 2.0 * p.viewportSize.w)).r);
	float surfaceLine = 1.0 - smoothstep(0.0, 3.0, surfaceDistance);
	float waterLine = mix(1.0 - waterAbove, surfaceLine, surfaceInRange);
	colour += waterLine * p.surfaceLineStrength * intensity * float3(0.8, 0.95, 1.0);

	return float4(colour, 1.0);
}
