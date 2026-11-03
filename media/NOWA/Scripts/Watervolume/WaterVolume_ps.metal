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

// Same depth linearization as SSAO / underwater: projectionParams.y was divided by farClipDistance on the C++ side
float getLinearDepth(float rawDepth, float2 projectionParams, float farClipDistance)
{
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

	float sceneDepth = getLinearDepth(depthTexture.sample(depthSampler, uv), p.projectionParams, p.farClipDistance);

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
	if (surfaceActive)
	{
		float3 frontWorld = p.cameraPosition + (p.surfaceCameraForward + p.surfaceCameraRight * (ndc.x * tanHalfFov * aspect) + p.surfaceCameraUp * (ndc.y * tanHalfFov)) * frontDepth;

		// The top of the box, seen from above (the camera looks down a little): there the world position lies behind the front of the
		// volume (p.surfaceParams.y = front Z). Its height is the same everywhere, so the comparison with the surface gave a flickering mix of
		// dry and bright waterline pixels (streaks). The top is water up to the resting level and never gets the waterline, the surface
		// itself (WaterSurface2DComponent) draws its own top.
		bool onTopFace = frontWorld.z < p.surfaceParams.y - 0.1;
		if (onTopFace && frontWorld.y > p.surfaceRange.w + 0.05)
		{
			return float4(sceneColour, 1.0);
		}

		if (!onTopFace && frontWorld.x >= p.surfaceRange.x && frontWorld.x <= p.surfaceRange.y && frontWorld.y >= p.surfaceRange.z - 0.05)
		{
			float worldPerPixel = max(2.0 * tanHalfFov * frontDepth * p.viewportSize.w, 0.00001);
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
	float bodyClarity = (1.0 - saturate((sceneDepth - frontDepth - 1.5) / 1.5)) * step(sceneDepth, backDepth);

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
	float offsetDepth = getLinearDepth(depthTexture.sample(depthSampler, uv + offset), p.projectionParams, p.farClipDistance);
	offset *= step(abs(offsetDepth - sceneDepth), 0.5 + sceneDepth * 0.01);
	// Same just below the simulated surface, the dry scene lies right above it
	offset *= saturate(surfaceDistance / 6.0);

	// Slight per channel refraction, like Distortion_ps
	float3 colour;
	colour.r = sceneTexture.sample(sceneSampler, uv + offset * 0.80).r;
	colour.g = sceneTexture.sample(sceneSampler, uv + offset * 0.90).g;
	colour.b = sceneTexture.sample(sceneSampler, uv + offset).b;

	// ------------------------------------------------------------------------
	// LIGHT ABSORPTION - red is absorbed first, blue travels furthest
	// ------------------------------------------------------------------------
	float3 transmitted = exp(-float3(0.4, 0.15, 0.05) * p.absorption * thickness);
	transmitted = max(transmitted, float3(0.1, 0.2, 0.4));
	colour *= mix(float3(1.0), transmitted, intensity);

	// ------------------------------------------------------------------------
	// FOG - by water thickness, not by camera distance
	// ------------------------------------------------------------------------
	float fogFactor = (1.0 - exp(-p.fogDensity * thickness)) * intensity;
	float3 fogColour = mix(p.waterTint, p.deepWaterTint, saturate(thickness / max(p.deepThickness, 0.001)));
	colour = mix(colour, fogColour, fogFactor);

	// ------------------------------------------------------------------------
	// CAUSTICS - only on geometry INSIDE the volume (not on the background seen through it), anchored in world X/Y so they
	// do not slide along when the camera scrolls. World X/Y reconstruction assumes a camera looking along -Z without
	// rotation (2.5D side view).
	// ------------------------------------------------------------------------
	float insideVolume = step(sceneDepth, backDepth);
	float2 worldXY = p.cameraPosition.xy + float2((uv.x * 2.0 - 1.0) * tanHalfFov * aspect, (1.0 - uv.y * 2.0) * tanHalfFov) * sceneDepth;

	float2 causticUv = worldXY * 1.5;
	float c1 = valueNoise(causticUv + float2(p.timeSeconds * 0.35, p.timeSeconds * 0.25));
	float c2 = valueNoise(causticUv * 1.3 - float2(p.timeSeconds * 0.30, -p.timeSeconds * 0.40));
	float caustic = pow((c1 + c2) * 0.5, 3.0) * 4.0;
	colour += caustic * p.causticStrength * intensity * insideVolume * float3(0.5, 0.7, 0.9);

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
