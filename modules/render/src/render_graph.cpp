#include "astral/render/render_graph.hpp"

#include "astral/render/image_io.hpp"

#include "render_graph_internal.hpp"
#include "transient_pool.hpp"

#include <cstring>

namespace astral::render {

rhi::TextureHandle RGPassResources::texture(RGTextureHandle handle) const noexcept {
    if (!handle.valid() || handle.id >= graph_.data_->textures.size()) {
        return {};
    }
    return graph_.data_->textures[handle.id].physical;
}

rhi::BufferHandle RGPassResources::buffer(RGBufferHandle handle) const noexcept {
    if (!handle.valid() || handle.id >= graph_.data_->buffers.size()) {
        return {};
    }
    return graph_.data_->buffers[handle.id].physical;
}

const rhi::TextureDesc* RGPassResources::texture_desc(RGTextureHandle handle) const noexcept {
    if (!handle.valid() || handle.id >= graph_.data_->textures.size()) {
        return nullptr;
    }
    return &graph_.data_->textures[handle.id].desc;
}

const rhi::BufferDesc* RGPassResources::buffer_desc(RGBufferHandle handle) const noexcept {
    if (!handle.valid() || handle.id >= graph_.data_->buffers.size()) {
        return nullptr;
    }
    return &graph_.data_->buffers[handle.id].desc;
}

RGTextureHandle RGPassBuilder::create_texture(const rhi::TextureDesc& desc) {
    detail::VirtualTexture vt{};
    vt.desc = desc;
    vt.version_writer_pass.push_back(pass_index_);
    const uint32_t id = static_cast<uint32_t>(graph_.data_->textures.size());
    graph_.data_->textures.push_back(std::move(vt));
    return RGTextureHandle{id, 0U};
}

RGBufferHandle RGPassBuilder::create_buffer(const rhi::BufferDesc& desc) {
    detail::VirtualBuffer vb{};
    vb.desc = desc;
    vb.version_writer_pass.push_back(pass_index_);
    const uint32_t id = static_cast<uint32_t>(graph_.data_->buffers.size());
    graph_.data_->buffers.push_back(std::move(vb));
    return RGBufferHandle{id, 0U};
}

void RGPassBuilder::read(RGTextureHandle tex, RGResourceUsage usage) {
    if (!tex.valid() || tex.id >= graph_.data_->textures.size()) {
        return;
    }
    graph_.data_->passes[pass_index_].tex_accesses.push_back(
        detail::TexAccess{tex.id, tex.version, usage, false});
}

RGTextureHandle RGPassBuilder::write(RGTextureHandle tex, RGResourceUsage usage) {
    if (!tex.valid() || tex.id >= graph_.data_->textures.size()) {
        return {};
    }
    auto& vt = graph_.data_->textures[tex.id];
    const uint32_t next_ver = ++vt.current_version;
    vt.version_writer_pass.resize(next_ver + 1U, kInvalidRGResource);
    vt.version_writer_pass[next_ver] = pass_index_;
    graph_.data_->passes[pass_index_].tex_accesses.push_back(
        detail::TexAccess{tex.id, next_ver, usage, true});
    return RGTextureHandle{tex.id, next_ver};
}

void RGPassBuilder::read(RGBufferHandle buf, RGResourceUsage usage) {
    if (!buf.valid() || buf.id >= graph_.data_->buffers.size()) {
        return;
    }
    graph_.data_->passes[pass_index_].buf_accesses.push_back(
        detail::BufAccess{buf.id, buf.version, usage, false});
}

RGBufferHandle RGPassBuilder::write(RGBufferHandle buf, RGResourceUsage usage) {
    if (!buf.valid() || buf.id >= graph_.data_->buffers.size()) {
        return {};
    }
    auto& vb = graph_.data_->buffers[buf.id];
    const uint32_t next_ver = ++vb.current_version;
    vb.version_writer_pass.resize(next_ver + 1U, kInvalidRGResource);
    vb.version_writer_pass[next_ver] = pass_index_;
    graph_.data_->passes[pass_index_].buf_accesses.push_back(
        detail::BufAccess{buf.id, next_ver, usage, true});
    return RGBufferHandle{buf.id, next_ver};
}

void RGPassBuilder::mark_side_effect() noexcept {
    graph_.data_->passes[pass_index_].side_effect = true;
}

RenderGraph::RenderGraph(rhi::IDevice& device, core::IAllocator& allocator)
    : device_(device), arena_(allocator, core::LinearArena::kDefaultBlockBytes),
      pool_(std::make_unique<detail::TransientPool>(device)),
      data_(std::make_unique<detail::RGCompiledData>()) {}

RenderGraph::~RenderGraph() {
    release_transient_pool();
}

void RenderGraph::release_transient_pool() noexcept {
    if (data_) {
        for (const auto b : data_->frame_readback_buffers) {
            device_.destroy_buffer(b);
        }
        data_->frame_readback_buffers.clear();
        if (data_->query_pool.is_valid()) {
            device_.destroy_query_pool(data_->query_pool);
            data_->query_pool = {};
            data_->query_pool_capacity = 0U;
        }
    }
    if (pool_) {
        pool_->release_all();
    }
}

void RenderGraph::reset() {
    arena_.reset();
    for (const auto b : data_->frame_readback_buffers) {
        device_.destroy_buffer(b);
    }
    data_->frame_readback_buffers.clear();
    data_->textures.clear();
    data_->buffers.clear();
    data_->passes.clear();
    data_->captures.clear();
    data_->epilogue_barriers = {};
    data_->queries_used = 0U;
    data_->executed_captures = 0U;
    compiled_ = false;
}

RGTextureHandle RenderGraph::import_texture(rhi::TextureHandle handle, const rhi::TextureDesc& desc,
                                            rhi::BarrierLayout initial_layout,
                                            rhi::BarrierLayout final_layout) {
    detail::VirtualTexture vt{};
    vt.desc = desc;
    vt.physical = handle;
    vt.imported = true;
    vt.initial_layout = initial_layout;
    vt.final_layout = final_layout;
    vt.version_writer_pass.push_back(kInvalidRGResource);
    const uint32_t id = static_cast<uint32_t>(data_->textures.size());
    data_->textures.push_back(std::move(vt));
    return RGTextureHandle{id, 0U};
}

RGBufferHandle RenderGraph::import_buffer(rhi::BufferHandle handle, const rhi::BufferDesc& desc) {
    detail::VirtualBuffer vb{};
    vb.desc = desc;
    vb.physical = handle;
    vb.imported = true;
    vb.version_writer_pass.push_back(kInvalidRGResource);
    const uint32_t id = static_cast<uint32_t>(data_->buffers.size());
    data_->buffers.push_back(std::move(vb));
    return RGBufferHandle{id, 0U};
}

uint32_t RenderGraph::add_pass(std::string_view name, rhi::QueueType queue, SetupFn setup,
                               ExecuteFn execute) {
    const uint32_t idx = static_cast<uint32_t>(data_->passes.size());
    detail::PassNode node{};
    node.name = std::string(name);
    node.queue = queue;
    node.execute = std::move(execute);
    data_->passes.push_back(std::move(node));
    if (setup) {
        RGPassBuilder builder(*this, idx);
        setup(builder);
    }
    return idx;
}

void RenderGraph::request_capture(std::string_view pass_name, RGTextureHandle texture,
                                  std::string output_png_path) {
    detail::CaptureRequest cap{};
    cap.pass_name = std::string(pass_name);
    cap.texture = texture;
    cap.output_png_path = std::move(output_png_path);
    data_->captures.push_back(std::move(cap));
}

core::Result<void> RenderGraph::compile() {
    auto r = detail::compile_render_graph(device_, arena_, *pool_, *data_, stats_);
    if (!r) {
        return r.error();
    }
    compiled_ = true;
    return core::Result<void>::success();
}

namespace {

[[nodiscard]] float half_to_float(uint16_t h) noexcept {
    const uint32_t sign = (static_cast<uint32_t>(h) & 0x8000U) << 16U;
    uint32_t exp = (h >> 10U) & 0x1FU;
    uint32_t mant = h & 0x3FFU;
    uint32_t bits = 0U;
    if (exp == 0U) {
        if (mant != 0U) {
            exp = 113U;
            while ((mant & 0x400U) == 0U) {
                mant <<= 1U;
                --exp;
            }
            mant &= 0x3FFU;
            bits = sign | (exp << 23U) | (mant << 13U);
        } else {
            bits = sign;
        }
    } else if (exp == 31U) {
        bits = sign | 0x7F800000U | (mant << 13U);
    } else {
        bits = sign | ((exp + 112U) << 23U) | (mant << 13U);
    }
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

[[nodiscard]] uint8_t float_to_u8_clamped(float v) noexcept {
    const float c = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    return static_cast<uint8_t>(c * 255.0f + 0.5f);
}

void unpack_capture_pixels(rhi::Format fmt, const uint8_t* ptr, size_t pixel_count,
                           std::vector<uint8_t>& dst) {
    if (fmt == rhi::Format::BGRA8Unorm || fmt == rhi::Format::BGRA8Srgb) {
        for (size_t i = 0U; i < pixel_count; ++i) {
            dst[i * 4U + 0U] = ptr[i * 4U + 2U];
            dst[i * 4U + 1U] = ptr[i * 4U + 1U];
            dst[i * 4U + 2U] = ptr[i * 4U + 0U];
            dst[i * 4U + 3U] = ptr[i * 4U + 3U];
        }
    } else if (fmt == rhi::Format::RGBA16Sfloat) {
        for (size_t i = 0U; i < pixel_count; ++i) {
            uint16_t h[4]{};
            std::memcpy(h, ptr + i * 8U, sizeof(h));
            dst[i * 4U + 0U] = float_to_u8_clamped(half_to_float(h[0]));
            dst[i * 4U + 1U] = float_to_u8_clamped(half_to_float(h[1]));
            dst[i * 4U + 2U] = float_to_u8_clamped(half_to_float(h[2]));
            dst[i * 4U + 3U] = 255U;
        }
    } else if (fmt == rhi::Format::D32Sfloat || fmt == rhi::Format::R32Sfloat) {
        for (size_t i = 0U; i < pixel_count; ++i) {
            float f = 0.0f;
            std::memcpy(&f, ptr + i * 4U, sizeof(f));
            const uint8_t g = float_to_u8_clamped(f);
            dst[i * 4U + 0U] = g;
            dst[i * 4U + 1U] = g;
            dst[i * 4U + 2U] = g;
            dst[i * 4U + 3U] = 255U;
        }
    } else {
        std::memcpy(dst.data(), ptr, dst.size());
    }
}

[[nodiscard]] core::Result<void> emit_pass_captures(rhi::IDevice& device, rhi::ICommandList& cmd,
                                                    detail::RGCompiledData& data, uint32_t pi) {
    for (auto& cap : data.captures) {
        if (cap.pass_index != pi || cap.texture.id >= data.textures.size()) {
            continue;
        }
        const auto& vt = data.textures[cap.texture.id];
        if (!vt.physical.is_valid()) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Capture texture handle has no physical allocation");
        }
        const uint32_t bpp = std::max(rhi::format_bytes_per_pixel(vt.desc.format), 4U);
        rhi::BufferDesc rb_desc{};
        rb_desc.size = static_cast<uint64_t>(vt.desc.width) * vt.desc.height * bpp;
        rb_desc.usage = rhi::BufferUsage::TransferDst;
        rb_desc.memory = rhi::MemoryUsage::GpuToCpu;
        rb_desc.debug_name = "RGCaptureReadback";
        auto rb = device.create_buffer(rb_desc);
        if (!rb) {
            return rb.error();
        }
        cap.readback_buffer = rb.value();
        cap.width = vt.desc.width;
        cap.height = vt.desc.height;
        cap.format = vt.desc.format;
        data.frame_readback_buffers.push_back(rb.value());

        const rhi::TextureBarrier to_src{
            .texture = vt.physical,
            .src_sync = cap.pre_sync,
            .src_access = cap.pre_access,
            .dst_sync = rhi::BarrierSync::Transfer,
            .dst_access = rhi::BarrierAccess::TransferRead,
            .old_layout = cap.pre_layout,
            .new_layout = rhi::BarrierLayout::TransferSrc,
        };
        cmd.barrier({}, std::span(&to_src, 1U));
        rhi::BufferTextureCopy region{};
        region.width = vt.desc.width;
        region.height = vt.desc.height;
        cmd.copy_texture_to_buffer(vt.physical, rb.value(), region);
        const rhi::BufferBarrier to_host{
            .buffer = rb.value(),
            .src_sync = rhi::BarrierSync::Transfer,
            .src_access = rhi::BarrierAccess::TransferWrite,
            .dst_sync = rhi::BarrierSync::Host,
            .dst_access = rhi::BarrierAccess::HostRead,
        };
        cmd.barrier(std::span(&to_host, 1U), {});
    }
    return core::Result<void>::success();
}

} // namespace

core::Result<void> RenderGraph::execute(rhi::ICommandList& cmd, bool enable_timestamps) {
    if (!compiled_) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "RenderGraph::execute called before compile()");
    }
    const uint32_t needed_queries = stats_.executed_passes * 2U;
    const bool use_ts = enable_timestamps && needed_queries > 0U;
    if (use_ts && needed_queries > data_->query_pool_capacity) {
        if (data_->query_pool.is_valid()) {
            device_.destroy_query_pool(data_->query_pool);
            data_->query_pool = {};
            data_->query_pool_capacity = 0U;
        }
        auto qp = device_.create_query_pool(needed_queries);
        if (!qp) {
            return qp.error();
        }
        data_->query_pool = qp.value();
        data_->query_pool_capacity = needed_queries;
    }
    data_->queries_used = 0U;
    if (use_ts && data_->query_pool.is_valid()) {
        cmd.reset_query_pool(data_->query_pool, 0U, needed_queries);
    }

    RGPassResources resources(*this);
    for (uint32_t pi = 0U; pi < data_->passes.size(); ++pi) {
        auto& p = data_->passes[pi];
        if (!p.alive) {
            continue;
        }
        if (p.pre_barriers.tex_count > 0U || p.pre_barriers.buf_count > 0U) {
            cmd.barrier(std::span<const rhi::BufferBarrier>(p.pre_barriers.buf_barriers,
                                                            p.pre_barriers.buf_count),
                        std::span<const rhi::TextureBarrier>(p.pre_barriers.tex_barriers,
                                                             p.pre_barriers.tex_count));
        }
        cmd.begin_debug_label(p.name);
        if (use_ts && data_->query_pool.is_valid()) {
            p.timestamp_begin = data_->queries_used++;
            cmd.write_timestamp(data_->query_pool, p.timestamp_begin,
                                rhi::BarrierSync::AllCommands);
        }
        if (p.execute) {
            p.execute(cmd, resources);
        }
        if (use_ts && data_->query_pool.is_valid()) {
            p.timestamp_end = data_->queries_used++;
            cmd.write_timestamp(data_->query_pool, p.timestamp_end, rhi::BarrierSync::AllCommands);
        }
        cmd.end_debug_label();
        if (auto cr = emit_pass_captures(device_, cmd, *data_, pi); !cr) {
            return cr.error();
        }
    }

    if (data_->epilogue_barriers.tex_count > 0U || data_->epilogue_barriers.buf_count > 0U) {
        cmd.barrier(std::span<const rhi::BufferBarrier>(data_->epilogue_barriers.buf_barriers,
                                                        data_->epilogue_barriers.buf_count),
                    std::span<const rhi::TextureBarrier>(data_->epilogue_barriers.tex_barriers,
                                                         data_->epilogue_barriers.tex_count));
    }
    pool_->evict_unused();
    return core::Result<void>::success();
}

