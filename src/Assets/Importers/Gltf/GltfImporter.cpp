#include "GltfImporter.h"
#include "CgltfAdapter.h"
#include "GltfData.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <stdexcept>

namespace
{
cgltf_options fileOptions()
{
    cgltf_options options{};
    options.file.read = [](const cgltf_memory_options*, const cgltf_file_options*, const char* path,
                           cgltf_size* size, void** data) -> cgltf_result
    {
        std::ifstream file(utf8Path(path), std::ios::binary | std::ios::ate);
        if (!file)
            return cgltf_result_file_not_found;
        const auto length = file.tellg();
        if (length <= 0 || (*size && *size > static_cast<size_t>(length)))
            return cgltf_result_io_error;
        if (!*size)
            *size = static_cast<size_t>(length);
        std::unique_ptr<void, decltype(&std::free)> bytes(std::malloc(*size), std::free);
        if (!bytes)
            return cgltf_result_out_of_memory;
        file.seekg(0);
        if (!file.read(static_cast<char*>(bytes.get()), static_cast<std::streamsize>(*size)))
            return cgltf_result_io_error;
        *data = bytes.release();
        return cgltf_result_success;
    };
    return options;
}

auto parseGltf(const cgltf_options& options, const std::string& filename)
{
    cgltf_data* raw = nullptr;
    const auto result = cgltf_parse_file(&options, filename.c_str(), &raw);
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(raw, cgltf_free);
    if (result != cgltf_result_success)
        throw std::runtime_error("Cannot parse glTF: " + filename);
    return data;
}

EncodedImage decodeDataImage(const cgltf_options& options, std::string_view uri)
{
    const auto comma = uri.find(',');
    if (comma == std::string_view::npos || !uri.substr(0, comma).ends_with(";base64"))
        return {};
    const auto payload = uri.substr(comma + 1);
    if (payload.size() < 4 || payload.size() % 4 != 0)
        return {};
    const size_t padding = payload.ends_with("==") ? 2 : payload.ends_with('=') ? 1 : 0;
    const size_t size = payload.size() / 4 * 3 - padding;
    void* bytes = nullptr;
    if (size > INT32_MAX ||
        cgltf_load_buffer_base64(&options, size, payload.data(), &bytes) != cgltf_result_success)
        return {};
    return {std::shared_ptr<const uint8_t>(static_cast<uint8_t*>(bytes), std::free), size};
}

std::string xmpText(std::optional<GltfJsonValue> value, int depth = 0)
{
    if (!value || depth == 8)
        return {};
    if (value->isString)
    {
        std::string text(value->text);
        text.resize(cgltf_decode_string(text.data()));
        return text;
    }
    if (value->text.starts_with('['))
    {
        std::string text;
        for (const auto& item : gltfJsonArray(value->text))
        {
            const auto part = xmpText(item, depth + 1);
            if (part.empty())
                continue;
            if (!text.empty())
                text += ", ";
            text += part;
        }
        return text;
    }
    for (const auto* key : {"@value", "rdf:_1", "@list"})
        if (auto text = xmpText(gltfJsonProperty(value->text, key), depth + 1); !text.empty())
            return text;
    return {};
}
} // namespace

ImportedModel GltfImporter::load()
{
    loadBuffers();
    const auto* scene = data->scene ? data->scene : (data->scenes_count ? data->scenes : nullptr);
    require(scene, "no scene");
    // Animated texture transforms need the original UVs when we build the mesh.
    readAnimationBindings();
    readMetadata();
    readEnvironment(*scene);
    readNodes(*scene);
    readMeshes();
    readAnimations();
    return std::move(model);
}

void GltfImporter::require(bool condition, const char* message) const
{
    if (!condition)
        throw std::runtime_error("Cannot load model: " + pathUtf8(path) + " (" + message + ")");
}

std::filesystem::path GltfImporter::resolveUri(std::string_view uri,
                                               AssetDependencies::Kind kind) const
{
    std::string decoded(uri);
    decoded.resize(cgltf_decode_uri(decoded.data()));
    auto file = dependencies.resolve(utf8Path(decoded), kind);
    if (file.empty())
        throw std::runtime_error("Missing or invalid glTF dependency: " + decoded);
    return file;
}

