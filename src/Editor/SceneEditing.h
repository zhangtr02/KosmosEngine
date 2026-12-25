#pragma once

#include "Scene/Scene.h"
#include "Selection.h"
#include <functional>

struct CameraView;
struct ModelAsset;
class NotificationManager;

class SceneEditing
{
  public:
    SceneEditing(Scene& scene, Selection& selection, NotificationManager& notifications)
        : scene_(scene), selection_(selection), notifications_(notifications)
    {
    }
    Scene& scene() { return scene_; }
    const Scene& scene() const { return scene_; }
    Entity selected() const { return selection_.entity; }
    void select(Entity entity) { selection_.entity = entity; }
    bool modified() const { return modified_; }
    void markModified(bool changed = true) { modified_ |= changed; }
    void markSaved() { modified_ = false; }

    bool createEntity(const std::string& baseName, const std::function<void(Entity)>& setup = {});
    void createCamera(const CameraView& camera);
    void createLight(LightComponent light, const CameraView& camera);
    void createPlayer(const CameraView& view);
    Entity addModel(const ModelAsset& asset);
    void deleteEntity(Entity entity);
    void reparent(Entity child, Entity parent);
    bool canScaleSelection() const;
    void setTransform(Entity entity, const Transform& local);

  private:
    Scene& scene_;
    Selection& selection_;
    NotificationManager& notifications_;
    bool modified_ = false;
};
