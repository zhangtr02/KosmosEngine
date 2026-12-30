#define GEOMETRY_PASS
#include "scene.slang"
#include "material.slang"
#include "skinning.slang"
#include "morph.slang"
#ifdef VELOCITY
#include "screen_space.slang"
#endif

struct VertexInput
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float4 color : COLOR0;
    [[vk::location(7)]] uint4 joints : BLENDINDICES0;
    [[vk::location(8)]] float4 weights : BLENDWEIGHT0;
    [[vk::location(9)]] uint2 morph : TEXCOORD3;
};

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float3 worldPosition : TEXCOORD1;
    float4 color : COLOR0;
#ifdef PICKING
    nointerpolation uint objectId : TEXCOORD3;
#elif defined(VELOCITY)
    float4 previousClip : TEXCOORD3;
    float4 currentClip : TEXCOORD4;
#endif
};

[shader("vertex")]
VertexOutput vertexMain(VertexInput input, uint instance : SV_VulkanInstanceID,
                        out float pointSize : SV_PointSize)
{
    pointSize = 1.0;
    VertexOutput output;
    const float3 delta = morphVertex(input.morph, constants.morphWeightOffset).position.xyz;
    const float4x4 model = instancedTransform(constants.model, instance);
    const float4x4 transform = skinnedTransform(model, constants.jointOffset, input.joints, input.weights);
    const float4 world = mul(transform, float4(input.position + delta, 1.0));
#ifdef PICKING
    output.objectId = constants.objectId;
#ifndef DIRECT_ONLY
    if ((constants.flags & IndirectFlag) != 0)
        output.objectId = draws[instance].objectId;
#endif
    output.position = mul(scene.viewProjection, world);
#elif defined(VELOCITY)
    // Match Forward rasterization exactly, but measure motion between stable projections.
    output.currentClip = mul(scene.viewProjection, world);
    output.position = output.currentClip;
    output.position.xy += 2.0 * scene.jitter * output.position.w;
    const uint3 offsets = scene.motionOffsets.xyz;
    const float4x4 oldModel = instancedTransform(jointMatrices[offsets.x + constants.velocityIndex], instance);
    const uint joint = constants.jointOffset == 0 ? 0 : constants.jointOffset + offsets.y;
    const float4x4 oldTransform = skinnedTransform(oldModel, joint, input.joints, input.weights);
    const float3 oldDelta = morphVertex(input.morph, constants.morphWeightOffset + offsets.z).position.xyz;
    const float4 oldWorld = mul(oldTransform, float4(input.position + oldDelta, 1.0));
    output.previousClip = mul(scene.previousViewProjection, oldWorld);
#else
    output.position = constants.shadowView == CameraDepthView ? mul(scene.viewProjection, world) :
        constants.shadowView >= 0 ?
        mul(scene.pointViewProjections[uint(constants.shadowView)], world) :
        constants.shadowView == SpotShadowView ? mul(scene.spotViewProjection, world) :
        mul(scene.directionalViewProjections[-1 - constants.shadowView], world);
#endif
    output.uv = transformUv(input.uv, BaseColorSlot);
    output.color = input.color;
    output.worldPosition = world.xyz;
    return output;
}

[shader("fragment")]
#ifdef PICKING
uint fragmentMain(VertexOutput input) : SV_Target0
#elif defined(VELOCITY)
float4 fragmentMain(VertexOutput input) : SV_Target0
#else
float fragmentMain(VertexOutput input) : SV_Depth
#endif
{
    if (constants.alphaCutoff >= 0.0)
        alphaTest(sampleBaseColor(input.uv, input.color).a);
#ifdef PICKING
    return input.objectId;
#elif defined(VELOCITY)
    const float4 prev = input.previousClip;
    if (prev.w <= 0.0 || prev.z < 0.0 || prev.z > prev.w || any(abs(prev.xy) > prev.w))
        return float4(0, 0, 0, -1);
    return float4(screenUV(input.currentClip) - screenUV(prev), prev.z / prev.w, 1);
#else
    if (constants.shadowView < 0 && constants.shadowView != SpotShadowView)
        return input.position.z;
    const GpuLight light = localLights[uint(scene.localShadowParams.x)];
    return length(input.worldPosition - light.positionRange.xyz) / scene.localShadowProjection.z;
#endif
}
