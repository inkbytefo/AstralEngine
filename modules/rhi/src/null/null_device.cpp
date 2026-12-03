#include "null/null_device.hpp"

#include "astral/core/handle.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

namespace astral::rhi::detail {

namespace {

struct NullBuffer {
    BufferDesc desc;
    std::vector<uint8_t> storage;
    uint32_t bindless_index = kInvalidBindlessIndex;
};

struct NullTexture {
    TextureDesc desc;
    std::vector<uint8_t> storage;
    uint32_t sampled_index = kInvalidBindlessIndex;
    uint32_t storage_index = kInvalidBindlessIndex;
};

struct NullSampler {
    SamplerDesc desc;
    uint32_t bindless_index = kInvalidBindlessIndex;
};

struct NullPipeline {
    bool is_compute = false;
    uint32_t push_constant_size = 0U;
};

struct NullQueryPool {
    uint32_t count = 0U;
    std::vector<uint64_t> timestamps;
};

struct NullSwapchain {
    uint32_t width = 1U;
    uint32_t height = 1U;
    TextureHandle image;
};

struct IndexAllocator {
    uint32_t next = 0U;
    std::vector<uint32_t> free_list;

    uint32_t allocate() {
        if (!free_list.empty()) {
            const uint32_t idx = free_list.back();
            free_list.pop_back();
            return idx;
        }
        return next++;
    }
    void release(uint32_t idx) {
        if (idx != kInvalidBindlessIndex) {
            free_list.push_back(idx);
        }
    }
};

[[nodiscard]] bool safe_mul_u64(uint64_t a, uint64_t b, uint64_t& out) noexcept {
    if (a != 0U && b > std::numeric_limits<uint64_t>::max() / a) {
        return false;
    }
    out = a * b;
    return true;
}

class NullDevice;

class NullCommandList final : public ICommandList {
public:
    explicit NullCommandList(NullDevice& device) noexcept : device_(device) {}

    void reset() noexcept {
        recording_ = true;
        in_rendering_ = false;
        bound_pipeline_ = PipelineHandle{};
        command_count_ = 0U;
    }
    [[nodiscard]] bool is_recording() const noexcept { return recording_; }
    void end() noexcept { recording_ = false; }

    void begin_debug_label(std::string_view, math::Vec4) override { ++command_count_; }
    void end_debug_label() override { ++command_count_; }

    void barrier(std::span<const BufferBarrier>, std::span<const TextureBarrier>) override {
        ++command_count_;
    }

    void begin_rendering(const RenderingInfo&) override {
        in_rendering_ = true;
        ++command_count_;
    }

    void end_rendering() override {
        in_rendering_ = false;
        ++command_count_;
    }

    void set_viewport(const Viewport&) override { ++command_count_; }
    void set_scissor(const Scissor&) override { ++command_count_; }

    void bind_pipeline(PipelineHandle pipeline) override {
        bound_pipeline_ = pipeline;
        ++command_count_;
    }

    void push_constants(ShaderStage, uint32_t, std::span<const uint8_t>) override {
        ++command_count_;
    }

    void bind_vertex_buffer(uint32_t, BufferHandle, uint64_t) override { ++command_count_; }
    void bind_index_buffer(BufferHandle, bool, uint64_t) override { ++command_count_; }

    void draw(uint32_t, uint32_t, uint32_t, uint32_t) override { ++command_count_; }
    void draw_indexed(uint32_t, uint32_t, uint32_t, int32_t, uint32_t) override {
        ++command_count_;
    }
    void dispatch(uint32_t, uint32_t, uint32_t) override { ++command_count_; }

    void copy_buffer(BufferHandle src, uint64_t src_offset, BufferHandle dst, uint64_t dst_offset,
                     uint64_t bytes) override;
    void copy_buffer_to_texture(BufferHandle src, TextureHandle dst,
                                const BufferTextureCopy& region) override;
    void copy_texture_to_buffer(TextureHandle src, BufferHandle dst,
                                const BufferTextureCopy& region) override;
    void blit_texture(TextureHandle, TextureHandle, Filter) override { ++command_count_; }

