#include "SceneQuery.h"
#include "Scene.h"
#include <algorithm>
#include <limits>

Aabb SceneQuery::bounds(const Scene& scene)
{
    Aabb result;
    for (const auto& [entity, model] : scene.components<ModelComponent>())
        result.expand(model.bounds().transformed(scene.transforms().world(entity)));
    return result;
}

float SceneQuery::raycastBounds(const Scene& scene, const Ray& ray, float nearPlane)
{
    // Test individual nodes so the camera can be inside a large model.
    float distance = std::numeric_limits<float>::infinity();
    const auto consider = [&](const Aabb& bounds)
    {
        if (const auto hit = ray.intersect(bounds); hit && *hit > nearPlane)
            distance = std::min(distance, *hit);
    };
    for (const auto& [entity, model] : scene.components<ModelComponent>())
    {
        const auto world = scene.transforms().world(entity);
        const auto& data = *model.asset().scene;
        const auto& nodes = data.nodes;
        const auto* pose = model.pose();
        const auto& visibility = pose ? pose->visibility : data.restVisibility;
        const auto& transforms = pose ? pose->world : data.restWorld;
        bool hasBounds = false;
        for (uint32_t i = 0; i < nodes.size(); ++i)
        {
            if (!nodes[i].meshBounds || !visibility[i])
                continue;
            consider(nodes[i].meshBounds->transformed(world * transforms[i]));
            hasBounds = true;
        }
        // Skinned meshes store their bounds on joints instead of the mesh node.
        if (!hasBounds && !data.joints.empty())
        {
            consider(model.bounds().transformed(world));
        }
    }

    return distance;
}