void GltfImporter::loadBuffers()
{
    const auto filename = pathUtf8(path);
    const auto options = fileOptions();
    if (progress)
        progress(ImportStage::Reading);
    // cgltf opens external buffers itself. Check their decoded paths before it reads them.
    for (const auto& buffer : std::span(data->buffers, data->buffers_count))
        if (buffer.uri && !std::string_view(buffer.uri).starts_with("data:"))
            resolveUri(buffer.uri, AssetDependencies::Kind::Content);
    require(cgltf_load_buffers(&options, data.get(), filename.c_str()) == cgltf_result_success,
            "buffer load failed");
    require(cgltf_validate(data.get()) == cgltf_result_success, "invalid glTF data");
    if (progress)
        progress(ImportStage::BuildingMeshes);
    bool meshoptRequired = false;
    static constexpr std::string_view supported[] = {"KHR_materials_emissive_strength",
                                                     "KHR_texture_transform",
                                                     "KHR_materials_unlit",
                                                     "KHR_mesh_quantization",
                                                     "KHR_draco_mesh_compression",
                                                     "KHR_meshopt_compression",
                                                     "EXT_meshopt_compression",
                                                     "EXT_mesh_gpu_instancing",
                                                     "KHR_texture_basisu",
                                                     "EXT_texture_webp",
                                                     "KHR_node_visibility",
                                                     "KHR_animation_pointer",
                                                     "KHR_materials_specular",
                                                     "KHR_materials_ior",
                                                     "KHR_materials_clearcoat",
                                                     "KHR_materials_sheen",
                                                     "KHR_materials_anisotropy",
                                                     "KHR_materials_iridescence",
                                                     "KHR_materials_pbrSpecularGlossiness",
                                                     "KHR_materials_transmission",
                                                     "KHR_materials_volume",
                                                     "KHR_materials_dispersion",
                                                     "KHR_materials_variants",
                                                     "KHR_xmp_json_ld",
                                                     "KHR_xmp",
                                                     "EXT_lights_image_based",
                                                     "KHR_lights_punctual",
                                                     "KHR_materials_diffuse_transmission",
                                                     "KHR_materials_volume_scatter",
                                                     "KHR_materials_retroreflection"};
    for (const auto* name : std::span(data->extensions_required, data->extensions_required_count))
    {
        const std::string_view extension(name);
        if (std::ranges::find(supported, extension) == std::end(supported))
            throw std::runtime_error("Unsupported required glTF extension: " + std::string(name));
        pointerRequired |= extension == "KHR_animation_pointer";
        meshoptRequired |=
            extension == "KHR_meshopt_compression" || extension == "EXT_meshopt_compression";
        dracoRequired |= extension == "KHR_draco_mesh_compression";
    }
    require(gltf::decodeMeshopt(*data, meshoptRequired, progress), "invalid Meshopt buffer view");
    embeddedImages.resize(data->images_count);
}

void GltfImporter::readMetadata()
{
    for (const auto& variant : std::span(data->variants, data->variants_count))
        model.scene.materialVariants.emplace_back(variant.name ? variant.name : "Variant");
    const std::span assetExtensions(data->asset.extensions, data->asset.extensions_count);
    const auto* xmp = gltf::findExtension(assetExtensions, "KHR_xmp_json_ld");
    if (!xmp)
        xmp = gltf::findExtension(assetExtensions, "KHR_xmp");
    if (xmp)
    {
        const auto* root =
            gltf::findExtension({data->data_extensions, data->data_extensions_count}, xmp->name);
        const auto reference = gltfJsonProperty(xmp->data, "packet");
        const auto index =
            reference && !reference->isString ? gltf::pointerIndex(reference->text) : std::nullopt;
        const auto packets = root ? gltfJsonProperty(root->data, "packets") : std::nullopt;
        const auto list = packets ? gltfJsonArray(packets->text) : std::vector<GltfJsonValue>{};
        require(index && *index < list.size() && list[*index].text.starts_with('{'),
                "invalid asset XMP packet");
        const auto json = list[*index].text;
        const auto field = [json](std::string_view key)
        {
            return xmpText(gltfJsonProperty(json, key));
        };
        XmpMetadata metadata{field("dc:title"), field("dc:creator"), field("dc:description")};
        if (!metadata.title.empty() || !metadata.author.empty() || !metadata.description.empty())
            model.xmp = std::move(metadata);
    }
}