    void reset_query_pool(QueryPoolHandle pool, uint32_t first, uint32_t count) override;
    void write_timestamp(QueryPoolHandle pool, uint32_t index, BarrierSync) override;

private:
    NullDevice& device_;
    PipelineHandle bound_pipeline_{};
    bool recording_ = false;
    bool in_rendering_ = false;
    uint32_t command_count_ = 0U;
};

class NullDevice final : public IDevice {
public:
    explicit NullDevice(const DeviceDesc&) {
        caps_.device_name = "Astral Null RHI Device";
        caps_.max_bindless_sampled_images = 65536U;
        caps_.max_bindless_storage_images = 4096U;
        caps_.max_bindless_storage_buffers = 4096U;
        caps_.max_bindless_samplers = 256U;
        caps_.max_push_constant_bytes = kMaxPushConstantBytes;
        caps_.timestamp_period_ns = 1.0f;
        caps_.is_uma = true;
        caps_.supports_bda = true;
    }

    [[nodiscard]] BackendType backend() const noexcept override { return BackendType::Null; }
    [[nodiscard]] const DeviceCapabilities& capabilities() const noexcept override { return caps_; }
    [[nodiscard]] VramBudget vram_budget() const noexcept override {
        return VramBudget{allocated_bytes_, 1024ULL * 1024ULL * 1024ULL};
    }
    [[nodiscard]] uint32_t validation_error_count() const noexcept override { return 0U; }
    [[nodiscard]] uint32_t validation_warning_count() const noexcept override { return 0U; }

    core::Result<BufferHandle> create_buffer(const BufferDesc& desc) override {
        if (desc.size == 0U) {
            return core::Error::make(core::ErrorCode::InvalidArgument, "Buffer size must be > 0");
        }
        NullBuffer buf;
        buf.desc = desc;
        buf.storage.resize(static_cast<size_t>(desc.size), 0U);
        if (has_flag(desc.usage, BufferUsage::Storage)) {
            buf.bindless_index = buf_indices_.allocate();
        }
        allocated_bytes_ += desc.size;
        return buffers_.emplace(std::move(buf));
    }

    void destroy_buffer(BufferHandle handle) override {
        if (const auto* b = buffers_.get(handle)) {
            allocated_bytes_ -= std::min(allocated_bytes_, b->desc.size);
            buf_indices_.release(b->bindless_index);
        }
        (void)buffers_.destroy(handle);
    }

    uint64_t buffer_device_address(BufferHandle handle) const noexcept override {
        const auto* b = buffers_.get(handle);
        return b ? reinterpret_cast<uintptr_t>(b->storage.data()) : 0U;
    }

    void* buffer_mapped_ptr(BufferHandle handle) const noexcept override {
        const auto* b = buffers_.get(handle);
        if (!b || b->desc.memory == MemoryUsage::GpuOnly) {
            return nullptr;
        }
        return const_cast<uint8_t*>(b->storage.data());
    }

    uint32_t buffer_bindless_index(BufferHandle handle) const noexcept override {
        const auto* b = buffers_.get(handle);
        return b ? b->bindless_index : kInvalidBindlessIndex;
    }

    core::Result<TextureHandle> create_texture(const TextureDesc& desc) override {
        if (desc.width == 0U || desc.height == 0U || desc.depth == 0U ||
            desc.format == Format::Undefined || desc.usage == TextureUsage::None) {
            return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid TextureDesc");
        }
        const uint32_t layers = std::max(desc.array_layers, 1U);
        const uint32_t mips = std::max(desc.mip_levels, 1U);
        const uint64_t bpp = std::max<uint32_t>(format_bytes_per_pixel(desc.format), 4U);
        uint64_t bytes = 1U;
        if (!safe_mul_u64(desc.width, desc.height, bytes) ||
            !safe_mul_u64(bytes, desc.depth, bytes) || !safe_mul_u64(bytes, layers, bytes) ||
            !safe_mul_u64(bytes, bpp, bytes) || bytes > (256ULL * 1024ULL * 1024ULL)) {
            return core::Error::make(core::ErrorCode::OutOfRange, "Texture size exceeds Null cap");
        }
        NullTexture tex;
        tex.desc = desc;
        tex.desc.array_layers = layers;
        tex.desc.mip_levels = mips;
        tex.storage.resize(static_cast<size_t>(bytes), 0U);
        if (has_flag(desc.usage, TextureUsage::Sampled)) {
            tex.sampled_index = tex_indices_.allocate();
        }
        if (has_flag(desc.usage, TextureUsage::Storage)) {
            tex.storage_index = img_indices_.allocate();
        }
        allocated_bytes_ += bytes;
        return textures_.emplace(std::move(tex));
    }

