#include "gpu_draw.slang"

struct CompactBatch
{
    uint first, count, output;
};

[[vk::binding(6, 0)]] RWStructuredBuffer<DrawCommand> commands;
[[vk::binding(8, 0)]] StructuredBuffer<CompactBatch> batches;

// A bit per lane, independent of the hardware subgroup size.
groupshared uint visible[4];

[shader("compute")]
[numthreads(128, 1, 1)]
void computeMain(uint lane : SV_GroupIndex, uint3 group : SV_GroupID)
{
    const CompactBatch batch = batches[group.x];
    const uint word = lane / 32;
    const uint bit = 1u << (lane % 32);
    uint written = 0;
    for (uint base = 0; base < batch.count; base += 128)
    {
        if (lane < 4)
            visible[lane] = 0;
        GroupMemoryBarrierWithGroupSync();

        const uint index = base + lane;
        DrawCommand command = (DrawCommand)0;
        if (index < batch.count)
            command = commands[batch.first + index];
        if (command.instanceCount)
            InterlockedOr(visible[word], bit);
        GroupMemoryBarrierWithGroupSync();

        // Exclusive prefix sum in input order. Copy firstInstance unchanged so
        // material, transform and picking ID still refer to the original draw.
        uint rank = 0, total = 0;
        [unroll]
        for (uint i = 0; i < 4; ++i)
        {
            uint mask = visible[i];
            total += countbits(mask);
            if (i < word)
                rank += countbits(mask);
            else if (i == word)
                rank += countbits(mask & (bit - 1));
        }
        if (command.instanceCount)
            commands[batch.output + 1 + written + rank] = command;
        written += total;
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0)
        commands[batch.output].indexCount = written;
}