TextureSource GltfImporter::imageSource(const cgltf_image* image, TextureSource source)
{
    require(image, "texture has no supported image source");
    const std::string_view uri = image->uri ? image->uri : "";
    if (image->buffer_view || uri.starts_with("data:"))
    {
        auto& encoded = embeddedImages[cgltf_image_index(data.get(), image)];
        if (!encoded.data)
        {
            if (const auto* buffer = image->buffer_view)
            {
                require(uri.empty() && buffer->buffer && buffer->offset <= buffer->buffer->size &&
                            buffer->size <= buffer->buffer->size - buffer->offset,
                        "invalid image buffer view");
                const auto* bytes = cgltf_buffer_view_data(buffer);
                require(bytes && buffer->size && buffer->size <= INT32_MAX,
                        "invalid image buffer view");
                encoded = {std::shared_ptr<const uint8_t>(data, bytes), buffer->size};
            }
            else
            {
                encoded = decodeDataImage(fileOptions(), uri);
                require(encoded.data && encoded.size && encoded.size <= INT32_MAX,
                        "invalid image data URI");
            }
        }
        source.path = path;
        source.embedded = encoded;
    }
    else
    {
        require(!uri.empty(), "texture has no image data");
        source.path = resolveUri(uri);
    }
    return source;
}

void GltfImporter::readEnvironment(const cgltf_scene& scene)
{
    constexpr std::string_view ibl = "EXT_lights_image_based";
    if (const auto* extension =
            gltf::findExtension({scene.extensions, scene.extensions_count}, ibl))
    {
        const auto index = [](GltfJsonValue value)
        {
            return value.isString ? std::optional<uint32_t>{} : gltf::pointerIndex(value.text);
        };
        const auto property = [](std::string_view object, std::string_view key)
        {
            const auto value = gltfJsonProperty(object, key);
            if (!value)
                throw std::runtime_error("Missing image-based light property: " + std::string(key));
            return *value;
        };
        const auto* root =
            gltf::findExtension({data->data_extensions, data->data_extensions_count}, ibl);
        require(root, "missing image-based light definitions");
        const auto lights = gltfJsonArray(property(root->data, "lights").text);
        const auto selected = index(property(extension->data, "light"));
        require(selected && *selected < lights.size(), "invalid image-based light index");
        const auto light = lights[*selected].text;
        auto& environment = model.environment.emplace();
        const auto faceSize = index(property(light, "specularImageSize"));
        require(faceSize && std::has_single_bit(*faceSize), "invalid environment face size");
        environment.faceSize = *faceSize;
        const auto mips = gltfJsonArray(property(light, "specularImages").text);
        require(!mips.empty() && mips.size() <= std::bit_width(*faceSize),
                "invalid count of environment mips");
        for (const auto& mip : mips)
        {
            const auto faces = gltfJsonArray(mip.text);
            auto& result = environment.mips.emplace_back();
            require(faces.size() == result.size(), "environment mip needs six faces");
            for (size_t i = 0; i < faces.size(); ++i)
            {
                const auto image = index(faces[i]);
                require(image && *image < data->images_count, "invalid environment face image");
                result[i] = imageSource(&data->images[*image], {});
            }
        }
        const auto coefficients = gltfJsonArray(property(light, "irradianceCoefficients").text);
        require(coefficients.size() == environment.irradiance.size(),
                "environment needs nine irradiance coefficients");
        for (size_t i = 0; i < coefficients.size(); ++i)
            environment.irradiance[i] = gltf::jsonVector<3>(coefficients[i]);
        if (const auto value = gltfJsonProperty(light, "intensity"))
        {
            environment.intensity = gltf::jsonNumber(*value);
            require(environment.intensity >= 0.0f, "invalid environment intensity");
        }
        if (const auto value = gltfJsonProperty(light, "rotation"))
        {
            const auto rotation = gltf::jsonVector<4>(*value);
            const float length = glm::length(rotation);
            require(std::isfinite(length) && length > 0.0f, "invalid environment rotation");
            environment.rotation =
                glm::quat(rotation.w, rotation.x, rotation.y, rotation.z) / length;
        }
    }
}