    void destroy_texture(TextureHandle handle) override {
        if (const auto* t = textures_.get(handle)) {
            allocated_bytes_ -= std::min<uint64_t>(allocated_bytes_, t->storage.size());
            tex_indices_.release(t->sampled_index);
            img_indices_.release(t->storage_index);
        }
        (void)textures_.destroy(handle);
    }

    uint32_t texture_bindless_index(TextureHandle handle) const noexcept override {
        const auto* t = textures_.get(handle);
        return t ? t->sampled_index : kInvalidBindlessIndex;
    }

    uint32_t texture_storage_index(TextureHandle handle) const noexcept override {
        const auto* t = textures_.get(handle);
        return t ? t->storage_index : kInvalidBindlessIndex;
    }

    std::optional<TextureDesc> texture_desc(TextureHandle handle) const noexcept override {
        const auto* t = textures_.get(handle);
        return t ? std::optional<TextureDesc>(t->desc) : std::nullopt;
    }

    core::Result<SamplerHandle> create_sampler(const SamplerDesc& desc) override {
        NullSampler s{desc, samp_indices_.allocate()};
        return samplers_.emplace(std::move(s));
    }

    void destroy_sampler(SamplerHandle handle) override {
        if (const auto* s = samplers_.get(handle)) {
            samp_indices_.release(s->bindless_index);
        }
        (void)samplers_.destroy(handle);
    }

    uint32_t sampler_bindless_index(SamplerHandle handle) const noexcept override {
        const auto* s = samplers_.get(handle);
        return s ? s->bindless_index : kInvalidBindlessIndex;
    }

    core::Result<PipelineHandle>
    create_graphics_pipeline(const GraphicsPipelineDesc& desc) override {
        if (desc.vertex_spirv.empty() || desc.push_constant_size > kMaxPushConstantBytes) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Invalid GraphicsPipelineDesc");
        }
        return pipelines_.emplace(NullPipeline{false, desc.push_constant_size});
    }

    core::Result<PipelineHandle> create_compute_pipeline(const ComputePipelineDesc& desc) override {
        if (desc.compute_spirv.empty() || desc.push_constant_size > kMaxPushConstantBytes) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Invalid ComputePipelineDesc");
        }
        return pipelines_.emplace(NullPipeline{true, desc.push_constant_size});
    }

    void destroy_pipeline(PipelineHandle handle) override { (void)pipelines_.destroy(handle); }

    core::Result<QueryPoolHandle> create_query_pool(uint32_t query_count) override {
        if (query_count == 0U) {
            return core::Error::make(core::ErrorCode::InvalidArgument, "query_count must be > 0");
        }
        NullQueryPool pool;
        pool.count = query_count;
        pool.timestamps.resize(query_count, 0U);
        return query_pools_.emplace(std::move(pool));
    }

    void destroy_query_pool(QueryPoolHandle handle) override { (void)query_pools_.destroy(handle); }

    core::Result<void> resolve_query_pool_ns(QueryPoolHandle handle, uint32_t first, uint32_t count,
                                             std::span<uint64_t> out_ns) override {
        const auto* pool = query_pools_.get(handle);
        if (!pool || first > pool->count || count > pool->count - first || out_ns.size() < count) {
            return core::Error::make(core::ErrorCode::OutOfRange, "Invalid query pool resolve");
        }
        for (uint32_t i = 0U; i < count; ++i) {
            out_ns[i] = pool->timestamps[first + i];
        }
        return core::Result<void>::success();
    }

    core::Result<SwapchainHandle> create_swapchain(uint32_t width, uint32_t height, bool,
                                                   const SurfaceFactoryFn&) override {
        TextureDesc td{};
        td.width = std::max(width, 1U);
        td.height = std::max(height, 1U);
        td.format = Format::BGRA8Srgb;
        td.usage = TextureUsage::ColorAttachment | TextureUsage::TransferDst;
        auto tex = create_texture(td);
        if (!tex) {
            return tex.error();
        }
        return swapchains_.emplace(NullSwapchain{td.width, td.height, tex.value()});
    }

