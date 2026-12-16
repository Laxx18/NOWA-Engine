//-------------------------------
// Puts the half-resolution clouds (CloudsComponent) onto the full-resolution scene, see CloudsComposite_ps.hlsl for the description.
// MSAA=1 (material Postprocess/CloudsCompositeMsaa): the depth buffer is a multisampled texture, sample 0 is read.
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
    texture2d<float> RT [[texture(0)]],
    texture2d<float> CloudsTex [[texture(1)]],
    texture2d<float> DistanceTex [[texture(2)]],
#if MSAA
    texture2d_ms<float> DepthTex [[texture(3)]],
#else
    texture2d<float> DepthTex [[texture(3)]],
#endif
    sampler samplerScene [[sampler(0)]],
    sampler samplerClouds [[sampler(1)]],
    constant Params &params [[buffer(PARAMETER_SLOT)]]
)
{
    float3 sceneColor = RT.sample(samplerScene, inPs.uv0).rgb;

    uint2 pixel = uint2(gl_FragCoord.xy);
    float rawDepth = DepthTex.read(pixel, 0).x;
    bool isSky = rawDepth <= 0.000001f || rawDepth >= 0.999999f;
    if (false == isSky)
    {
        float surfaceDistance = length(getWorldPos(inPs.uv0, rawDepth, params.invViewProjRot));
        float cloudDistance = DistanceTex.read(pixel / 2u, 0).x;
        if (surfaceDistance < cloudDistance * 0.98f)
        {
            return float4(sceneColor, 1.0f);
        }
    }

    float4 clouds = CloudsTex.sample(samplerClouds, inPs.uv0, level(0.0f));
    return float4(sceneColor * clouds.a + clouds.rgb, 1.0f);
}
