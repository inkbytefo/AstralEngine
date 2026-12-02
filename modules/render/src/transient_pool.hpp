#pragma once

#include "astral/core/result.hpp"
#include "astral/rhi/device.hpp"
#include "astral/rhi/types.hpp"

#include <cstdint>
#include <vector>

namespace astral::render::detail {

// Exact-descriptor transient texture & buffer pool with disjoint-lifetime reuse (ADR-008).
class TransientPool {
public:
    explicit TransientPool(rhi::IDevice& device) noexcept : device_(device) {}
    ~TransientPool() { release_all(); }

    TransientPool(const TransientPool&) = delete;
    TransientPool& operator=(const TransientPool&) = delete;

    void begin_frame() noexcept;
    void evict_unused(uint64_t max_idle_frames = 4U) noexcept;
    void release_all() noexcept;

    [[nodiscard]] core::Result<rhi::TextureHandle> acquire_texture(const rhi::TextureDesc& desc,
                                                                   uint32_t first_pass,
                                                                   uint32_t last_pass,
                                                                   bool& out_reused);

    [[nodiscard]] core::Result<rhi::BufferHandle> acquire_buffer(const rhi::BufferDesc& desc,
                                                                 uint32_t first_pass,
                                                                 uint32_t last_pass,
                                                                 bool& out_reused);

private:
    struct TextureEntry {
        rhi::TextureDesc desc;
        rhi::TextureHandle handle;
        std::vector<std::pair<uint32_t, uint32_t>> active_ranges;
        uint64_t last_used_frame = 0U;
    };

    struct BufferEntry {
        rhi::BufferDesc desc;
        rhi::BufferHandle handle;
        std::vector<std::pair<uint32_t, uint32_t>> active_ranges;
        uint64_t last_used_frame = 0U;
    };

    [[nodiscard]] static bool ranges_disjoint(const std::vector<std::pair<uint32_t, uint32_t>>& rs,
                                              uint32_t first, uint32_t last) noexcept;

    rhi::IDevice& device_;
    uint64_t frame_index_ = 0U;
    std::vector<TextureEntry> textures_;
    std::vector<BufferEntry> buffers_;
};

} // namespace astral::render::detail