    core::Result<void> resize_swapchain(SwapchainHandle handle, uint32_t width,
                                        uint32_t height) override {
        auto* sc = swapchains_.get(handle);
        if (!sc) {
            return core::Error::make(core::ErrorCode::NotFound, "Invalid swapchain handle");
        }
        destroy_texture(sc->image);
        TextureDesc td{};
        td.width = std::max(width, 1U);
        td.height = std::max(height, 1U);
        td.format = Format::BGRA8Srgb;
        td.usage = TextureUsage::ColorAttachment | TextureUsage::TransferDst;
        auto tex = create_texture(td);
        if (!tex) {
            return tex.error();
        }
        sc->width = td.width;
        sc->height = td.height;
        sc->image = tex.value();
        return core::Result<void>::success();
    }

    void destroy_swapchain(SwapchainHandle handle) override {
        if (const auto* sc = swapchains_.get(handle)) {
            destroy_texture(sc->image);
        }
        (void)swapchains_.destroy(handle);
    }

    core::Result<TextureHandle> acquire_next_image(SwapchainHandle handle,
                                                   uint32_t& out_image_index) override {
        const auto* sc = swapchains_.get(handle);
        if (!sc) {
            return core::Error::make(core::ErrorCode::NotFound, "Invalid swapchain handle");
        }
        out_image_index = 0U;
        return sc->image;
    }

    core::Result<void> present(SwapchainHandle handle, uint32_t) override {
        return swapchains_.get(handle) != nullptr
                   ? core::Result<void>::success()
                   : core::Result<void>(
                         core::Error::make(core::ErrorCode::NotFound, "Invalid swapchain handle"));
    }

    core::Result<SyncToken> upload_buffer_async(BufferHandle dst, uint64_t dst_offset,
                                                std::span<const uint8_t> data) override {
        auto* b = buffers_.get(dst);
        if (!b || dst_offset > b->storage.size() || data.size() > b->storage.size() - dst_offset) {
            return core::Error::make(core::ErrorCode::OutOfRange, "Buffer upload out of bounds");
        }
        if (!data.empty()) {
            std::memcpy(b->storage.data() + dst_offset, data.data(), data.size());
        }
        return SyncToken{++last_token_};
    }

    core::Result<SyncToken> upload_texture_async(TextureHandle dst, std::span<const uint8_t> pixels,
                                                 const BufferTextureCopy&, BarrierLayout) override {
        auto* t = textures_.get(dst);
        if (!t || pixels.size() > t->storage.size()) {
            return core::Error::make(core::ErrorCode::OutOfRange, "Texture upload out of bounds");
        }
        if (!pixels.empty()) {
            std::memcpy(t->storage.data(), pixels.data(), pixels.size());
        }
        return SyncToken{++last_token_};
    }

    bool is_token_complete(SyncToken token) const noexcept override {
        return token.value <= last_token_;
    }
    void wait_token(SyncToken) override {}

    core::Result<uint32_t> begin_frame() override {
        frame_slot_ = (frame_slot_ + 1U) % kFramesInFlight;
        used_cmd_lists_ = 0U;
        return frame_slot_;
    }

    core::Result<ICommandList*> begin_command_list(QueueType) override {
        if (used_cmd_lists_ == cmd_lists_.size()) {
            cmd_lists_.push_back(std::make_unique<NullCommandList>(*this));
        }
        NullCommandList* cl = cmd_lists_[used_cmd_lists_++].get();
        cl->reset();
        return cl;
    }

    core::Result<uint64_t> submit(ICommandList& cmd, bool) override {
        auto& ncmd = static_cast<NullCommandList&>(cmd);
        if (!ncmd.is_recording()) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Command list is not recording or already submitted");
        }
        ncmd.end();
        return ++timeline_value_;
    }
    void end_frame() override {}
    void wait_idle() override {}
    core::Result<void> flush_pipeline_cache(std::string_view) override {
        return core::Result<void>::success();
    }

    NullBuffer* get_buffer(BufferHandle h) noexcept { return buffers_.get(h); }
    NullTexture* get_texture(TextureHandle h) noexcept { return textures_.get(h); }
    NullQueryPool* get_query_pool(QueryPoolHandle h) noexcept { return query_pools_.get(h); }
    uint64_t next_timestamp_ns() noexcept { return (timestamp_counter_ += 1000U); }

