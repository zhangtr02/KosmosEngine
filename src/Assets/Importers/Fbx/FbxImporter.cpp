#include "FbxImporter.h"
#include "Assets/Importers/AssetDependencies.h"
#include <cmath>
#include <exception>
#include <stdexcept>

namespace fbx
{
glm::mat4 matrix(const ufbx_matrix& source)
{
    glm::mat4 result(1);
    for (int column = 0; column < 4; ++column)
        result[column] = glm::vec4(vec3(source.cols[column]), column == 3 ? 1.0f : 0.0f);
    return result;
}

static void appendLight(ModelScene& scene, const ufbx_node& node)
{
    const auto* light = node.light;
    if (!light || !light->cast_light)
        return;
    const float intensity = static_cast<float>(light->intensity);
    if (!std::isfinite(intensity) || intensity <= 0.0f)
        return;

    PunctualLightType type;
    glm::vec2 coneCosines(0.0f);
    switch (light->type)
    {
    case UFBX_LIGHT_POINT:
        type = PunctualLightType::Point;
        break;
    case UFBX_LIGHT_DIRECTIONAL:
        type = PunctualLightType::Directional;
        break;
    case UFBX_LIGHT_SPOT:
    {
        type = PunctualLightType::Spot;
        const float innerDegrees = static_cast<float>(light->inner_angle);
        const float outerDegrees = static_cast<float>(light->outer_angle);
        if (!std::isfinite(innerDegrees) || !std::isfinite(outerDegrees) || outerDegrees < 0.0f)
            return;
        // FBX gives the opening angles. The shader measures from the cone axis.
        const float outer = outerDegrees > 0.0f ? std::min(outerDegrees, 180.0f) : 45.0f;
        const float inner = std::clamp(innerDegrees, 0.0f, outer);
        coneCosines = {std::cos(glm::radians(inner * 0.5f)), std::cos(glm::radians(outer * 0.5f))};
        break;
    }
    default:
        return;
    }

    // ufbx's none, linear, quadratic and cubic decay values are the inverse-distance exponents.
    scene.lights.push_back({.node = node.typed_id,
                            .type = type,
                            .color = vec3(light->color),
                            .intensity = intensity,
                            .range = 0.0f,
                            .coneCosines = coneCosines,
                            .localDirection = vec3(light->local_direction),
                            .distanceDecay = static_cast<float>(light->decay),
                            .castsShadows = light->cast_shadows,
                            // Treat each authored FBX intensity percentage point as one lux or cd.
                            // ufbx reports that percentage divided by 100.
                            .intensityScale = 100.0f});
}
} // namespace fbx

ImportedModel importFbx(const std::filesystem::path& source, AssetDependencies& dependencies,
                        const ImportProgress& progress)
{
    if (progress)
        progress(ImportStage::Reading);
    ufbx_load_opts options{};
    options.file_format = UFBX_FILE_FORMAT_FBX;
    options.target_axes = ufbx_axes_right_handed_y_up;
    options.target_unit_meters = 1.0;
    options.generate_missing_normals = true;
    // Represent FBX geometry offsets and scale inheritance with ordinary child transforms.
    options.geometry_transform_handling = UFBX_GEOMETRY_TRANSFORM_HANDLING_HELPER_NODES;
    options.inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_HELPER_NODES;
    struct ReadProgress
    {
        const ImportProgress& report;
        std::exception_ptr error;
    } read{progress, {}};
    if (progress)
    {
        options.progress_cb.user = &read;
        options.progress_cb.fn = [](void* user, const ufbx_progress*)
        {
            auto& state = *static_cast<ReadProgress*>(user);
            try
            {
                state.report(ImportStage::Reading);
                return UFBX_PROGRESS_CONTINUE;
            }
            catch (...)
            {
                state.error = std::current_exception();
                return UFBX_PROGRESS_CANCEL;
            }
        };
    }

    ufbx_error error{};
    const auto filename = pathUtf8(source);
    const std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> scene(
        ufbx_load_file(filename.c_str(), &options, &error), ufbx_free_scene);
    if (read.error)
        std::rethrow_exception(read.error);
    if (!scene)
    {
        char message[512];
        ufbx_format_error(message, sizeof(message), &error);
        throw std::runtime_error("Cannot load FBX: " + filename + " (" + message + ")");
    }

    ImportedModel model;
    fbx::MaterialTable materials(dependencies);
    // ufbx orders parents before children. Keep its typed IDs for meshes, lights and tracks.
    model.scene.nodes.resize(scene->nodes.count);
    for (const auto* node : scene->nodes)
    {
        const auto nodeIndex = node->typed_id;
        auto& modelNode = model.scene.nodes[nodeIndex];
        if (node->parent)
            modelNode.parent = node->parent->typed_id;
        const auto& local = node->local_transform;
        const auto& q = local.rotation;
        modelNode.transform = {fbx::vec3(local.translation),
                               {float(q.w), float(q.x), float(q.y), float(q.z)},
                               fbx::vec3(local.scale)};
        modelNode.visible = node->visible;
        model.scene.restWorld.push_back(fbx::matrix(node->node_to_world));
        model.scene.restVisibility.push_back(
            node->visible && (!node->parent || model.scene.restVisibility[modelNode.parent]));
        fbx::appendLight(model.scene, *node);
        fbx::appendMesh(model, *node, materials, progress);
    }
    if (model.primitives.empty() || !std::isfinite(model.bounds.radius()))
        throw std::runtime_error("FBX has no drawable triangles with finite bounds");

    fbx::appendAnimations(model.scene, *scene, progress);
    materials.finish(model, progress);
    return model;
}
