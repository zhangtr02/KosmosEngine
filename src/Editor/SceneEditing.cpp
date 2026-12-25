#include "SceneEditing.h"
#include "Assets/Model/ModelAsset.h"
#include "Notifications/NotificationManager.h"
#include "Scene/SceneQuery.h"
#include "Scene/Systems/CameraSystem.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

void SceneEditing::createCamera(const CameraView& camera)
{
    createEntity("Camera",
                 [&](Entity entity)
                 {
                     CameraSystem::attach(scene_, entity, camera);
                     if (scene_.components<CameraComponent>().size() == 1)
                         scene_.setMainCamera(entity);
                 });
}

void SceneEditing::createPlayer(const CameraView& view)
{
    const auto forward = -glm::vec3(glm::inverse(view.view)[2]);
    const Ray ray{view.position, forward};
    const float hit = SceneQuery::raycastBounds(scene_, ray, view.settings.nearPlane);
    createEntity("Player",
                 [&](Entity player)
                 {
                     Transform pose;
                     pose.position = std::isfinite(hit) ? ray.at(hit) + glm::vec3(0, 0.01f, 0)
                                                        : view.position - glm::vec3(0, 1.65f, 0);
                     pose.rotation.y = glm::degrees(std::atan2(-forward.x, -forward.z));
                     scene_.transforms().setLocal(player, pose);

                     auto& capsule = scene_.add<ColliderComponent>(player);
                     capsule.shape = ColliderShape::Capsule;
                     capsule.height = 1.8f;
                     capsule.radius = 0.35f;
                     capsule.center.y = capsule.height * 0.5f;
                     scene_.add<RigidBodyComponent>(player).type = BodyType::Kinematic;
                     scene_.add<CharacterControllerComponent>(player);

                     const auto camera = scene_.create("Player Camera");
                     try
                     {
                         auto& settings = scene_.add<CameraComponent>(camera).settings;
                         settings.verticalFovDegrees = 72.0f;
                         Transform eye;
                         eye.position.y = 1.65f;
                         scene_.transforms().setParent(camera, player);
                         scene_.transforms().setLocal(camera, eye);
                         if (!scene_.mainCamera())
                             scene_.setMainCamera(camera);
                     }
                     catch (...)
                     {
                         scene_.destroy(camera);
                         throw;
                     }
                 });
}

void SceneEditing::createLight(LightComponent light, const CameraView& camera)
{
    const bool spot = light.type == LightComponent::Type::Spot;
    createEntity(
        spot ? "Spot Light" : "Point Light",
        [&](Entity entity)
        {
            auto frame = glm::inverse(camera.view);
            const Ray ray{camera.position, -glm::vec3(frame[2])};
            const float nearPlane = camera.settings.nearPlane;
            const float distance = SceneQuery::raycastBounds(scene_, ray, nearPlane);
            Transform local;
            local.position = ray.at(2.0f);
            if (std::isfinite(distance))
            {
                // Lift toward camera-up and back toward the eye. Aim local -Z at the hit.
                const float halfFov = glm::radians(camera.settings.verticalFovDegrees * 0.5f);
                const float offset = std::min({0.4f * light.range, 0.25f * (distance - nearPlane),
                                               0.6f * distance * std::tan(halfFov)});
                local.position =
                    ray.at(distance) + glm::normalize(glm::vec3(frame[1] + frame[2])) * offset;
                frame = glm::rotate(frame, glm::radians(-45.0f), glm::vec3(1, 0, 0));
            }
            if (spot)
            {
                Transform pose;
                if (pose.setMatrix(glm::dmat4(frame)))
                    local.rotation = pose.rotation;
            }
            scene_.add<LightComponent>(entity, light);
            scene_.transforms().setLocal(entity, local);
        });
}

bool SceneEditing::createEntity(const std::string& baseName,
                                const std::function<void(Entity)>& setup)
{
    try
    {
        auto name = baseName;
        const auto inUse = [&](const auto& entry)
        {
            return entry.second == name;
        };
        for (int suffix = 2; std::ranges::any_of(scene_.entities(), inUse); ++suffix)
            name = baseName + " (" + std::to_string(suffix) + ")";
        const auto entity = scene_.create(std::move(name));
        try
        {
            if (setup)
                setup(entity);
        }
        catch (...)
        {
            scene_.destroy(entity);
            throw;
        }
        select(entity);
        markModified();
        return true;
    }
    catch (const std::exception& error)
    {
        notifications_.show(NotificationType::Error, "Create object failed", error.what());
        return false;
    }
}

bool SceneEditing::canScaleSelection() const
{
    return !scene_.tryGet<CameraComponent>(selection_.entity) ||
           scene_.tryGet<ModelComponent>(selection_.entity) ||
           scene_.tryGet<LightComponent>(selection_.entity) ||
           !scene_.transforms().children(selection_.entity).empty();
}

Entity SceneEditing::addModel(const ModelAsset& asset)
{
    const bool created = createEntity(asset.name,
                                      [&](Entity entity)
                                      {
                                          scene_.add<ModelComponent>(entity, asset.handle);
                                      });
    return created ? selected() : Entity{};
}

void SceneEditing::deleteEntity(Entity entity)
{
    scene_.destroy(entity);
    select({});
    markModified();
}

void SceneEditing::reparent(Entity child, Entity parent)
{
    if (scene_.transforms().setParent(child, parent, true))
    {
        select(child);
        markModified();
    }
}

void SceneEditing::setTransform(Entity entity, const Transform& local)
{
    markModified(scene_.transforms().setLocal(entity, local));
}
