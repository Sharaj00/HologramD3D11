// SMAA 1x. The reference weight and neighborhood passes operate on linear RGBA.
cbuffer Metrics : register(b4) { float4 metrics; };
#define SMAA_RT_METRICS metrics
#define SMAA_PRESET_HIGH 1
#define SMAA_HLSL_4 1
#include "../vendor/smaa/SMAA.hlsl"

Texture2D source : register(t8);
Texture2D area : register(t11);
Texture2D search : register(t12);
Texture2D weights : register(t13);

float contrast(float4 a, float4 b)
{
    float4 delta = abs(sqrt(saturate(a)) - sqrt(saturate(b)));
    return max(max(delta.r, delta.g), max(delta.b, delta.a));
}

float2 psSmaaEdge(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float4 offset[3];
    SMAAEdgeDetectionVS(uv, offset);
    float4 c = source.SampleLevel(LinearSampler, uv, 0);
    float4 l = source.SampleLevel(LinearSampler, offset[0].xy, 0);
    float4 t = source.SampleLevel(LinearSampler, offset[0].zw, 0);
    float2 delta = float2(contrast(c, l), contrast(c, t));
    float2 edges = step(SMAA_THRESHOLD, delta);
    if (!any(edges)) return 0;
    float largest = max(delta.x, delta.y);
    largest = max(largest, contrast(c, source.SampleLevel(LinearSampler, offset[1].xy, 0)));
    largest = max(largest, contrast(c, source.SampleLevel(LinearSampler, offset[1].zw, 0)));
    largest = max(largest, contrast(l, source.SampleLevel(LinearSampler, offset[2].xy, 0)));
    largest = max(largest, contrast(t, source.SampleLevel(LinearSampler, offset[2].zw, 0)));
    return edges * step(largest, SMAA_LOCAL_CONTRAST_ADAPTATION_FACTOR * delta);
}

float4 psSmaaWeight(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float4 offset[3];
    float2 pixel;
    SMAABlendingWeightCalculationVS(uv, pixel, offset);
    return SMAABlendingWeightCalculationPS(uv, pixel, offset, source, area, search, 0);
}

float4 psSmaaBlend(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float4 offset;
    SMAANeighborhoodBlendingVS(uv, offset);
    return SMAANeighborhoodBlendingPS(uv, offset, source, weights);
}
