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

// Same depth linearization as SSAO / underwater: projectionParams.y was divided by farClipDistance on the C++ side
float getLinearDepth(float rawDepth)
{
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
	if (surfaceActive)
	{
		float3 frontWorld = cameraPosition + (surfaceCameraForward + surfaceCameraRight * (ndc.x * tanHalfFov * aspect) + surfaceCameraUp * (ndc.y * tanHalfFov)) * frontDepth;

		// The top of the box, seen from above (the camera looks down a little): there the world position lies behind the front of the
		// volume (surfaceParams.y = front Z). Its height is the same everywhere, so the comparison with the surface gave a flickering mix of
		// dry and bright waterline pixels (streaks). The top is water up to the resting level and never gets the waterline, the surface
		// itself (WaterSurface2DComponent) draws its own top.
		bool onTopFace = frontWorld.z < surfaceParams.y - 0.1f;
		if (onTopFace && frontWorld.y > surfaceRange.w + 0.05f)
		{
			return float4(sceneColour, 1.0f);
		}

		if (false == onTopFace && frontWorld.x >= surfaceRange.x && frontWorld.x <= surfaceRange.y && frontWorld.y >= surfaceRange.z - 0.05f)
		{
			float worldPerPixel = max(2.0f * tanHalfFov * frontDepth * viewportSize.w, 0.00001f);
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
	float bodyClarity = (1.0f - saturate((sceneDepth - frontDepth - 1.5f) / 1.5f)) * step(sceneDepth, backDepth);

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
	// LIGHT ABSORPTION - red is absorbed first, blue travels furthest
	// ------------------------------------------------------------------------
	float3 transmitted = exp(-float3(0.4f, 0.15f, 0.05f) * absorption * thickness);
	transmitted = max(transmitted, float3(0.1f, 0.2f, 0.4f));
	colour *= lerp(float3(1.0f, 1.0f, 1.0f), transmitted, intensity);

	// ------------------------------------------------------------------------
	// FOG - by water thickness, not by camera distance
	// ------------------------------------------------------------------------
	float fogFactor = (1.0f - exp(-fogDensity * thickness)) * intensity;
	float3 fogColour = lerp(waterTint, deepWaterTint, saturate(thickness / max(deepThickness, 0.001f)));
	colour = lerp(colour, fogColour, fogFactor);

	// ------------------------------------------------------------------------
	// CAUSTICS - only on geometry INSIDE the volume (not on the background seen through it), anchored in world X/Y so they
	// do not slide along when the camera scrolls. World X/Y reconstruction assumes a camera looking along -Z without
	// rotation (2.5D side view).
	// ------------------------------------------------------------------------
	float insideVolume = step(sceneDepth, backDepth);
	float2 worldXY = cameraPosition.xy + float2((uv.x * 2.0f - 1.0f) * tanHalfFov * aspect, (1.0f - uv.y * 2.0f) * tanHalfFov) * sceneDepth;

	float2 causticUv = worldXY * 1.5f;
	float c1 = valueNoise(causticUv + float2(timeSeconds * 0.35f, timeSeconds * 0.25f));
	float c2 = valueNoise(causticUv * 1.3f - float2(timeSeconds * 0.30f, -timeSeconds * 0.40f));
	float caustic = pow((c1 + c2) * 0.5f, 3.0f) * 4.0f;
	colour += caustic * causticStrength * intensity * insideVolume * float3(0.5f, 0.7f, 0.9f);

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
