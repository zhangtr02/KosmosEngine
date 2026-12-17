static const uint MaxPunctualLights = 8;
static const int MaxShadowCascades = 4;
static const int SpotShadowView = -1 - MaxShadowCascades;
static const int CameraDepthView = SpotShadowView - 1;
static const float SpotLight = 1.0;
static const float DirectionalLight = 2.0;

struct LightData
{
    float4 positionRange;
    float4 colorIntensity;
    float4 directionType;
    float4 cone; // Inner/outer cosine, distance decay exponent, unused W.
};

struct SceneData
{
    float4x4 viewProjection;
    float4 cameraPosition;
    float4 lighting; // Diffuse IBL strength, exposure, specular IBL strength, Bloom strength.
    float4x4 directionalViewProjections[MaxShadowCascades];
    float4 cameraDepth;
    float4 cascadeEnds;
    float4 cascadeBias;
    float4 cascadeTexelSize;
    float4 shadowParams; // Directional shadow index, normal bias, PCF radius, shadow far.
    LightData lights[MaxPunctualLights];
    float4 localShadowParams; // Light index (-1 disables), world-space bias, unused ZW.
    float4 localShadowProjection; // 2D enabled, tangent of outer half-angle, far plane, unused W.
    float4x4 pointViewProjections[6];
    float4x4 spotViewProjection;
    uint4 renderOptions; // Light count, selected object ID, cascade count, SSAO enabled.
    float4x4 worldToEnvironment;
};

[[vk::binding(1, 0)]] ConstantBuffer<SceneData> scene;
