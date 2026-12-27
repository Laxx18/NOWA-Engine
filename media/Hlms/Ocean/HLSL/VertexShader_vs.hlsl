@insertpiece( SetCrossPlatformSettings )
@insertpiece( SetCompatibilityLayer )

struct VS_INPUT
{
	uint vertexId	: SV_VertexID;
	uint drawId		: DRAWID;
	@property( ocean_river )
		// River ribbon (NOWA::RiverOcean): position, flow data, normal + bank distance
		float4 vertex	: POSITION;
		float4 uv0		: TEXCOORD0;
		float4 uv1		: TEXCOORD1;
	@end
	@insertpiece( custom_vs_attributes )
};

@property( ocean_river )
	#define riverVertex input.vertex
	#define riverUv0 input.uv0
	#define riverUv1 input.uv1
@end

struct PS_INPUT
{
	@insertpiece( Ocean_VStoPS_block )
	float4 gl_Position: SV_Position;

	@pdiv( full_pso_clip_distances, hlms_pso_clip_distances, 4 )
	@pmod( partial_pso_clip_distances, hlms_pso_clip_distances, 4 )
	@foreach( full_pso_clip_distances, n )
		float4 gl_ClipDistance@n : SV_ClipDistance@n;
	@end
	@property( partial_pso_clip_distances )
		float@value( partial_pso_clip_distances ) gl_ClipDistance@value( full_pso_clip_distances ) : SV_ClipDistance@value( full_pso_clip_distances );
	@end
};

@insertpiece( DefaultOceanHeaderVS )
@insertpiece( custom_vs_uniformDeclaration )

// START UNIFORM DECLARATION
Texture3D terrainData : register(t@value(terrainData));
Texture2D blendMap    : register(t@value(blendMap));
@property( ocean_shore_map )
Texture2D shoreMap    : register(t@value(shoreMap));
@end
// END UNIFORM DECLARATION

// Samplers
SamplerState samplerState@value(terrainData) : register(s@value(terrainData));
SamplerState samplerState@value(blendMap)    : register(s@value(blendMap));
@property( ocean_shore_map )
SamplerState samplerState@value(shoreMap)    : register(s@value(shoreMap));
@end

PS_INPUT main( VS_INPUT input )
{
	PS_INPUT outVs;

	@insertpiece( custom_vs_preExecution )
	@insertpiece( DefaultOceanBodyVS )
	@insertpiece( custom_vs_posExecution )

	return outVs;
}