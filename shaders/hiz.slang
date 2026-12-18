#include "fullscreen.slang"

[[vk::binding(0, 0)]] Sampler2D cameraDepth;

// Reversed Z: the largest depth is the nearest surface. Keep partial edge tiles.
[shader("fragment")]
float fragmentMain(VertexOutput input) : SV_Target0
{
    uint width, height, levels;
    cameraDepth.GetDimensions(0, width, height, levels);
    const uint2 size = uint2(width, height);
    const uint2 base = uint2(input.position.xy) * HIZ_TILE_SIZE;
    float4 nearest = 0.0;
    [ForceUnroll]
    for (uint y = 0; y < HIZ_TILE_SIZE; y += 2)
    {
        [ForceUnroll]
        for (uint x = 0; x < HIZ_TILE_SIZE; x += 2)
        {
            // Gather the four texels around their shared corner without filtering.
            const uint2 corner = min(base + uint2(x, y) + 1, size - 1);
            nearest = max(nearest, cameraDepth.GatherRed(float2(corner) / float2(size)));
        }
    }
    return max(max(nearest.x, nearest.y), max(nearest.z, nearest.w));
}
