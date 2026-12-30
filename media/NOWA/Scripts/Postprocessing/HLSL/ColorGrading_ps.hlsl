Texture2D RT					: register(t0);
Texture2D LutTex				: register(t1);
SamplerState samplerState		: register(s0);
SamplerState lutSamplerState	: register(s1);

// Look up table strip: size * size x size pixels. Blue picks the tile (left to right), red goes right inside a tile, green goes down.
// Two bilinear samples (the neighbouring blue tiles) mixed by the blue fraction. SampleLevel: the coordinates come from the colour,
// so there are no useful derivatives for a mipmap level.
float3 sampleLut(float3 x, float lutSize)
{
	x = saturate(x);
	float blue = x.b * (lutSize - 1.0);
	float blue0 = floor(blue);
	float blue1 = min(blue0 + 1.0, lutSize - 1.0);
	float blueFraction = blue - blue0;

	float u = (x.r * (lutSize - 1.0) + 0.5) / (lutSize * lutSize);
	float v = (x.g * (lutSize - 1.0) + 0.5) / lutSize;

	float3 colour0 = LutTex.SampleLevel(lutSamplerState, float2(u + blue0 / lutSize, v), 0).rgb;
	float3 colour1 = LutTex.SampleLevel(lutSamplerState, float2(u + blue1 / lutSize, v), 0).rgb;
	return lerp(colour0, colour1, blueFraction);
}

float4 main
(
	float2 uv0 : TEXCOORD0,
	uniform float exposure,
	uniform float3 colorBalance,
	uniform float contrast,
	uniform float saturation,
	uniform float3 shadowTint,
	uniform float3 highlightTint,
	uniform float lutStrength,
	uniform float lutSize,
	uniform float vignetteStrength,
	uniform float vignetteSoftness
) : SV_Target
{
	float4 source = RT.Sample(samplerState, uv0);

	// Exposure and white balance
	float3 colour = max(source.rgb, 0.0) * exposure * colorBalance;

	// Contrast around mid grey (0.18), in log space so that it also works for HDR colours above 1
	colour = 0.18 * pow(max(colour, 0.00001) / 0.18, contrast);

	// Saturation
	float luminance = dot(colour, float3(0.2126, 0.7152, 0.0722));
	colour = max(luminance + (colour - luminance) * saturation, 0.0);

	// Split toning: 0 in the dark, 0.5 at mid grey, towards 1 in the light
	float lightWeight = luminance / (luminance + 0.18);
	colour *= lerp(shadowTint, highlightTint, lightWeight);

	// Look up table on the compressed colour c / (1 + c), expanded again afterwards (a neutral LUT changes nothing)
	if (lutStrength > 0.0)
	{
		float3 compressed = colour / (1.0 + colour);
		compressed = lerp(compressed, sampleLut(compressed, lutSize), lutStrength);
		compressed = min(compressed, 0.9995);
		colour = compressed / (1.0 - compressed);
	}

	// Vignette: distance 0 in the centre, 1 in the corners
	float distanceToCentre = length((uv0 - 0.5) * 1.41421356);
	colour *= 1.0 - vignetteStrength * smoothstep(1.0 - vignetteSoftness, 1.0, distanceToCentre);

	return float4(colour, source.a);
}
