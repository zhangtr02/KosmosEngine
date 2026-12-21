#include "gpuDraw.slang"

// Matches VkDrawIndexedIndirectCommand. Each candidate owns one slot in Z bucket order.
struct DrawCommand
{
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int vertexOffset;
    uint firstInstance;
};

struct CullParams
{
    float4x4 viewProjection;
    uint count;
};
[[vk::push_constant]] ConstantBuffer<CullParams> params;
[[vk::binding(5, 0)]] StructuredBuffer<GpuDraw> draws;
[[vk::binding(6, 0)]] RWStructuredBuffer<DrawCommand> commands;
[[vk::binding(7, 0)]] RWStructuredBuffer<uint2> stats;
groupshared uint culledCount, triangleCount;

// Match Frustum::fromMatrix and Plane::outside in mesh-local space, including Vulkan's 0..w Z.
bool outside(float4 plane, GpuDraw draw)
{
    float distance = dot(plane.xyz, draw.center) + plane.w;
    float radius = dot(abs(plane.xyz), draw.extent);
    return distance + radius < -1e-5 * (abs(distance) + radius + 1.0);
}

bool outsideFrustum(GpuDraw draw)
{
    float4x4 clip = mul(params.viewProjection, draw.model);
    return outside(clip[3] + clip[0], draw) || outside(clip[3] - clip[0], draw) ||
           outside(clip[3] + clip[1], draw) || outside(clip[3] - clip[1], draw) ||
           outside(clip[2], draw) || outside(clip[3] - clip[2], draw);
}

void cull(uint index)
{
    GpuDraw draw = draws[index];
    // Depth-only commands already passed CPU culling. Forward counts its own direct draws.
    bool culled = draw.cameraPasses != 0 && outsideFrustum(draw);

    DrawCommand command = { draw.indexCount, culled ? 0u : 1u, draw.firstIndex,
                            draw.vertexOffset, index };
    commands[index] = command;
    if (culled)
        InterlockedAdd(culledCount, 1u);
    else
        InterlockedAdd(triangleCount, (draw.indexCount / 3) * max(1u, draw.cameraPasses));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID, uint lane : SV_GroupIndex, uint3 group : SV_GroupID)
{
    // Read back two counters per group instead of the entire indirect buffer.
    if (lane == 0)
        culledCount = triangleCount = 0;
    GroupMemoryBarrierWithGroupSync();
    if (id.x < params.count)
        cull(id.x);
    GroupMemoryBarrierWithGroupSync();
    if (lane == 0)
        stats[group.x] = uint2(culledCount, triangleCount);
}
