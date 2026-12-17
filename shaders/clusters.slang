// Same layout as LightClusters::build: cell offsets, then cell light IDs.
[[vk::binding(4, 1)]] StructuredBuffer<uint> clusterRecords;

struct LightList
{
    uint start;
    uint count;
};

LightList getLightList(float2 pixel, float3 worldPosition)
{
    const uint4 grid = scene.clusterGrid;
    if (grid.z == 0)
        return {0, scene.renderOptions.x};

    // Positive view depth keeps the slice calculation independent of reversed Z.
    const float depth = dot(scene.cameraDepth, float4(worldPosition, 1.0));
    const float slice = log2(max(depth * scene.clusterDepth.x, 1.0)) * scene.clusterDepth.y;
    const uint z = min(uint(slice), grid.z - 1);
    const uint2 tile = min(uint2(pixel / scene.clusterDepth.z), grid.xy - 1);
    const uint cell = (z * grid.y + tile.y) * grid.x + tile.x;
    const uint start = clusterRecords[cell];
    const uint end = clusterRecords[cell + 1];
    return {start, grid.w + end - start};
}

uint lightIndex(LightList list, uint entry)
{
    // Unbounded lights are a shared prefix and never duplicated in the grid.
    const uint globals = scene.clusterGrid.w;
    if (scene.clusterGrid.z == 0 || entry < globals)
        return entry;
    return clusterRecords[list.start + entry - globals];
}

float3 lightHeatmap(uint count)
{
    const float t = saturate(float(count) / scene.clusterDepth.w);
    return saturate(1.5 - abs(t * 4.0 - float3(4, 2, 0)));
}
