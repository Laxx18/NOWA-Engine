//-------------------------------
// Temporal accumulation of the half-resolution clouds (CloudsComponent, see CloudsCompositorNode.compositor)
//
// The march renders the clouds at half resolution with a march start that changes every frame. This pass reprojects the result of
// the last frame (cloudsHistory) to the current camera and blends it with the current frame, which averages the jitter over
// several frames (fewer march steps look smooth, less flicker on the Steam Deck).
//
//   reprojection  the cloud point of this pixel (ray direction * transmittance weighted cloud distance, camera relative) is
//                 transformed with cloudReprojection = last projection * last view rotation * translation (camera - last camera).
//                 Camera relative: no precision loss at large world coordinates.
//   clamp         the history is clamped to the min/max of the current 3x3 neighbourhood, so drifting clouds or objects that
//                 moved do not leave ghosts.
//   blend         cloudTemporalBlend (Temporal Blend attribute) = share of the history, 0 = no accumulation.
//                 cloudHistoryValid = 0 on the first frame and after a camera jump (history not usable).
//
//   texture unit 0 - cloudsCurrent  (rgb = cloud light, a = transmittance)
//   texture unit 1 - cloudsDistance (transmittance weighted cloud distance, 1e6 = no cloud)
//   texture unit 2 - cloudsHistory  (resolved clouds of the last frame)
//-------------------------------

Texture2D<float4> CurrentTex : register(t0);
Texture2D<float> DistanceTex : register(t1);
Texture2D<float4> HistoryTex : register(t2);

SamplerState samplerHistory : register(s2);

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
    uniform float3   cameraPosition,
    uniform float4x4 cloudReprojection,
    uniform float    cloudTemporalBlend,
    uniform float    cloudHistoryValid
) : SV_Target
{
    int2 pixel = int2(gl_FragCoord.xy);
    uint width;
    uint height;
    CurrentTex.GetDimensions(width, height);
    int2 maxPixel = int2(width, height) - int2(1, 1);

    float4 current = CurrentTex.Load(int3(pixel, 0));
    if (cloudTemporalBlend <= 0.0f || cloudHistoryValid < 0.5f)
    {
        return current;
    }

    // Colour range of the current 3x3 neighbourhood
    float4 minColour = current;
    float4 maxColour = current;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float4 neighbour = CurrentTex.Load(int3(clamp(pixel + int2(x, y), int2(0, 0), maxPixel), 0));
            minColour = min(minColour, neighbour);
            maxColour = max(maxColour, neighbour);
        }
    }

    // Camera relative cloud point of this pixel, into the last frame
    float cloudDistance = DistanceTex.Load(int3(pixel, 0)).x;
    float3 rayDir = normalize(getWorldPos(inPs.uv0, 0.5f, invViewProjRot));
    float4 previousClip = mul(cloudReprojection, float4(rayDir * cloudDistance, 1.0f));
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

    float4 history = HistoryTex.SampleLevel(samplerHistory, previousUv, 0);
    history = clamp(history, minColour, maxColour);

    return lerp(current, history, saturate(cloudTemporalBlend));
}
