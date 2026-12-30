add_library(KosmosRenderer STATIC
    RenderPipeline.cpp RenderPipeline.h
    Renderer.cpp Renderer.h
    DebugView.h RenderOptions.h
    RendererSettings.h
    ShaderTypes.h
    Frame/FrameContext.cpp Frame/FrameContext.h
    Frame/FrameHistory.cpp Frame/FrameHistory.h
    Frame/FrameResources.cpp Frame/FrameResources.h
    FrameGraph/FrameGraph.cpp FrameGraph/FrameGraph.h
    FrameGraph/TexturePool.cpp FrameGraph/TexturePool.h
    Lighting/Environment.cpp Lighting/Environment.h
    Lighting/LightClusters.cpp Lighting/LightClusters.h
    Lighting/Shadow.cpp Lighting/Shadow.h
    Lighting/SphericalHarmonics.cpp Lighting/SphericalHarmonics.h
    Passes/DepthPass.cpp
    Passes/MotionVectors.cpp
    Passes/ForwardPass.cpp
    Passes/GeometryPass.cpp Passes/GeometryPass.h
    Passes/GpuCulling.cpp Passes/GpuCulling.h
    Passes/PickingPass.cpp Passes/PickingPass.h
    PostProcess/ColorGrading.cpp PostProcess/ColorGrading.h
    PostProcess/Exposure.cpp PostProcess/Exposure.h
    PostProcess/PostProcess.cpp
    PostProcess/ScreenSpaceReflections.cpp
    PostProcess/TemporalAntiAliasing.cpp
    Profiling/FrameProfile.h
    Profiling/FrameProfiler.cpp Profiling/FrameProfiler.h
    Resources/Descriptors.cpp
    Resources/GpuGeometry.cpp Resources/GpuGeometry.h
    Resources/GpuMaterials.cpp Resources/GpuMaterials.h
    Resources/GpuModel.cpp Resources/GpuModel.h
    Resources/GpuSampler.cpp Resources/GpuSampler.h
    Resources/GpuTexture.cpp Resources/GpuTexture.h
    Resources/RenderTargets.cpp
    Scene/RenderQueue.cpp Scene/RenderQueue.h
    Scene/RenderScene.h
    Scene/RenderView.cpp Scene/RenderView.h
    Scene/Visibility.cpp Scene/Visibility.h
    Vulkan/VulkanAllocator.cpp Vulkan/VulkanAllocator.h
    Vulkan/VulkanContext.cpp Vulkan/VulkanContext.h
    Vulkan/VulkanOverlay.h
    Vulkan/VulkanPipelines.cpp Vulkan/VulkanPipelines.h
    Vulkan/VulkanResources.cpp
    Vulkan/VulkanSwapchain.cpp Vulkan/VulkanSwapchain.h
    Vulkan/VulkanTextureUpload.cpp Vulkan/VulkanTextureUpload.h
)
target_compile_definitions(KosmosRenderer PRIVATE GLFW_INCLUDE_NONE)
target_link_libraries(KosmosRenderer PUBLIC KosmosAnimation
    PRIVATE KosmosPlatform Vulkan::Vulkan glfw GPUOpen::VulkanMemoryAllocator)
