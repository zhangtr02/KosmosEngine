#include "GltfData.h"

#include <draco/compression/decode.h>
#include <meshoptimizer.h>
#include <numeric>

namespace gltf
{
static bool decodeMeshoptView(cgltf_data& data, cgltf_buffer_view& view)
{
    const auto& compressed = view.meshopt_compression;
    if (!compressed.buffer || !compressed.buffer->data || !compressed.size || !compressed.count ||
        !compressed.stride || view.size % compressed.stride != 0 ||
        view.size / compressed.stride != compressed.count ||
        compressed.offset > compressed.buffer->size ||
        compressed.size > compressed.buffer->size - compressed.offset)
        return false;

    const auto* bytes = static_cast<const uint8_t*>(compressed.buffer->data) + compressed.offset;
    // cgltf owns this override and releases it with the rest of the model buffers.
    auto* decoded = data.memory.alloc_func(data.memory.user_data, view.size);
    if (!decoded)
        throw std::bad_alloc();
    view.data = decoded;
    const auto count = compressed.count, stride = compressed.stride;
    int result;
    switch (compressed.mode)
    {
    case cgltf_meshopt_compression_mode_attributes:
        result = meshopt_decodeVertexBuffer(decoded, count, stride, bytes, compressed.size);
        break;
    case cgltf_meshopt_compression_mode_triangles:
        result = meshopt_decodeIndexBuffer(decoded, count, stride, bytes, compressed.size);
        break;
    case cgltf_meshopt_compression_mode_indices:
        result = meshopt_decodeIndexSequence(decoded, count, stride, bytes, compressed.size);
        break;
    default:
        return false;
    }
    if (result != 0)
        return false;

    switch (compressed.filter)
    {
    case cgltf_meshopt_compression_filter_none:
        break;
    case cgltf_meshopt_compression_filter_octahedral:
        meshopt_decodeFilterOct(decoded, count, stride);
        break;
    case cgltf_meshopt_compression_filter_quaternion:
        meshopt_decodeFilterQuat(decoded, count, stride);
        break;
    case cgltf_meshopt_compression_filter_exponential:
        meshopt_decodeFilterExp(decoded, count, stride);
        break;
    case cgltf_meshopt_compression_filter_color:
        meshopt_decodeFilterColor(decoded, count, stride);
        break;
    default:
        return false;
    }
    return true;
}

bool decodeMeshopt(cgltf_data& data, bool required, const ImportProgress& progress)
{
    for (auto& view : std::span(data.buffer_views, data.buffer_views_count))
    {
        if (!view.has_meshopt_compression)
            continue;
        if (progress)
            progress(ImportStage::BuildingMeshes);
        if (decodeMeshoptView(data, view))
            continue;
        // Optional compression may ship a usable uncompressed buffer.
        if (required || !view.buffer || !view.buffer->data)
            return false;
        if (view.data)
            data.memory.free_func(data.memory.user_data, view.data);
        view.data = nullptr;
    }
    return true;
}

draco::DataType dracoDataType(cgltf_component_type type)
{
    switch (type)
    {
    case cgltf_component_type_r_8:
        return draco::DT_INT8;
    case cgltf_component_type_r_8u:
        return draco::DT_UINT8;
    case cgltf_component_type_r_16:
        return draco::DT_INT16;
    case cgltf_component_type_r_16u:
        return draco::DT_UINT16;
    case cgltf_component_type_r_32u:
        return draco::DT_UINT32;
    case cgltf_component_type_r_32f:
        return draco::DT_FLOAT32;
    default:
        return draco::DT_INVALID;
    }
}

bool PrimitiveData::decode(size_t vertexCount, size_t indexCount, bool required)
{
    if (decodeDraco(vertexCount, indexCount))
        return true;
    mesh.reset();
    const auto hasData = [](const cgltf_accessor* accessor)
    {
        return accessor && (accessor->is_sparse || (accessor->buffer_view &&
                                                    cgltf_buffer_view_data(accessor->buffer_view)));
    };
    if (required || (source.indices && !hasData(source.indices)))
        return false;
    for (const auto& attribute : std::span(source.attributes, source.attributes_count))
        if (!hasData(attribute.data))
            return false;
    return true;
}

bool PrimitiveData::decodeDraco(size_t vertexCount, size_t indexCount)
{
    if (!source.has_draco_mesh_compression)
        return true;
    const auto* view = source.draco_mesh_compression.buffer_view;
    if (!view || !view->buffer || view->offset > view->buffer->size || !view->size ||
        view->size > view->buffer->size - view->offset)
        return false;
    const auto* bytes = cgltf_buffer_view_data(view);
    if (!bytes)
        return false;
    draco::DecoderBuffer buffer;
    buffer.Init(reinterpret_cast<const char*>(bytes), view->size);
    auto decoded = draco::Decoder().DecodeMeshFromBuffer(&buffer);
    if (!decoded.ok())
        return false;
    mesh = std::move(decoded).value();
    return mesh && mesh->num_points() == vertexCount && mesh->num_faces() == indexCount / 3;
}

bool PrimitiveData::readIndices(std::span<uint32_t> indices) const
{
    const auto* accessor = source.indices;
    if (!mesh)
    {
        if (!accessor)
        {
            std::iota(indices.begin(), indices.end(), 0u);
            return true;
        }
        auto base = *accessor;
        base.is_sparse = false;
        if (base.buffer_view)
        {
            if (cgltf_accessor_unpack_indices(&base, indices.data(), sizeof(uint32_t),
                                              indices.size()) != indices.size())
                return false;
        }
        else
            std::ranges::fill(indices, 0u);
        return applySparse(*accessor,
                           [&](const auto& values, size_t row, size_t target)
                           {
                               indices[target] =
                                   static_cast<uint32_t>(cgltf_accessor_read_index(&values, row));
                               return true;
                           });
    }
    if (!accessor || indices.size() != size_t(mesh->num_faces()) * 3)
        return false;
    const uint32_t limit = accessor->component_type == cgltf_component_type_r_8u    ? UINT8_MAX
                           : accessor->component_type == cgltf_component_type_r_16u ? UINT16_MAX
                                                                                    : UINT32_MAX;
    for (uint32_t i = 0; i < mesh->num_faces(); ++i)
    {
        const auto& face = mesh->face(draco::FaceIndex(i));
        for (size_t corner = 0; corner < 3; ++corner)
        {
            const auto index = face[corner].value();
            if (index > limit)
                return false;
            indices[static_cast<size_t>(i) * 3 + corner] = index;
        }
    }
    return true;
}

} // namespace gltf
