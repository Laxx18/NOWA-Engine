#include <metal_stdlib>
using namespace metal;

struct PS_INPUT
{
	float2 uv0;
};

struct Params
{
	float exposure;
	float3 colorBalance;
	float contrast;
	float saturation;
	float3 shadowTint;
	float3 highlightTint;
	float lutStrength;
	float lutSize;
	float vignetteStrength;
	float vignetteSoftness;
};

// Look up table strip: size * size x size pixels. Blue picks the tile (left to right), red goes right inside a tile, green goes down.
// Two bilinear samples (the neighbouring blue tiles) mixed by the blue fraction, always mipmap level 0.
static float3 sampleLut(float3 x, float lutSize, texture2d<float> lutTex, sampler lutSamplerState)
{
	x = saturate(x);
	float blue = x.b * (lutSize - 1.0);
	float blue0 = floor(blue);
	float blue1 = min(blue0 + 1.0, lutSize - 1.0);
	float blueFraction = blue - blue0;

	float u = (x.r * (lutSize - 1.0) + 0.5) / (lutSize * lutSize);
	float v = (x.g * (lutSize - 1.0) + 0.5) / lutSize;

	float3 colour0 = lutTex.sample(lutSamplerState, float2(u + blue0 / lutSize, v), level(0)).rgb;
	float3 colour1 = lutTex.sample(lutSamplerState, float2(u + blue1 / lutSize, v), level(0)).rgb;
	return mix(colour0, colour1, blueFraction);
}

fragment float4 main_metal
(
	PS_INPUT inPs [[stage_in]],
	texture2d<float>	RT					[[texture(0)]],
	texture2d<float>	LutTex				[[texture(1)]],
	sampler				samplerState		[[sampler(0)]],
	sampler				lutSamplerState		[[sampler(1)]],

	constant Params &p [[buffer(PARAMETER_SLOT)]]
)
{
	float4 source = RT.sample(samplerState, inPs.uv0);

	// Exposure and white balance
	float3 colour = max(source.rgb, float3(0.0)) * p.exposure * p.colorBalance;

	// Contrast around mid grey (0.18), in log space so that it also works for HDR colours above 1
	colour = 0.18 * pow(max(colour, float3(0.00001)) / 0.18, float3(p.contrast));

	// Saturation
	float luminance = dot(colour, float3(0.2126, 0.7152, 0.0722));
	colour = max(float3(luminance) + (colour - float3(luminance)) * p.saturation, float3(0.0));

	// Split toning: 0 in the dark, 0.5 at mid grey, towards 1 in the light
	float lightWeight = luminance / (luminance + 0.18);
	colour *= mix(p.shadowTint, p.highlightTint, lightWeight);

	// Look up table on the compressed colour c / (1 + c), expanded again afterwards (a neutral LUT changes nothing)
	if (p.lutStrength > 0.0)
	{
		float3 compressed = colour / (float3(1.0) + colour);
		compressed = mix(compressed, sampleLut(compressed, p.lutSize, LutTex, lutSamplerState), p.lutStrength);
		compressed = min(compressed, float3(0.9995));
		colour = compressed / (float3(1.0) - compressed);
	}

	// Vignette: distance 0 in the centre, 1 in the corners
	float distanceToCentre = length((inPs.uv0 - 0.5) * 1.41421356);
	colour *= 1.0 - p.vignetteStrength * smoothstep(1.0 - p.vignetteSoftness, 1.0, distanceToCentre);

	return float4(colour, source.a);
}
