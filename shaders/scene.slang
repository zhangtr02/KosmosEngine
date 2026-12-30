static const int MaxShadowCascades = 4;
static const int SpotShadowView = -1 - MaxShadowCascades;
static const int CameraDepthView = SpotShadowView - 1;
static const float SpotLight = 1.0;

struct GpuLight
{
    float4 positionRange;
    float4 colorIntensity;
    float4 directionType;
    float4 cone; // Inner/outer cosine, distance decay exponent, unused W.
};

#include "../src/Renderer/DebugView.h"

struct GpuScene
{
    float4x4 viewProjection;
    float4 cameraPosition;
    float4 lighting; // Diffuse IBL strength, exposure, specular IBL strength, Bloom strength.
    float4x4 directionalViewProjections[MaxShadowCascades];
    float4 cameraDepth;
    float4 cascadeEnds;
    float4 cascadeBias;
    float4 cascadeTexelSize;
    float4 shadowParams; // Directional shadow enabled, normal bias, PCF radius, shadow far.
    GpuLight directional;
    uint4 clusterGrid; // Columns, rows, slices, unbounded light count.
    float4 clusterDepth; // Inverse near, log2 scale, tile size, unused W.
    float4 localShadowParams; // Light index (-1 disables), world-space bias, unused ZW.
    float4 localShadowProjection; // 2D enabled, tangent of outer half-angle, far plane, unused W.
    float4x4 pointViewProjections[6];
    float4x4 spotViewProjection;
    uint4 renderOptions; // Local light count, selected object ID, cascade count, SSAO enabled.
    float4x4 worldToEnvironment;
    float4x4 previousViewProjection;
    float4 cameraProjection; // Inverse focal lengths and reversed-Z coefficients.
    float4 ssrParams; // Thickness, bias, maximum distance (zero skips tracing), stride.
    float4x4 worldFromClip;
    DebugView debugView;
    float farPlane;
    float2 jitter;
    float2 previousJitter;
    uint taaEnabled;
    uint taaHistoryValid;
    uint4 motionOffsets;
};

// Geometry shares immutable material sets. Postprocessing uses its own per-frame set.
#ifdef GEOMETRY_PASS
[[vk::binding(9, 1)]]
#else
[[vk::binding(1, 0)]]
#endif
ConstantBuffer<GpuScene> scene;
[[vk::binding(3, 1)]] StructuredBuffer<GpuLight> localLights;
