#pragma once

struct GpuDraw
{
    float4x4 model;
    float3 center;
    uint indexCount;
    float3 extent;
    uint firstIndex;
    int vertexOffset;
    uint cameraPasses;
    uint materialIndex;
    uint objectId;
};

// Matches VkDrawIndexedIndirectCommand.
struct DrawCommand
{
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int vertexOffset;
    uint firstInstance;
};
