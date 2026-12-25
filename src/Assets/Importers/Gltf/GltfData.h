#pragma once

#include "Assets/ImportProgress.h"
#include "Assets/Model/ImportedModel.h"

#include <cgltf.h>
#include <draco/mesh/mesh.h>
#include <glm/gtc/type_ptr.hpp>
#include <span>

// Read all glTF streams through the same interface, regardless of their storage.
namespace gltf
{
bool decodeMeshopt(cgltf_data& data, bool required, const ImportProgress& progress);
draco::DataType dracoDataType(cgltf_component_type type);

template <typename Apply> bool applySparse(const cgltf_accessor& accessor, Apply apply)
{
    if (!accessor.is_sparse)
        return true;

    const auto& sparse = accessor.sparse;
    cgltf_accessor keys{};
    keys.type = cgltf_type_scalar;
    keys.component_type = sparse.indices_component_type;
    keys.count = sparse.count;
    keys.offset = sparse.indices_byte_offset;
    keys.buffer_view = sparse.indices_buffer_view;
    keys.stride = cgltf_component_size(keys.component_type);

    // Sparse replacement values are packed even when the base accessor is interleaved.
    auto values = accessor;
    values.is_sparse = false;
    values.count = sparse.count;
    values.offset = sparse.values_byte_offset;
    values.buffer_view = sparse.values_buffer_view;
    values.stride = cgltf_calc_size(values.type, values.component_type);

    const auto hasData = [](const cgltf_accessor& packed)
    {
        const auto* view = packed.buffer_view;
        return view && packed.stride && packed.offset <= view->size &&
               packed.count <= (view->size - packed.offset) / packed.stride &&
               cgltf_buffer_view_data(view);
    };
    if (!hasData(keys) || !hasData(values))
        return false;

    size_t previous = 0;
    for (size_t i = 0; i < sparse.count; ++i)
    {
        const auto target = cgltf_accessor_read_index(&keys, i);
        if (target >= accessor.count || (i != 0 && target <= previous) || !apply(values, i, target))
            return false;
        previous = target;
    }
    return true;
}

// Signed normalized integers have one extra negative value (-128 or -32768).
inline void clampNormalized(const cgltf_accessor& accessor, float* dst, size_t components)
{
    if (accessor.normalized && (accessor.component_type == cgltf_component_type_r_8 ||
                                accessor.component_type == cgltf_component_type_r_16))
        for (auto& value : std::span(dst, components))
            value = std::max(value, -1.0f);
}

template <typename ComponentPointer>
bool readAccessor(const cgltf_accessor& accessor, size_t count, ComponentPointer output)
{
    if (count != accessor.count)
        return false;
    auto base = accessor;
    base.is_sparse = false;
    const auto components = cgltf_num_components(accessor.type);
    const auto read = [&](const cgltf_accessor& values, size_t row, size_t target)
    {
        auto* dst = output(target);
        if (!cgltf_accessor_read_float(&values, row, dst, components))
            return false;
        clampNormalized(values, dst, components);
        return true;
    };
    for (size_t i = 0; i < count; ++i)
        if (!read(base, i, i))
            return false;
    return applySparse(accessor, read);
}

struct PrimitiveData
{
    const cgltf_primitive& source;

    explicit PrimitiveData(const cgltf_primitive& primitive) : source(primitive) {}
    bool compressed() const { return mesh != nullptr; }

    bool decode(size_t vertexCount, size_t indexCount, bool required);
    bool readIndices(std::span<uint32_t> indices) const;

    template <typename ComponentPointer>
    bool read(const cgltf_accessor& accessor, cgltf_attribute_type type, int set,
              ComponentPointer output) const
    {
        const auto components = cgltf_num_components(accessor.type);
        const auto& extension = source.draco_mesh_compression;
        const auto mappings = std::span(extension.attributes, extension.attributes_count);
        const auto mapping =
            std::ranges::find_if(mappings,
                                 [&](const cgltf_attribute& attribute)
                                 {
                                     return attribute.type == type && attribute.index == set;
                                 });
        if (!mesh || mapping == mappings.end())
            return readAccessor(accessor, accessor.count, output);

        const auto* attribute = mesh->GetAttributeByUniqueId(mapping->draco_id);
        if (!attribute || attribute->num_components() != components ||
            attribute->data_type() != dracoDataType(accessor.component_type))
            return false;
        draco::GeometryAttribute values = *attribute;
        values.set_normalized(accessor.normalized != 0);
        for (uint32_t i = 0; i < accessor.count; ++i)
        {
            auto* dst = output(i);
            const auto index = attribute->mapped_index(draco::PointIndex(i));
            if (index.value() >= attribute->size() ||
                !values.ConvertValue(index, static_cast<int8_t>(components), dst))
                return false;
            clampNormalized(accessor, dst, components);
        }
        return true;
    }

    template <typename Vector>
    bool read(const cgltf_accessor* accessor, cgltf_attribute_type type, std::span<Vertex> vertices,
              Vector Vertex::* member) const
    {
        return !accessor || read(*accessor, type, 0,
                                 [&](size_t i)
                                 {
                                     return glm::value_ptr(vertices[i].*member);
                                 });
    }

  private:
    bool decodeDraco(size_t vertexCount, size_t indexCount);
    std::unique_ptr<draco::Mesh> mesh;
};
} // namespace gltf