void GltfImporter::readNodes(const cgltf_scene& scene)
{
    require(data->nodes_count <= UINT32_MAX, "too many scene nodes");
    sceneIndices.resize(data->nodes_count, noParentNode);
    std::vector<std::pair<const cgltf_node*, uint32_t>> nodes;
    for (cgltf_size i = 0; i < scene.nodes_count; ++i)
        nodes.emplace_back(scene.nodes[i], noParentNode);
    while (!nodes.empty())
    {
        const auto [node, parent] = nodes.back();
        nodes.pop_back();
        auto& nodeIndex = sceneIndices[cgltf_node_index(data.get(), node)];
        require(nodeIndex == noParentNode, "repeated scene node");
        nodeIndex = static_cast<uint32_t>(model.scene.nodes.size());
        auto& sceneNode = model.scene.nodes.emplace_back();
        sceneNode.parent = parent;
        if (const auto* extension = gltf::findExtension({node->extensions, node->extensions_count},
                                                        "KHR_node_visibility"))
            if (const auto value = gltfJsonProperty(extension->data, "visible"))
            {
                require(!value->isString && (value->text == "true" || value->text == "false"),
                        "invalid node visibility");
                sceneNode.visible = value->text == "true";
            }
        model.scene.restVisibility.push_back(
            sceneNode.visible && (parent == noParentNode || model.scene.restVisibility[parent]));
        if (node->has_matrix)
            sceneNode.matrix = glm::make_mat4(node->matrix);
        else
        {
            const auto& q = node->rotation;
            const auto rotation = glm::quat(q[3], q[0], q[1], q[2]);
            const float length = glm::length(rotation);
            require(std::isfinite(length) && length > 0.0f, "invalid node rotation");
            sceneNode.transform = {glm::make_vec3(node->translation), rotation / length,
                                   glm::make_vec3(node->scale)};
        }
        const auto local = sceneNode.matrix ? *sceneNode.matrix : sceneNode.transform.matrix();
        const auto transform =
            parent == noParentNode ? local : model.scene.restWorld[parent] * local;
        require(std::ranges::all_of(std::span(glm::value_ptr(transform), 16),
                                    [](float value)
                                    {
                                        return std::isfinite(value);
                                    }),
                "invalid node transform");
        model.scene.restWorld.push_back(transform);
        if (const auto* light = node->light)
        {
            require(light->type == cgltf_light_type_directional ||
                        light->type == cgltf_light_type_point ||
                        light->type == cgltf_light_type_spot,
                    "invalid punctual light type");
            const auto type = light->type == cgltf_light_type_directional
                                  ? PunctualLightType::Directional
                              : light->type == cgltf_light_type_spot ? PunctualLightType::Spot
                                                                     : PunctualLightType::Point;
            require(std::ranges::all_of(light->color,
                                        [](float value)
                                        {
                                            return value >= 0.0f && value <= 1.0f;
                                        }) &&
                        std::isfinite(light->intensity) && light->intensity >= 0.0f &&
                        std::isfinite(light->range) && light->range >= 0.0f,
                    "invalid punctual light parameters");
            const float inner = light->spot_inner_cone_angle, outer = light->spot_outer_cone_angle;
            require(type != PunctualLightType::Spot ||
                        (inner >= 0.0f && inner < outer && outer <= glm::radians(90.0f)),
                    "invalid spot light cone");
            model.scene.lights.push_back({nodeIndex,
                                          type,
                                          glm::make_vec3(light->color),
                                          light->intensity,
                                          light->range,
                                          {std::cos(inner), std::cos(outer)}});
        }
        sceneSources.push_back(node);
        for (cgltf_size i = 0; i < node->children_count; ++i)
            nodes.emplace_back(node->children[i], nodeIndex);
    }
}

ImportedModel importGltf(const std::filesystem::path& source, AssetDependencies& dependencies,
                         const ImportProgress& progress)
{
    if (progress)
        progress(ImportStage::Reading);
    auto data = parseGltf(fileOptions(), pathUtf8(source));
    const auto expected =
        fileExtension(source) == ".glb" ? cgltf_file_type_glb : cgltf_file_type_gltf;
    if (data->file_type != expected)
        throw std::runtime_error("Model contents do not match the file extension.");

    return GltfImporter(std::move(data), source, dependencies, progress).load();
}
