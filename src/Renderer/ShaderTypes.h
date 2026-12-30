#pragma once

#include "Assets/Model/Mesh.h"
#include "Core/Rendering/SceneRenderSettings.h"
#include "DebugView.h"
#include <array>
#include <cstddef>
#include <glm/mat4x4.hpp>

// Keep these layouts in sync with the Slang uniform and storage buffers.
inline constexpr int spotShadowView = -1 - SceneRenderSettings::maxShadowCascades;
inline constexpr int cameraDepthView = spotShadowView - 1;
inline constexpr uint32_t blendFlag = 1, unlitFlag = 2, flatMorphNormalsFlag = 4,
                          deriveTangentFlag = 8, animatedUvFlag = 16, nonTriangleFlag = 32,
                          noNormalsFlag = 64, bc5NormalFlag = 128, authoredIblFlag = 256,
                          indirectFlag = 512, bc5CoatNormalFlag = 1024, materialIndexShift = 11;
inline constexpr uint32_t advancedTextureBase = 14;
inline constexpr uint32_t materialBindingCount =
    advancedTextureBase + MaterialTextureCount - BaseTextureCount;
inline constexpr uint32_t materialSamplerCount =
    materialBindingCount - 3;                     // Scene, SH and geometry buffers.
inline constexpr uint32_t screenSamplerCount = 4; // AO, depth, normal/roughness and reflections.
inline constexpr uint32_t textureTableSize = 512; // Matches material.slang.

struct GpuDraw
{
    glm::mat4 model;
    glm::vec3 center;
    uint32_t indexCount;
    glm::vec3 extent;
    uint32_t firstIndex;
    int32_t vertexOffset;
    uint32_t cameraPasses; // Number of passes using the indirect command.
    uint32_t materialIndex;
    uint32_t objectId;
};
static_assert(sizeof(GpuDraw) == 112 && offsetof(GpuDraw, vertexOffset) == 96);

struct DrawConstants
{
    glm::mat4 model;
    glm::vec4 baseColorFactor;
    glm::vec4 materialParams; // Normal scale, metallic factor, roughness factor, AO strength.
    glm::vec3 emissiveFactor; // Linear RGB, including material strength and the UI multiplier.
    uint32_t jointOffset;
    float alphaCutoff;
    int32_t shadowViewOrObjectId; // Depth view, picking ID or velocity draw index.
    uint32_t flags; // Surface flags in the low bits, material buffer index above them.
    uint32_t morphWeightOffset;
};
static_assert(sizeof(DrawConstants) == 128 && offsetof(DrawConstants, baseColorFactor) == 64 &&
              offsetof(DrawConstants, materialParams) == 80 &&
              offsetof(DrawConstants, emissiveFactor) == 96 &&
              offsetof(DrawConstants, jointOffset) == 108 &&
              offsetof(DrawConstants, alphaCutoff) == 112 &&
              offsetof(DrawConstants, morphWeightOffset) == 124);
static_assert(sizeof(MorphDelta) == 48);

struct GpuUvTransform
{
    glm::vec4 axes;
    glm::vec4 offset;
};
// Static model data, independent of the per-instance UV and extension buffer below.
struct GpuStandardMaterial
{
    glm::vec4 baseColorFactor;
    glm::vec4 materialParams;
    glm::vec4 emissiveFactor;
    std::array<uint32_t, BaseTextureCount> textures;
    uint32_t flags;
    uint32_t padding[2]{};
};
static_assert(sizeof(GpuStandardMaterial) == 80 && offsetof(GpuStandardMaterial, flags) == 68);

struct GpuMaterial
{
    std::array<GpuUvTransform, MaterialTextureCount> uv;
    AdvancedMaterial advanced;
};
static_assert(sizeof(GpuUvTransform) == 32 && sizeof(AdvancedMaterial) == 160 &&
              sizeof(GpuMaterial) == 800);

