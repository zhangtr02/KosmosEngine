#include "RenderSceneBuilder.h"
#include "Scene/Scene.h"
#include "TransformInterpolation.h"

namespace
{
PunctualLight parameters(const LightComponent& light)
{
    const bool spot = light.type == LightComponent::Type::Spot;
    return {.node = noParentNode,
            .type = spot ? PunctualLightType::Spot : PunctualLightType::Point,
            .color = light.color,
            .intensity = light.intensity,
            .range = light.range,
            .coneCosines =
                spot ? glm::cos(glm::radians(glm::vec2(light.innerAngle, light.outerAngle)))
                     : glm::vec2(0.0f),
            .castsShadows = light.castsShadows};
}

} // namespace

RenderScene buildRenderScene(const Scene& scene, const RenderTransforms& transforms,
                             Entity selected)
{
    RenderScene result;
    const auto& models = scene.components<ModelComponent>();
    const auto& lights = scene.components<LightComponent>();
    result.models.reserve(models.size());
    result.lights.reserve(lights.size());
    // Merge in entity order so imported and independent lights retain their original priority.
    auto light = lights.begin();
    const auto appendLight = [&]
    {
        result.lights.push_back({parameters(light->second), transforms.world(light->first)});
        ++light;
    };
    for (const auto& [entity, model] : models)
    {
        while (light != lights.end() && light->first < entity)
            appendLight();
        const auto& instance =
            result.models.emplace_back(model.asset(), entity.id, transforms.world(entity),
                                       entity == selected, model.pose(), model.materialVariant);
        for (const auto& source : model.asset().scene->lights)
            if (instance.nodeVisible(source.node))
                result.lights.push_back({source, instance.nodeTransform(source.node)});
    }
    while (light != lights.end())
        appendLight();
    return result;
}
