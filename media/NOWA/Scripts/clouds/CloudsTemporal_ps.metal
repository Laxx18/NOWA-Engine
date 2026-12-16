//-------------------------------
// Temporal accumulation of the half-resolution clouds (CloudsComponent), see CloudsTemporal_ps.hlsl for the description.
//-------------------------------

#include <metal_stdlib>
using namespace metal;

struct PS_INPUT
{
    float2 uv0;
};

struct Params
{
    float4x4 invViewProjMatrix;
    float4x4 invViewProjRot;   // inverse of projection * view rotation: camera-relative positions
    float3   cameraPosition;
    float4x4 cloudReprojection;
    float    cloudTemporalBlend;
    float    cloudHistoryValid;
};

static float3 getWorldPos(float2 uv, float rawDepth, float4x4 invViewProjMatrix)
{
    float4 ndcPos = float4(uv.x * 2.0f - 1.0f, (1.0f - uv.y) * 2.0f - 1.0f, rawDepth, 1.0f);
    float4 worldPos = invViewProjMatrix * ndcPos;
    return worldPos.xyz / worldPos.w;
}

fragment float4 main_metal
(
    PS_INPUT inPs [[stage_in]],
    float4 gl_FragCoord [[position]],
    texture2d<float> CurrentTex [[texture(0)]],
    texture2d<float> DistanceTex [[texture(1)]],
    texture2d<float> HistoryTex [[texture(2)]],
    sampler samplerHistory [[sampler(2)]],
    constant Params &params [[buffer(PARAMETER_SLOT)]]
)
{
    int2 pixel = int2(gl_FragCoord.xy);
    int2 maxPixel = int2(CurrentTex.get_width(), CurrentTex.get_height()) - int2(1, 1);

    float4 current = CurrentTex.read(uint2(pixel), 0);
    if (params.cloudTemporalBlend <= 0.0f || params.cloudHistoryValid < 0.5f)
    {
        return current;
    }

    // Colour range of the current 3x3 neighbourhood
    float4 minColour = current;
    float4 maxColour = current;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            float4 neighbour = CurrentTex.read(uint2(clamp(pixel + int2(x, y), int2(0, 0), maxPixel)), 0);
            minColour = min(minColour, neighbour);
            maxColour = max(maxColour, neighbour);
        }
    }

    // Camera relative cloud point of this pixel, into the last frame
    float cloudDistance = DistanceTex.read(uint2(pixel), 0).x;
    float3 rayDir = normalize(getWorldPos(inPs.uv0, 0.5f, params.invViewProjRot));
    float4 previousClip = params.cloudReprojection * float4(rayDir * cloudDistance, 1.0f);
    if (previousClip.w <= 0.0001f)
    {
        return current;
    }
    float2 previousNdc = previousClip.xy / previousClip.w;
    float2 previousUv = float2(previousNdc.x * 0.5f + 0.5f, 0.5f - previousNdc.y * 0.5f);
    if (any(previousUv < float2(0.0f, 0.0f)) || any(previousUv > float2(1.0f, 1.0f)))
    {
        return current;
    }

    float4 history = HistoryTex.sample(samplerHistory, previousUv, level(0.0f));
    history = clamp(history, minColour, maxColour);

    return mix(current, history, saturate(params.cloudTemporalBlend));
}
