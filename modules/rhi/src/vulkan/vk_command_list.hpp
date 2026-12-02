#pragma once

#include "astral/rhi/command_list.hpp"

#include "vulkan/vk_bindless.hpp"
#include "vulkan/vk_types.hpp"

#include <functional>
#include <optional>
#include <vector>

namespace astral::rhi::vk {

// Thread-safe by-value handle snapshots (eliminates unlocked HandlePool pointer dereferences).
struct BufferSnapshot {
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t size = 0U;
};

struct TextureSnapshot {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    Format format = Format::Undefined;
    uint32_t width = 1U;
    uint32_t height = 1U;
    uint32_t depth = 1U;
};

struct PipelineSnapshot {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineBindPoint bind_point = VK_PIPELINE_BIND_POINT_GRAPHICS;
};

struct QueryPoolSnapshot {
    VkQueryPool pool = VK_NULL_HANDLE;
    uint32_t count = 0U;
};

struct ResourceLookup {
    std::function<std::optional<BufferSnapshot>(BufferHandle)> find_buffer;
    std::function<std::optional<TextureSnapshot>(TextureHandle)> find_texture;
    std::function<std::optional<PipelineSnapshot>(PipelineHandle)> find_pipeline;
    std::function<std::optional<QueryPoolSnapshot>(QueryPoolHandle)> find_query_pool;
    const BindlessHeap* bindless = nullptr;
};

// Vulkan 1.3 command list with Sync2 automatic barrier coalescing and Dynamic Rendering (ADR-006).
class VulkanCommandList final : public ICommandList {
public:
    VulkanCommandList() = default;

    void begin(VkCommandBuffer cmd, QueueType queue, const ResourceLookup& lookup) noexcept;
    void end() noexcept;
    void flush_barriers() noexcept;

    [[nodiscard]] VkCommandBuffer native() const noexcept { return cmd_; }
    [[nodiscard]] QueueType queue_type() const noexcept { return queue_; }
    [[nodiscard]] bool is_recording() const noexcept { return recording_; }

    void begin_debug_label(std::string_view label, math::Vec4 color) override;
    void end_debug_label() override;

    void barrier(std::span<const BufferBarrier> buffer_barriers,
                 std::span<const TextureBarrier> texture_barriers) override;

    void begin_rendering(const RenderingInfo& info) override;
    void end_rendering() override;

    void set_viewport(const Viewport& viewport) override;
    void set_scissor(const Scissor& scissor) override;

    void bind_pipeline(PipelineHandle pipeline) override;
    void push_constants(ShaderStage stages, uint32_t offset,
                        std::span<const uint8_t> data) override;
    void bind_vertex_buffer(uint32_t slot, BufferHandle buffer, uint64_t offset) override;
    void bind_index_buffer(BufferHandle buffer, bool is_uint32, uint64_t offset) override;

    void draw(uint32_t vertex_count, uint32_t instance_count, uint32_t first_vertex,
              uint32_t first_instance) override;
    void draw_indexed(uint32_t index_count, uint32_t instance_count, uint32_t first_index,
                      int32_t vertex_offset, uint32_t first_instance) override;
    void dispatch(uint32_t group_x, uint32_t group_y, uint32_t group_z) override;

    void copy_buffer(BufferHandle src, uint64_t src_offset, BufferHandle dst, uint64_t dst_offset,
                     uint64_t bytes) override;
    void copy_buffer_to_texture(BufferHandle src, TextureHandle dst,
                                const BufferTextureCopy& region) override;
    void copy_texture_to_buffer(TextureHandle src, BufferHandle dst,
                                const BufferTextureCopy& region) override;
    void blit_texture(TextureHandle src, TextureHandle dst, Filter filter) override;

    void reset_query_pool(QueryPoolHandle pool, uint32_t first, uint32_t count) override;
    void write_timestamp(QueryPoolHandle pool, uint32_t index, BarrierSync stage) override;

private:
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    QueueType queue_ = QueueType::Graphics;
    const ResourceLookup* lookup_ = nullptr;
    bool recording_ = false;
    bool in_rendering_ = false;
    bool graphics_bindless_bound_ = false;
    bool compute_bindless_bound_ = false;
    std::vector<VkBufferMemoryBarrier2> pending_buf_barriers_;
    std::vector<VkImageMemoryBarrier2> pending_img_barriers_;
};

} // namespace astral::rhi::vk
