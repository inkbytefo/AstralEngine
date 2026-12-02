#pragma once

#include "astral/core/allocator.hpp"
#include "astral/core/result.hpp"
#include "astral/rhi/command_list.hpp"
#include "astral/rhi/device.hpp"
#include "astral/rhi/types.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace astral::render {

constexpr uint32_t kInvalidRGResource = 0xFFFFFFFFU;

// SSA-versioned virtual RenderGraph resource handles (ADR-008).
struct RGTextureHandle {
    uint32_t id = kInvalidRGResource;
    uint32_t version = 0U;

    [[nodiscard]] constexpr bool valid() const noexcept { return id != kInvalidRGResource; }
    [[nodiscard]] constexpr bool operator==(const RGTextureHandle&) const noexcept = default;
};

struct RGBufferHandle {
    uint32_t id = kInvalidRGResource;
    uint32_t version = 0U;

    [[nodiscard]] constexpr bool valid() const noexcept { return id != kInvalidRGResource; }
    [[nodiscard]] constexpr bool operator==(const RGBufferHandle&) const noexcept = default;
};

enum class RGResourceUsage : uint8_t {
    Undefined = 0,
    ColorAttachment,
    DepthStencilWrite,
    DepthStencilRead,
    ShaderRead,
    StorageRead,
    StorageWrite,
    TransferSrc,
    TransferDst,
    Present,
};

struct RGPassTiming {
    std::string name;
    double gpu_ms = 0.0;
    bool culled = false;
};

struct RGStats {
    uint32_t total_passes = 0U;
    uint32_t executed_passes = 0U;
    uint32_t culled_passes = 0U;
    uint32_t barrier_count = 0U;
    uint32_t transient_textures_allocated = 0U;
    uint32_t transient_textures_reused = 0U;
    uint32_t transient_buffers_allocated = 0U;
    uint32_t transient_buffers_reused = 0U;
    size_t arena_used_bytes = 0U;
    std::vector<RGPassTiming> pass_timings;
};

class RenderGraph;

// Read-only resolver passed into a RenderGraph pass execute callback.
class RGPassResources {
public:
    explicit RGPassResources(const RenderGraph& graph) noexcept : graph_(graph) {}

    [[nodiscard]] rhi::TextureHandle texture(RGTextureHandle handle) const noexcept;
    [[nodiscard]] rhi::BufferHandle buffer(RGBufferHandle handle) const noexcept;
    [[nodiscard]] const rhi::TextureDesc* texture_desc(RGTextureHandle handle) const noexcept;
    [[nodiscard]] const rhi::BufferDesc* buffer_desc(RGBufferHandle handle) const noexcept;

private:
    const RenderGraph& graph_;
};

// Declarative pass resource builder (ADR-008).
class RGPassBuilder {
public:
    RGPassBuilder(RenderGraph& graph, uint32_t pass_index) noexcept
        : graph_(graph), pass_index_(pass_index) {}

    [[nodiscard]] RGTextureHandle create_texture(const rhi::TextureDesc& desc);
    [[nodiscard]] RGBufferHandle create_buffer(const rhi::BufferDesc& desc);

    void read(RGTextureHandle tex, RGResourceUsage usage = RGResourceUsage::ShaderRead);
    [[nodiscard]] RGTextureHandle write(RGTextureHandle tex,
                                        RGResourceUsage usage = RGResourceUsage::ColorAttachment);

    void read(RGBufferHandle buf, RGResourceUsage usage = RGResourceUsage::ShaderRead);
    [[nodiscard]] RGBufferHandle write(RGBufferHandle buf,
                                       RGResourceUsage usage = RGResourceUsage::StorageWrite);

    void mark_side_effect() noexcept;

private:
    RenderGraph& graph_;
    uint32_t pass_index_ = 0U;
};

namespace detail {
class TransientPool;
struct RGCompiledData;
} // namespace detail

// Declarative SSA RenderGraph backed by a 512 KiB LinearArena (ADR-008).
// Rebuilt per frame with dead-pass culling, transient pooling, automatic Sync2 barriers,
// per-pass GPU timestamp profiling, and optional pass PNG readback capture.
class RenderGraph {
public:
    using SetupFn = std::function<void(RGPassBuilder&)>;
    using ExecuteFn = std::function<void(rhi::ICommandList&, const RGPassResources&)>;

    RenderGraph(rhi::IDevice& device, core::IAllocator& allocator);
    ~RenderGraph();

    RenderGraph(const RenderGraph&) = delete;
    RenderGraph& operator=(const RenderGraph&) = delete;

    // Resets frame graph state and rewinds the 512 KiB LinearArena.
    void reset();

    [[nodiscard]] RGTextureHandle
    import_texture(rhi::TextureHandle handle, const rhi::TextureDesc& desc,
                   rhi::BarrierLayout initial_layout = rhi::BarrierLayout::Undefined,
                   rhi::BarrierLayout final_layout = rhi::BarrierLayout::ShaderReadOnly);

    [[nodiscard]] RGBufferHandle import_buffer(rhi::BufferHandle handle,
                                               const rhi::BufferDesc& desc);

    uint32_t add_pass(std::string_view name, rhi::QueueType queue, SetupFn setup,
                      ExecuteFn execute);

    // Injects an automatic GPU->CPU readback copy of `texture` right after `pass_name` executes,
    // writing an RGBA8 PNG on finalize_frame() (Filament fgviewer pattern, ADR-008 / ADR-014).
    void request_capture(std::string_view pass_name, RGTextureHandle texture,
                         std::string output_png_path);

    [[nodiscard]] core::Result<void> compile();
    [[nodiscard]] core::Result<void> execute(rhi::ICommandList& cmd, bool enable_timestamps = true);

    // Call after command list submission completes on GPU to write PNG captures & read GPU timings.
    [[nodiscard]] core::Result<void> finalize_frame(bool resolve_timestamps = true);

    [[nodiscard]] const RGStats& last_stats() const noexcept { return stats_; }
    [[nodiscard]] size_t executed_capture_count() const noexcept;
    [[nodiscard]] std::vector<std::string> pass_names() const;

    // Releases all cached transient textures, buffers, query pools, and readback staging buffers.
    void release_transient_pool() noexcept;

private:
    friend class RGPassBuilder;
    friend class RGPassResources;

    rhi::IDevice& device_;
    core::LinearArena arena_;
    std::unique_ptr<detail::TransientPool> pool_;
    std::unique_ptr<detail::RGCompiledData> data_;
    RGStats stats_{};
    bool compiled_ = false;
};

} // namespace astral::render
