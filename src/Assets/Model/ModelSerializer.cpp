#include "ModelSerializer.h"
#include "Assets/AssetPath.h"
#include "Assets/CookedFile.h"
#include "Core/BinaryArchive.h"
#include <array>
#include <cstring>
#include <span>

namespace
{
namespace fs = std::filesystem;

void require(bool valid)
{
    if (!valid)
        throw std::runtime_error("Invalid cached model");
}

// Version 2 stored native structs. Keep their layout, but never let unspecified
// padding change a cooked file's content ID. On read, discard the old padding.
template <class Archive> void serializeMaterialValues(Archive& ar, MaterialValues& m)
{
    std::array<uint8_t, 3> padding{};
    ar(m.baseColorFactor, m.emissiveFactor, m.emissiveStrength, m.normalScale, m.metallicFactor,
       m.roughnessFactor, m.occlusionStrength, m.alphaCutoff, m.uv, m.advanced, m.gpuIndex,
       m.animatedUv, padding);
}

template <class Archive> void serializeMaterial(Archive& ar, Material& m)
{
    serializeMaterialValues(ar, m);
    uint16_t padding{};
    for (auto& texture : m.textures)
    {
        auto& s = texture.sampler;
        ar(texture.image, s.wrapU, s.wrapV, s.mip, s.nearestMin, s.nearestMag, padding);
    }
    ar(m.alphaMode, m.doubleSided, m.unlit, padding);
}

template <class Archive> void serializeLight(Archive& ar, PunctualLight& light)
{
    std::array<uint8_t, 3> padding{};
    ar(light.node, light.type, light.color, light.intensity, light.range, light.coneCosines,
       light.localDirection, light.distanceDecay, light.castsShadows, padding,
       light.intensityScale);
}

template <class Archive>
void serialize(Archive& ar, ImportedModel& m, const fs::path& source,
               ModelSerializer::Format format)
{
    const auto directory = source.parent_path();
    ar(m.geometryKey, m.bounds, m.morphDeltas, m.advancedUvs, m.instanceTransforms);
    ar.sequence(m.primitives,
                [&](MeshPrimitive& p)
                {
                    ar(p.firstIndex, p.indexCount, p.vertexOffset, p.materialIndex, p.center,
                       p.node, p.skin, p.morphCount, p.firstInstance, p.instanceCount, p.topology,
                       p.hasNormals, p.flatMorphNormals, p.deriveTangent, p.variants,
                       p.defaultMaterial);
                });

    // An external reference is relative to the model, not to the cache directory.
    // A glTF buffer view can alias the parser's allocation. Store only its encoded slice.
    const auto texture = [&](TextureSource& t)
    {
        ar(t.encoding, t.srgb, t.flatNormal, t.extent);
        std::string path;
        if constexpr (!Archive::reading)
        {
            if (!t.path.empty())
            {
                const auto relative = t.path.lexically_relative(directory);
                require(isLocalAssetPath(relative));
                path = pathUtf8(relative);
            }
        }
        ar(path);
        // Cooked environment faces are embedded raw RGBD. Never reopen a source file here.
        if (format == ModelSerializer::Format::Cooked)
            require(path.empty() && t.encoding == TextureEncoding::Rgba8);
        if constexpr (Archive::reading)
        {
            if (!path.empty())
            {
                t.path = resolveAssetFile(directory, utf8Path(path));
                require(!t.path.empty());
            }
        }
        uint64_t size = t.embedded.size;
        ar(size);
        if (format == ModelSerializer::Format::Cooked)
            require(size > 0);
        if (!size)
            return;
        if constexpr (Archive::reading)
        {
            const auto bytes = ar.take(size);
            auto data = std::make_shared_for_overwrite<uint8_t[]>(bytes.size());
            std::memcpy(data.get(), bytes.data(), bytes.size());
            t.embedded = {{data, data.get()}, bytes.size()};
        }
        else
            ar.append(t.embedded.data.get(), size);
    };
    if (format == ModelSerializer::Format::Cache)
        ar.sequence(m.textures, texture);
    else
        ar.sequence(m.textures,
                    [&](TextureSource& t)
                    {
                        // Only the sampling metadata and a payload ID survive the cook.
                        std::string id;
                        if constexpr (!Archive::reading)
                            id = pathUtf8(t.path);
                        ar(t.srgb, t.flatNormal, id);
                        if constexpr (Archive::reading)
                            if (!id.empty())
                            {
                                t.encoding = TextureEncoding::Cooked;
                                t.path = CookedFile::path(directory.parent_path() / "Textures", id);
                            }
                    });
    ar.sequence(m.materials,
                [&](Material& item)
                {
                    serializeMaterial(ar, item);
                });
    ar.optional(m.environment,
                [&](EnvironmentSource& env)
                {
                    ar(env.faceSize, env.intensity, env.rotation, env.irradiance);
                    ar.sequence(env.mips,
                                [&](auto& faces)
                                {
                                    for (auto& face : faces)
                                        texture(face);
                                });
                });
    if (format == ModelSerializer::Format::Cache)
        ar.optional(m.xmp,
                    [&](XmpMetadata& xmp)
                    {
                        ar(xmp.title, xmp.author, xmp.description);
                    });

    auto& s = m.scene;
    ar(s.restWorld, s.restVisibility, s.restJoints, s.restWeights);
    ar.sequence(s.restMaterials,
                [&](MaterialValues& item)
                {
                    serializeMaterialValues(ar, item);
                });
    ar(s.gpuMaterialCount);
    ar.sequence(s.materialVariants,
                [&](auto& name)
                {
                    ar(name);
                });
    ar.sequence(s.nodes,
                [&](ModelNode& node)
                {
                    ar(node.parent, node.transform, node.visible, node.morphOffset,
                       node.morphBounds);
                    ar(node.matrix, node.meshBounds);
                });
    ar.sequence(s.joints,
                [&](SkinJoint& joint)
                {
                    ar(joint.node, joint.inverseBind, joint.morphNode);
                    ar(joint.meshBounds);
                });
    ar.sequence(s.lights,
                [&](PunctualLight& item)
                {
                    serializeLight(ar, item);
                });
    ar.sequence(s.clips,
                [&](AnimationClip& clip)
                {
                    ar(clip.name, clip.duration);
                    ar.sequence(clip.tracks,
                                [&](AnimationTrack& track)
                                {
                                    ar(track.binding, track.interpolation, track.times,
                                       track.values, track.weightValues);
                                });
                });
    if constexpr (!Archive::reading)
        ar.reserve(m.vertices.size() * sizeof(Vertex) + m.indices.size() * sizeof(uint32_t) +
                   2 * sizeof(uint32_t));
    ar(m.vertices, m.indices);
}

// Check references before collision construction and renderer uploads consume them.
void validate(const ImportedModel& m)
{
    const auto& s = m.scene;
    require(s.nodes.size() == s.restWorld.size() && s.nodes.size() == s.restVisibility.size() &&
            s.joints.size() == s.restJoints.size() && m.materials.size() == s.restMaterials.size());
    for (size_t i = 0; i < s.nodes.size(); ++i)
        require(s.nodes[i].parent == noParentNode || s.nodes[i].parent < i);
    for (const auto& joint : s.joints)
        require(joint.node < s.nodes.size() &&
                (joint.morphNode == noParentNode || joint.morphNode < s.nodes.size()));
    for (const auto& light : s.lights)
        require(light.node < s.nodes.size());
    for (const auto& mat : m.materials)
        for (const auto& slot : mat.textures)
            require(slot.image < m.textures.size());
    for (const auto& p : m.primitives)
    {
        require(p.node < s.nodes.size() && p.materialIndex < m.materials.size() &&
                p.topology < PrimitiveTopology::Count &&
                uint64_t(p.firstIndex) + p.indexCount <= m.indices.size() &&
                (p.skin == noSkin || p.skin < s.joints.size()) &&
                (!p.firstInstance ||
                 uint64_t(p.firstInstance - 1) + p.instanceCount <= m.instanceTransforms.size()));
        for (auto index : std::span(m.indices).subspan(p.firstIndex, p.indexCount))
        {
            const auto offset = uint64_t(int64_t(p.vertexOffset) + index);
            require(offset < m.vertices.size());
            if (!p.morphCount && p.skin == noSkin)
                continue;
            const auto& v = m.vertices[offset];
            require(uint64_t(v.morph[0]) + v.morph[1] <= m.morphDeltas.size() &&
                    uint64_t(s.nodes[p.node].morphOffset) + v.morph[1] <= s.restWeights.size());
            if (p.skin != noSkin)
                for (int i = 0; i < 4; ++i)
                    if (v.weights[i] > 0)
                        require(uint64_t(p.skin) + v.joints[i] < s.restJoints.size());
        }
    }
}
} // namespace

std::string ModelSerializer::encode(ImportedModel& model, const fs::path& source,
                                    ModelSerializer::Format format)
{
    std::string data;
    model.prepareGeometryKey();
    BinaryWriter writer(data);
    serialize(writer, model, source, format);
    return data;
}

ImportedModel ModelSerializer::decode(std::string_view bytes, const fs::path& source,
                                      ModelSerializer::Format format)
{
    ImportedModel model;
    BinaryReader reader(bytes);
    serialize(reader, model, source, format);
    require(reader.finished());
    validate(model);
    return model;
}
