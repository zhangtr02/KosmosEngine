add_library(KosmosAssets STATIC
    AssetManager.cpp AssetManager.h
    AssetPath.h
    CookedFile.cpp CookedFile.h
    ImportProgress.h
    Cache/CacheKey.cpp Cache/CacheKey.h
    Cache/DerivedDataCache.cpp Cache/DerivedDataCache.h
    Cache/ModelCache.cpp Cache/ModelCache.h
    Cache/TextureCache.cpp Cache/TextureCache.h
    Importers/AssetDependencies.h
    Importers/ModelImporter.cpp Importers/ModelImporter.h
    Importers/Fbx/FbxAnimation.cpp
    Importers/Fbx/FbxGeometry.cpp
    Importers/Fbx/FbxImporter.cpp Importers/Fbx/FbxImporter.h
    Importers/Fbx/FbxMaterials.cpp
    Importers/Gltf/CgltfAdapter.cpp Importers/Gltf/CgltfAdapter.h
    Importers/Gltf/GltfAnimation.cpp
    Importers/Gltf/GltfData.cpp Importers/Gltf/GltfData.h
    Importers/Gltf/GltfGeometry.cpp
    Importers/Gltf/GltfImporter.cpp Importers/Gltf/GltfImporter.h
    Importers/Gltf/GltfMaterials.cpp
    Model/AnimationClip.h
    Model/CollisionMesh.cpp Model/CollisionMesh.h
    Model/ImportedModel.cpp Model/ImportedModel.h
    Model/Material.h
    Model/Mesh.cpp Model/Mesh.h
    Model/ModelAsset.h
    Model/ModelHandle.h
    Model/ModelScene.cpp Model/ModelScene.h
    Model/ModelSerializer.cpp Model/ModelSerializer.h
    Model/TangentGenerator.cpp Model/TangentGenerator.h
    Textures/TextureCompressor.cpp Textures/TextureCompressor.h
    Textures/TextureData.cpp Textures/TextureData.h
    Textures/TextureDecoder.cpp Textures/TextureDecoder.h
    Textures/TextureLoader.cpp Textures/TextureLoader.h
    Textures/TextureProcessing.cpp Textures/TextureProcessing.h
    Textures/TextureSerializer.cpp Textures/TextureSerializer.h
    Textures/TextureSource.h
    ${PROJECT_SOURCE_DIR}/3rdparty/stb_image.cpp ${PROJECT_SOURCE_DIR}/3rdparty/ufbx/ufbx.c
)
target_include_directories(KosmosAssets SYSTEM PRIVATE ${Stb_INCLUDE_DIR} ${CGLTF_INCLUDE_DIR}
    ${PROJECT_SOURCE_DIR}/3rdparty/ufbx)
target_compile_features(KosmosAssets PRIVATE c_std_99)
target_link_libraries(KosmosAssets PUBLIC KosmosMath
    PRIVATE basisu::basisu_encoder draco::draco meshoptimizer::meshoptimizer
        mikktspace::mikktspace WebP::webpdecoder xxHash::xxhash nlohmann_json::nlohmann_json)
