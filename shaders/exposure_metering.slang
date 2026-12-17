// Share the postprocess set. Read the resolved HDR scene before Bloom and grading.
[[vk::binding(0, 0)]] Sampler2D hdrScene;
[[vk::binding(5, 0)]] RWStructuredBuffer<float2> partials;

static const uint groupSize = 128;
groupshared float2 sums[groupSize];

[shader("compute")]
[numthreads(groupSize, 1, 1)]
void computeMain(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint width, height, levels, groupCount, stride;
    hdrScene.GetDimensions(0, width, height, levels);
    partials.GetDimensions(groupCount, stride);

    // Each group covers rows spaced groupCount apart. Count valid pixels separately
    // so the cleared background and partial rows do not bias the geometric mean.
    float2 sum = 0.0;
    for (uint y = group.x; y < height; y += groupCount)
    {
        for (uint x = lane; x < width; x += groupSize)
        {
            const float3 rgb = hdrScene.Load(int3(x, y, 0)).rgb;
            const float luminance = dot(rgb, float3(0.2126, 0.7152, 0.0722));
            if (luminance > 0.0 && isfinite(luminance))
                sum += float2(log2(luminance), 1.0);
        }
    }

    sums[lane] = sum;
    for (uint step = groupSize / 2; step > 0; step >>= 1)
    {
        GroupMemoryBarrierWithGroupSync();
        if (lane < step)
            sums[lane] += sums[lane + step];
    }
    if (lane == 0)
        partials[group.x] = sums[0];
}