private:
    DeviceCapabilities caps_{};
    core::HandlePool<NullBuffer, BufferTag> buffers_;
    core::HandlePool<NullTexture, TextureTag> textures_;
    core::HandlePool<NullSampler, SamplerTag> samplers_;
    core::HandlePool<NullPipeline, PipelineTag> pipelines_;
    core::HandlePool<NullQueryPool, QueryPoolTag> query_pools_;
    core::HandlePool<NullSwapchain, SwapchainTag> swapchains_;
    std::vector<std::unique_ptr<NullCommandList>> cmd_lists_;
    uint32_t used_cmd_lists_ = 0U;
    uint64_t allocated_bytes_ = 0U;
    uint64_t last_token_ = 0U;
    uint64_t timeline_value_ = 0U;
    uint64_t timestamp_counter_ = 0U;
    uint32_t frame_slot_ = 0U;
    IndexAllocator tex_indices_;
    IndexAllocator img_indices_;
    IndexAllocator buf_indices_;
    IndexAllocator samp_indices_;
};

void NullCommandList::copy_buffer(BufferHandle src, uint64_t src_offset, BufferHandle dst,
                                  uint64_t dst_offset, uint64_t bytes) {
    auto* sb = device_.get_buffer(src);
    auto* db = device_.get_buffer(dst);
    if (sb && db && src_offset <= sb->storage.size() && bytes <= sb->storage.size() - src_offset &&
        dst_offset <= db->storage.size() && bytes <= db->storage.size() - dst_offset) {
        std::memcpy(db->storage.data() + dst_offset, sb->storage.data() + src_offset,
                    static_cast<size_t>(bytes));
    }
    ++command_count_;
}

void NullCommandList::copy_buffer_to_texture(BufferHandle src, TextureHandle dst,
                                             const BufferTextureCopy& region) {
    auto* sb = device_.get_buffer(src);
    auto* dt = device_.get_texture(dst);
    if (sb && dt && region.buffer_offset < sb->storage.size()) {
        const size_t avail = sb->storage.size() - static_cast<size_t>(region.buffer_offset);
        const size_t n = std::min(avail, dt->storage.size());
        std::memcpy(dt->storage.data(), sb->storage.data() + region.buffer_offset, n);
    }
    ++command_count_;
}

void NullCommandList::copy_texture_to_buffer(TextureHandle src, BufferHandle dst,
                                             const BufferTextureCopy& region) {
    auto* st = device_.get_texture(src);
    auto* db = device_.get_buffer(dst);
    if (st && db && region.buffer_offset < db->storage.size()) {
        const size_t avail = db->storage.size() - static_cast<size_t>(region.buffer_offset);
        const size_t n = std::min(avail, st->storage.size());
        std::memcpy(db->storage.data() + region.buffer_offset, st->storage.data(), n);
    }
    ++command_count_;
}

void NullCommandList::reset_query_pool(QueryPoolHandle pool, uint32_t first, uint32_t count) {
    if (auto* p = device_.get_query_pool(pool); p && first < p->count) {
        const uint32_t n = std::min(count, p->count - first);
        for (uint32_t i = 0U; i < n; ++i) {
            p->timestamps[first + i] = 0U;
        }
    }
    ++command_count_;
}

void NullCommandList::write_timestamp(QueryPoolHandle pool, uint32_t index, BarrierSync) {
    if (auto* p = device_.get_query_pool(pool); p && index < p->count) {
        p->timestamps[index] = device_.next_timestamp_ns();
    }
    ++command_count_;
}

} // namespace

core::Result<std::unique_ptr<IDevice>> create_null_device(const DeviceDesc& desc) {
    return std::unique_ptr<IDevice>(std::make_unique<NullDevice>(desc));
}

} // namespace astral::rhi::detail