struct GpuLight
{
    glm::vec4 positionRange;
    glm::vec4 colorIntensity{0.0f};
    glm::vec4 directionType;
    glm::vec4 cone; // Inner/outer cosine, distance decay exponent, unused W.
};
static_assert(sizeof(GpuLight) == 64 && offsetof(GpuLight, colorIntensity) == 16 &&
              offsetof(GpuLight, directionType) == 32 && offsetof(GpuLight, cone) == 48);

struct GpuScene
{
    glm::mat4 viewProjection;
    glm::vec4 cameraPosition;
    glm::vec4 lighting{}; // Diffuse IBL, exposure, specular IBL, Bloom.
    std::array<glm::mat4, SceneRenderSettings::maxShadowCascades> directionalViewProjections{};
    glm::vec4 cameraDepth{};      // Dot with world position to get positive view-space depth.
    glm::vec4 cascadeEnds{};      // Far edge of each cascade in view-space units.
    glm::vec4 cascadeBias{};      // World-space bias converted to each cascade's depth units.
    glm::vec4 cascadeTexelSize{}; // World-space texel size for receiver normal bias.
    glm::vec4 shadowParams; // Directional shadow enabled, normal bias, PCF radius, shadow far.
    GpuLight directional{};
    glm::uvec4 clusterGrid{}; // Columns, rows, slices (0 uses all lights), unbounded light count.
    glm::vec4 clusterDepth{}; // Inverse near, log2 scale, tile size, unused W.
    glm::vec4 localShadowParams; // Light index (-1 disables), world-space bias, unused ZW.
    glm::vec4
        localShadowProjection; // 2D enabled, tangent of outer half-angle, far plane, unused W.
    std::array<glm::mat4, 6> pointViewProjections;
    glm::mat4 spotViewProjection;
    glm::uvec4
        renderOptions{}; // Local light count, selected object ID, cascade count, SSAO enabled.
    glm::mat4 worldToEnvironment{1.0f};
    glm::mat4 previousViewProjection{1.0f};
    glm::vec4 cameraProjection{}; // Inverse focal lengths and reversed-Z coefficients.
    glm::vec4 ssrParams{};        // Thickness, bias, maximum distance (zero skips tracing), stride.
    glm::mat4 worldFromClip{};
    DebugView debugView = DebugView::Lit;
    float farPlane{};
    glm::vec2 jitter{}; // Forward raster offset in render-target UVs.
    glm::vec2 previousJitter{};
    uint32_t taaEnabled{};
    uint32_t taaHistoryValid{};
    glm::uvec4 motionOffsets{}; // Previous model matrices, joints and weights. Zero skips velocity.
};
static_assert(sizeof(GpuScene) == 1296 && offsetof(GpuScene, previousJitter) == 1264 &&
              offsetof(GpuScene, debugView) == 1248 && offsetof(GpuScene, cameraPosition) == 64 &&
              offsetof(GpuScene, lighting) == 80 &&
              offsetof(GpuScene, directionalViewProjections) == 96 &&
              offsetof(GpuScene, cameraDepth) == 352 && offsetof(GpuScene, cascadeEnds) == 368 &&
              offsetof(GpuScene, cascadeBias) == 384 &&
              offsetof(GpuScene, cascadeTexelSize) == 400 &&
              offsetof(GpuScene, shadowParams) == 416 && offsetof(GpuScene, directional) == 432 &&
              offsetof(GpuScene, clusterGrid) == 496 && offsetof(GpuScene, clusterDepth) == 512 &&
              offsetof(GpuScene, localShadowParams) == 528 &&
              offsetof(GpuScene, localShadowProjection) == 544 &&
              offsetof(GpuScene, pointViewProjections) == 560 &&
              offsetof(GpuScene, spotViewProjection) == 944 &&
              offsetof(GpuScene, renderOptions) == 1008 &&
              offsetof(GpuScene, worldToEnvironment) == 1024 &&
              offsetof(GpuScene, previousViewProjection) == 1088 &&
              offsetof(GpuScene, cameraProjection) == 1152 &&
              offsetof(GpuScene, ssrParams) == 1168 && offsetof(GpuScene, worldFromClip) == 1184);
