//-------------------------------
// Puts the half-resolution clouds (CloudsComponent, see CloudsCompositorNode.compositor) onto the full-resolution scene.
//
//   result = scene * transmittance + cloud light, the clouds are sampled bilinear.
//   Depth test: the march used the farthest of its 2x2 depth pixels. A pixel whose own surface is closer than the cloud distance of
//   its half-resolution pixel (e.g. a mountain edge in front of clouds in the sky) gets no clouds, so there is no cloud halo.
//
//   texture unit 0 - scene colour (rt_input)
//   texture unit 1 - cloudsResolved (rgb = cloud light, a = transmittance), half resolution
//   texture unit 2 - cloudsDistance (transmittance weighted cloud distance, 1e6 = no cloud), half resolution
//   texture unit 3 - depth buffer, full resolution (MSAA=1: multisampled, sample 0)
//-------------------------------

Texture2D<float4> RT : register(t0);
Texture2D<float4> CloudsTex : register(t1);
Texture2D<float> DistanceTex : register(t2);
#if MSAA
Texture2DMS<float> DepthTex : register(t3);
#else
Texture2D<float> DepthTex : register(t3);
#endif

SamplerState samplerScene : register(s0);
SamplerState samplerClouds : register(s1);

struct PS_INPUT
{
    float2 uv0 : TEXCOORD0;
};

static float3 getWorldPos(float2 uv, float rawDepth, float4x4 invViewProjMatrix)
{
    float4 ndcPos = float4(uv.x * 2.0f - 1.0f, (1.0f - uv.y) * 2.0f - 1.0f, rawDepth, 1.0f);
    float4 worldPos = mul(invViewProjMatrix, ndcPos);
    return worldPos.xyz / worldPos.w;
}

float4 main
(
    PS_INPUT inPs,
    float4 gl_FragCoord : SV_Position,

    uniform float4x4 invViewProjMatrix,
    uniform float4x4 invViewProjRot,     // inverse of projection * view rotation: camera-relative positions, no precision loss far from the origin
    uniform float3   cameraPosition
) : SV_Target
{
    float3 sceneColor = RT.Sample(samplerScene, inPs.uv0).rgb;

    int2 pixel = int2(gl_FragCoord.xy);
#if MSAA
    float rawDepth = DepthTex.Load(pixel, 0).x;
#else
    float rawDepth = DepthTex.Load(int3(pixel, 0)).x;
#endif
    const bool isSky = rawDepth <= 0.000001f || rawDepth >= 0.999999f;
    if (false == isSky)
    {
        float surfaceDistance = length(getWorldPos(inPs.uv0, rawDepth, invViewProjRot));
        float cloudDistance = DistanceTex.Load(int3(pixel / 2, 0)).x;
        if (surfaceDistance < cloudDistance * 0.98f)
        {
            return float4(sceneColor, 1.0f);
        }
    }

    float4 clouds = CloudsTex.SampleLevel(samplerClouds, inPs.uv0, 0);
    return float4(sceneColor * clouds.a + clouds.rgb, 1.0f);
}
