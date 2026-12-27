//#include "SyntaxHighlightingMisc.h"

@insertpiece( SetCrossPlatformSettings )
@insertpiece( SetCompatibilityLayer )

struct VS_INPUT
{
@property( !iOS )
	ushort drawId	[[attribute(15)]];
@end
@property( ocean_river )
	// River ribbon (NOWA::RiverOcean): position, flow data, normal + bank distance
	float4 position	[[attribute(VES_POSITION)]];
	float4 uv0		[[attribute(VES_TEXTURE_COORDINATES0)]];
	float4 uv1		[[attribute(VES_TEXTURE_COORDINATES1)]];
@end
	@insertpiece( custom_vs_attributes )
};

@property( ocean_river )
	#define riverVertex input.position
	#define riverUv0 input.uv0
	#define riverUv1 input.uv1
@end

struct PS_INPUT
{
	@insertpiece( Ocean_VStoPS_block )
	float4 gl_Position [[position]];
	@foreach( hlms_pso_clip_distances, n )
		float gl_ClipDistance [[clip_distance]] [@value( hlms_pso_clip_distances )];
	@end
};

@insertpiece( DefaultOceanHeaderVS )

vertex PS_INPUT main_metal
(
	VS_INPUT input [[stage_in]]
	, uint inVs_vertexId	[[vertex_id]]
	@property( iOS )
		, ushort instanceId [[instance_id]]
		, constant ushort &baseInstance [[buffer(15)]]
	@end
	// START UNIFORM DECLARATION
	@insertpiece( PassDecl )
	@insertpiece( OceanInstanceDecl )
	@property( hlms_shadowcaster )
		@insertpiece( MaterialDecl )
	@end
	@insertpiece( AtmosphereNprSkyDecl )
	, texture3d<midf, access::sample> terrainData [[texture(@value(terrainData))]]
	, texture2d<midf, access::sample> blendMap [[texture(@value(blendMap))]]
	, sampler terrainDataSampler [[sampler(@value(terrainData))]]
	, sampler blendMapSampler [[sampler(@value(blendMap))]]
	@property( ocean_shore_map )
		, texture2d<midf, access::sample> shoreMap [[texture(@value(shoreMap))]]
		, sampler samplerState@value(shoreMap) [[sampler(@value(shoreMap))]]
	@end
	@insertpiece( custom_vs_uniformDeclaration )
	// END UNIFORM DECLARATION
)
{
	PS_INPUT outVs;

	@insertpiece( custom_vs_preExecution )
	@insertpiece( DefaultOceanBodyVS )
	@insertpiece( custom_vs_posExecution )

	return outVs;
}