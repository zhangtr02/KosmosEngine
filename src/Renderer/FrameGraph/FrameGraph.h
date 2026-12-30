#pragma once

#include "TexturePool.h"
#include <cstdint>
#include <functional>
#include <vector>
#include <vulkan/vulkan.h>

class FrameProfiler;

// One frame, one command buffer, one writer per image layer.
class FrameGraph
{
  public:
    explicit FrameGraph(TexturePool& pool) : pool_(pool) {}

    struct Texture
    {
        uint32_t index = UINT32_MAX;
    };
    enum class Usage
    {
        Discard,
        ColorAttachment,
        DepthAttachment,
        DepthReadOnly,
        FragmentSample,
        DescriptorOnly, // Valid sampled layout for a bound but unused texture.
        ComputeSample,
        ShadowSample,
        TransferSource,
        Present
    };

    class Pass
    {
      public:
        Pass& read(Texture texture, Usage usage = Usage::FragmentSample);
        Pass& write(Texture texture, Usage usage = Usage::ColorAttachment);
        void sideEffect() { required = true; }

      private:
        friend class FrameGraph;
        struct Access
        {
            Texture texture;
            Usage usage;
        };
        const char* name;
        std::function<void()> record;
        std::vector<Access> accesses;
        std::vector<VkImageMemoryBarrier2> barriers;
        bool required = false;
        bool active = false;
    };

    // Frame-local contents start undefined. Imports can carry data across frames.
    Texture createTexture(const char* name, const TextureDesc& desc);
    // Resolve a live transient or imported texture after compile().
    const VulkanImage& image(Texture texture) const;
    Texture importTexture(const char* name, VulkanImage image, Usage initial, uint32_t layer = 0);

    // The returned pass is valid until the next addPass().
    // Setup is immediate. The callback runs later, only if the pass survives compilation.
    Pass& addPass(const char* name, std::function<void()> record);
    void present(Texture output);
    void compile();
    void execute(VkCommandBuffer command, FrameProfiler& profiler) const;

  private:
    struct Resource
    {
        const char* name;
        TextureDesc desc{};
        VulkanImage imported{}; // Borrowed for the duration of the frame.
        uint32_t layer{};
        Usage initial = Usage::Discard;
        bool written = false;
        uint32_t slot = UINT32_MAX;
        uint32_t first = UINT32_MAX;
        uint32_t last = UINT32_MAX;
        VkPipelineStageFlags2 sampleStages = 0;
    };

    Texture addTexture(Resource resource);
    void allocateTextures();
    void buildBarriers();
    TexturePool& pool_;
    std::vector<Resource> resources_;
    std::vector<Pass> passes_;
};
