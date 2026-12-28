#include "Engine.h"
#include "Core/Time.h"
#include "Renderer/Scene/RenderScene.h"
#include "Runtime/Simulation/TransformInterpolation.h"
#include "Scene/Systems/CameraSystem.h"
#include <utility>

namespace
{
PunctualLight lightParameters(const LightComponent& light)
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

RenderScene collectRenderScene(const Scene& scene, const RenderTransforms& transforms,
                               uint32_t selectedObject)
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
        result.lights.push_back({lightParameters(light->second), transforms.world(light->first)});
        ++light;
    };
    for (const auto& [entity, model] : models)
    {
        while (light != lights.end() && light->first < entity)
            appendLight();
        const auto& instance = result.models.emplace_back(
            model.asset(), entity.id, transforms.world(entity), entity.id == selectedObject,
            model.pose(), model.materialVariant);
        for (const auto& source : model.asset().scene->lights)
            if (instance.nodeVisible(source.node))
                result.lights.push_back({source, instance.nodeTransform(source.node)});
    }
    while (light != lights.end())
        appendLight();
    return result;
}
} // namespace

Engine::Engine(Window& window, JobSystem::Config jobConfig, RendererConfig rendererConfig)
    : jobs_(jobConfig), renderer_(window, jobs_, rendererConfig), shapes_(jobs_),
      assets_(
          [this](ModelId id)
          {
              shapes_.release(id);
              renderer_.releaseModel(id);
          }),
      scene_(renderer_.sceneDefaults()), assetLoader_(assets_, renderer_, jobs_)
{
    shapes_.setCacheDirectory(project_.cacheDirectory());
}

void Engine::replaceScene(Scene scene, Project project)
{
    play_.reset();
    sceneUpdate_.timings = {};
    scene_ = std::move(scene);
    if (project.file() != project_.file())
    {
        assets_.unloadUnused();
        shapes_.setCacheDirectory(project.cacheDirectory());
    }
    project_ = std::move(project);
    renderer_.resetSceneHistory();
}

PhysicsPreparation Engine::preparePhysics()
{
    shapes_.poll();
    for (const auto& [entity, collider] : scene_.components<ColliderComponent>())
    {
        if (!collider.enabled || collider.shape != ColliderShape::Mesh)
            continue;
        const auto* model = scene_.tryGet<ModelComponent>(entity);
        if (!model)
            return {PhysicsPreparation::Failed, scene_.entities().name(entity) + ": Missing model"};
        const auto* entry = shapes_.request(model->asset());
        if (!entry)
            return {PhysicsPreparation::Building};
        if (!entry->mesh)
            return {PhysicsPreparation::Failed,
                    scene_.entities().name(entity) + ": " + entry->error};
    }
    return {};
}

void Engine::startPlay(const CameraView& fallback)
{
    if (play_ || assetLoader_.isLoading())
        return;
    const auto physics = preparePhysics();
    if (physics.state == PhysicsPreparation::Failed)
        throw std::runtime_error(physics.error);
    if (physics.state == PhysicsPreparation::Building)
        throw std::runtime_error("Building mesh colliders");
    play_.emplace(scene_, fallback, sceneUpdate_, &shapes_);
    renderer_.resetSceneHistory();
}

void Engine::stopPlay()
{
    if (!play_)
        return;
    play_.reset();
    renderer_.resetSceneHistory();
}

void Engine::update(float deltaTime, const Input* input,
                    const PlaySession::BeforePhysics& beforePhysics)
{
    if (play_)
        play_->update(deltaTime, input, beforePhysics);
    else
        scene_.update(deltaTime, sceneUpdate_);
}

bool Engine::renderMainCamera(Viewport viewport)
{
    const auto& scene = activeScene();
    const auto main = scene.mainCamera();
    if (!main)
        return false;
    render(play_ ? play_->renderCamera() : CameraSystem::getView(scene, main), {viewport});
    return true;
}

void Engine::render(const CameraView& camera, const RenderOptions& options)
{
    const auto& scene = activeScene();
    const auto transforms =
        play_ ? play_->renderTransforms() : RenderTransforms{scene.transforms()};
    const double start = monotonicSeconds();
    const auto renderScene = collectRenderScene(scene, transforms, options.selectedObject);
    sceneUpdate_.timings.extractionMs = (monotonicSeconds() - start) * 1000.0;
    renderer_.draw(renderScene, scene.rendering, camera, options,
                   std::exchange(sceneUpdate_.timings, {}));
}
