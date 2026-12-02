#pragma once

#include "astral/core/allocator.hpp"
#include "astral/render/render_graph.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace astral::render::detail {

struct TexAccess {
    uint32_t id = kInvalidRGResource;
    uint32_t version = 0U;
    RGResourceUsage usage = RGResourceUsage::Undefined;
    bool is_write = false;
};

struct BufAccess {
    uint32_t id = kInvalidRGResource;
    uint32_t version = 0U;
    RGResourceUsage usage = RGResourceUsage::Undefined;
    bool is_write = false;
};

struct VirtualTexture {
    rhi::TextureDesc desc{};
    rhi::TextureHandle physical{};
    bool imported = false;
    bool captured = false;
    rhi::BarrierLayout initial_layout = rhi::BarrierLayout::Undefined;
    rhi::BarrierLayout final_layout = rhi::BarrierLayout::Undefined;
    uint32_t current_version = 0U;
    std::vector<uint32_t> version_writer_pass; // pass index producing each SSA version
    uint32_t first_pass = kInvalidRGResource;
    uint32_t last_pass = 0U;
};

struct VirtualBuffer {
    rhi::BufferDesc desc{};
    rhi::BufferHandle physical{};
    bool imported = false;
    uint32_t current_version = 0U;
    std::vector<uint32_t> version_writer_pass;
    uint32_t first_pass = kInvalidRGResource;
    uint32_t last_pass = 0U;
};

struct CaptureRequest {
    std::string pass_name;
    RGTextureHandle texture{};
    std::string output_png_path;
    uint32_t pass_index = kInvalidRGResource;
    rhi::BufferHandle readback_buffer{};
    uint32_t width = 0U;
    uint32_t height = 0U;
    rhi::Format format = rhi::Format::Undefined;
    rhi::BarrierLayout pre_layout = rhi::BarrierLayout::Undefined;
    rhi::BarrierSync pre_sync = rhi::BarrierSync::AllCommands;
    rhi::BarrierAccess pre_access = rhi::BarrierAccess::MemoryWrite;
};

// Arena-allocated POD barrier slice for a pass boundary (zero per-frame heap alloc).
struct PassBarrierBatch {
    rhi::TextureBarrier* tex_barriers = nullptr;
    uint32_t tex_count = 0U;
    rhi::BufferBarrier* buf_barriers = nullptr;
    uint32_t buf_count = 0U;
};

struct PassNode {
    std::string name;
    rhi::QueueType queue = rhi::QueueType::Graphics;
    RenderGraph::ExecuteFn execute;
    std::vector<TexAccess> tex_accesses;
    std::vector<BufAccess> buf_accesses;
    bool side_effect = false;
    bool alive = false;
    uint32_t timestamp_begin = kInvalidRGResource;
    uint32_t timestamp_end = kInvalidRGResource;
    PassBarrierBatch pre_barriers{};
};

struct RGCompiledData {
    std::vector<VirtualTexture> textures;
    std::vector<VirtualBuffer> buffers;
    std::vector<PassNode> passes;
    std::vector<CaptureRequest> captures;
    PassBarrierBatch epilogue_barriers{};
    rhi::QueryPoolHandle query_pool{};
    uint32_t query_pool_capacity = 0U;
    uint32_t queries_used = 0U;
    size_t executed_captures = 0U;
    std::vector<rhi::BufferHandle> frame_readback_buffers;
};

struct UsageSyncInfo {
    rhi::BarrierSync sync = rhi::BarrierSync::None;
    rhi::BarrierAccess access = rhi::BarrierAccess::None;
    rhi::BarrierLayout layout = rhi::BarrierLayout::Undefined;
    bool is_write = false;
};

[[nodiscard]] UsageSyncInfo usage_to_sync(RGResourceUsage usage) noexcept;

[[nodiscard]] core::Result<void> compile_render_graph(rhi::IDevice& device,
                                                      core::LinearArena& arena, TransientPool& pool,
                                                      RGCompiledData& data, RGStats& stats);

} // namespace astral::render::detail
