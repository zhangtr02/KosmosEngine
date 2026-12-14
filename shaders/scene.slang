static const uint MaxPunctualLights = 8;
static const float SpotLight = 1.0;
static const float DirectionalLight = 2.0;

struct LightData
{
    float4 positionRange;
    float4 colorIntensity;
    float4 directionType;
    float4 cone; // Inner/outer cosine, unused ZW.
};

struct SceneData
{
    float4x4 viewProjection;
    float4 cameraPosition;
    float4 lighting; // Diffuse IBL strength, exposure, specular IBL strength, Bloom strength.
    float4x4 inverseSkyViewProjection;
    float4x4 lightViewProjection;
    float4 shadowParams; // Directional light index, depth bias, shared PCF radius, unused W.
    LightData lights[MaxPunctualLights];
    float4 localShadowParams; // Light index (-1 disables), world-space bias, unused ZW.
    float4 localShadowProjection; // 2D enabled, tangent of outer half-angle, far plane, unused W.
    float4x4 pointViewProjections[6];
    float4x4 spotViewProjection;
    uint4 renderOptions; // Light count, selection enabled, unused ZW.
};

[[vk::binding(1, 0)]] ConstantBuffer<SceneData> scene;
