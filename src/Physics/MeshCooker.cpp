#include "MeshCooker.h"
#include "Assets/Model/CollisionMesh.h"
#include "Assets/CookedFile.h"
#include "Physics/Jolt/JoltMesh.h"
#include <Jolt/Core/StreamWrapper.h>
#include <Jolt/Core/UnorderedMap.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <chrono>
#include <sstream>
#include <stdexcept>

namespace
{
using Clock = std::chrono::steady_clock;
using Shape = JPH::Shape;
constexpr size_t maxShapeBytes = 512ull << 20;

uint64_t shapeVersion()
{
    using JPH::uint64;
    return JPH_VERSION_ID;
}

CacheKey meshKey(const CollisionMesh& mesh)
{
    // JPH_VERSION_ID includes Jolt's build features. Bump the recipe for changes to cooking.
    using JPH::uint64;
    constexpr uint64_t recipe = 1;
    constexpr uint64_t config[] = {recipe, JPH_VERSION_ID, sizeof(void*)};
    // Hash packed mesh data including part transforms. Scene placement stays outside the key.
    static_assert(sizeof(glm::vec3) == 3 * sizeof(float));
    static_assert(sizeof(CollisionMesh::Part) == 2 * sizeof(uint32_t) + 16 * sizeof(float));
    return {"Physics",
            {std::as_bytes(std::span(config)), std::as_bytes(std::span(mesh.positions)),
             std::as_bytes(std::span(mesh.indices)), std::as_bytes(std::span(mesh.parts))}};
}

JPH::ShapeRefC deserialize(std::string data)
{
    std::istringstream input(std::move(data), std::ios::binary);
    JPH::StreamInWrapper stream(input);
    Shape::IDToShapeMap shapes;
    Shape::IDToMaterialMap materials;
    const auto shape = Shape::sRestoreWithChildren(stream, shapes, materials);
    if (shape.IsValid() && shape.Get() && !stream.IsFailed() &&
        shape.Get()->GetSubType() == JPH::EShapeSubType::Mesh && input.peek() == EOF)
        return shape.Get();
    throw std::runtime_error("Invalid cooked mesh shape");
}

std::string serialize(const Shape& shape)
{
    std::ostringstream output(std::ios::binary);
    JPH::StreamOutWrapper stream(output);
    Shape::ShapeToIDMap shapes;
    Shape::MaterialToIDMap materials;
    shape.SaveWithChildren(stream, shapes, materials);
    if (stream.IsFailed() || output.view().size() > maxShapeBytes)
        throw std::runtime_error("Cannot serialize mesh shape");
    return std::move(output).str();
}

JPH::ShapeRefC restore(const DerivedDataCache& cache, const CacheKey& key)
{
    try
    {
        if (auto data = cache.read(key, maxShapeBytes); data && !data->empty())
            return deserialize(std::move(*data));
    }
    catch (const std::exception&)
    {
    }
    return {};
}

bool store(const DerivedDataCache& cache, const CacheKey& key, const Shape& shape)
{
    try
    {
        return cache.write(key, serialize(shape));
    }
    catch (const std::exception&)
    {
        return false;
    }
}

JPH::TriangleList collectTriangles(const CollisionMesh& mesh)
{
    size_t count = 0;
    for (const auto& part : mesh.parts)
        count += part.indexCount / 3;

    JPH::TriangleList faces;
    faces.reserve(count);
    for (const auto& part : mesh.parts)
    {
        const bool mirrored = glm::determinant(glm::mat3(part.transform)) < 0;
        const auto point = [&](uint32_t index)
        {
            const auto p = part.transform * glm::vec4(mesh.positions[mesh.indices[index]], 1);
            return JPH::Float3(p.x, p.y, p.z);
        };
        for (uint32_t i = part.firstIndex; i < part.firstIndex + part.indexCount; i += 3)
            faces.emplace_back(point(i), point(i + (mirrored ? 2 : 1)),
                               point(i + (mirrored ? 1 : 2)));
    }

    return faces;
}

JPH::ShapeRefC cook(const CollisionMesh& mesh)
{
    // Weld positions across UV, normal and material seams before computing active edges.
    JPH::MeshShapeSettings settings(collectTriangles(mesh));
    if (settings.mIndexedTriangles.empty())
        throw std::runtime_error("Mesh contains no valid collision triangles");
    const auto result = settings.Create();
    if (result.HasError())
        throw std::runtime_error(result.GetError().c_str());
    return result.Get();
}
} // namespace

PhysicsShapeCache::Entry loadOrCookMesh(const CollisionMesh& mesh, const DerivedDataCache& cache)
{
    using Source = PhysicsShapeCache::Source;
    const auto start = Clock::now();
    const auto key = meshKey(mesh);
    auto physics = std::make_shared<PhysicsMesh>();
    PhysicsShapeCache::Entry entry;
    physics->shape = restore(cache, key);
    if (physics->shape)
        entry.source = Source::Hit;
    else
    {
        const auto beginCook = Clock::now();
        physics->shape = cook(mesh);
        entry.buildSeconds = std::chrono::duration<double>(Clock::now() - beginCook).count();
        entry.source = store(cache, key, *physics->shape) ? Source::Built : Source::NotStored;
    }
    const auto stats = physics->shape->GetStats();
    entry.mesh = std::move(physics);
    entry.triangles = stats.mNumTriangles;
    entry.bytes = stats.mSizeBytes;
    entry.totalSeconds = std::chrono::duration<double>(Clock::now() - start).count();
    return entry;
}

std::string saveCookedMesh(const CollisionMesh& mesh, const DerivedDataCache& cache,
                           const std::filesystem::path& directory)
{
    initializeJolt();
    const auto entry = loadOrCookMesh(mesh, cache);
    return CookedFile::write(directory, shapeVersion(), serialize(*entry.mesh->shape));
}

PhysicsShapeCache::Entry loadCookedMesh(const std::filesystem::path& file)
{
    auto physics = std::make_shared<PhysicsMesh>();
    physics->shape = deserialize(CookedFile::read(file, shapeVersion(), maxShapeBytes));
    const auto stats = physics->shape->GetStats();
    PhysicsShapeCache::Entry entry;
    entry.source = PhysicsShapeCache::Source::Cooked;
    entry.mesh = std::move(physics);
    entry.triangles = stats.mNumTriangles;
    entry.bytes = stats.mSizeBytes;
    return entry;
}