core::Result<void> RenderGraph::finalize_frame(bool resolve_timestamps) {
    if (resolve_timestamps && data_->queries_used > 0U && data_->query_pool.is_valid()) {
        std::vector<uint64_t> ts(data_->queries_used, 0U);
        if (auto r = device_.resolve_query_pool_ns(data_->query_pool, 0U, data_->queries_used, ts);
            r.ok()) {
            for (size_t i = 0U; i < data_->passes.size(); ++i) {
                const auto& p = data_->passes[i];
                if (p.alive && p.timestamp_begin < ts.size() && p.timestamp_end < ts.size()) {
                    const uint64_t diff = ts[p.timestamp_end] >= ts[p.timestamp_begin]
                                              ? (ts[p.timestamp_end] - ts[p.timestamp_begin])
                                              : 0U;
                    stats_.pass_timings[i].gpu_ms = static_cast<double>(diff) / 1e6;
                }
            }
        }
    }

    for (const auto& cap : data_->captures) {
        if (!cap.readback_buffer.is_valid() || cap.output_png_path.empty()) {
            continue;
        }
        const auto* ptr =
            static_cast<const uint8_t*>(device_.buffer_mapped_ptr(cap.readback_buffer));
        if (!ptr) {
            return core::Error::make(core::ErrorCode::DeviceError,
                                     "Capture readback buffer is not host-mapped");
        }
        ImageRGBA8 img{};
        img.width = cap.width;
        img.height = cap.height;
        const size_t pixel_count = static_cast<size_t>(cap.width) * cap.height;
        img.pixels.resize(pixel_count * 4U);
        unpack_capture_pixels(cap.format, ptr, pixel_count, img.pixels);
        if (auto w = write_png(cap.output_png_path, img); !w) {
            return w.error();
        }
        ++data_->executed_captures;
    }
    return core::Result<void>::success();
}

size_t RenderGraph::executed_capture_count() const noexcept {
    return data_ ? data_->executed_captures : 0U;
}

std::vector<std::string> RenderGraph::pass_names() const {
    std::vector<std::string> names;
    names.reserve(data_->passes.size());
    for (const auto& p : data_->passes) {
        names.push_back(p.name);
    }
    return names;
}

} // namespace astral::render
