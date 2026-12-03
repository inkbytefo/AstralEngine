#include "render_graph_internal.hpp"
#include "transient_pool.hpp"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace astral::render::detail {

namespace {

struct PhysicalTexState {
    rhi::BarrierLayout layout = rhi::BarrierLayout::Undefined;
    rhi::BarrierSync sync = rhi::BarrierSync::None;
    rhi::BarrierAccess access = rhi::BarrierAccess::None;
    bool dirty_write = false;
};

struct PhysicalBufState {
    rhi::BarrierSync sync = rhi::BarrierSync::None;
    rhi::BarrierAccess access = rhi::BarrierAccess::None;
    bool dirty_write = false;
};

[[nodiscard]] bool is_capturable_format(rhi::Format fmt) noexcept {
    return fmt == rhi::Format::RGBA8Unorm || fmt == rhi::Format::RGBA8Srgb ||
           fmt == rhi::Format::BGRA8Unorm || fmt == rhi::Format::BGRA8Srgb ||
           fmt == rhi::Format::RGBA16Sfloat || fmt == rhi::Format::R32Sfloat ||
           fmt == rhi::Format::D32Sfloat;
}

[[nodiscard]] core::Result<void> validate_and_mark_captures(RGCompiledData& data,
                                                            std::vector<uint32_t>& stack) {
    auto push_pass = [&](uint32_t idx) {
        if (idx < data.passes.size() && !data.passes[idx].alive) {
            data.passes[idx].alive = true;
            stack.push_back(idx);
        }
    };
    for (auto& cap : data.captures) {
        cap.pass_index = kInvalidRGResource;
        for (uint32_t i = 0U; i < data.passes.size(); ++i) {
            if (data.passes[i].name == cap.pass_name) {
                cap.pass_index = i;
                break;
            }
        }
        if (cap.pass_index == kInvalidRGResource) {
            return core::Error::make(core::ErrorCode::NotFound,
                                     "Capture pass not found in RenderGraph: " + cap.pass_name);
        }
        if (!cap.texture.valid() || cap.texture.id >= data.textures.size()) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Invalid capture texture handle");
        }
        auto& vt = data.textures[cap.texture.id];
        if (!is_capturable_format(vt.desc.format)) {
            return core::Error::make(core::ErrorCode::Unsupported,
                                     "Capture requires RGBA8/BGRA8/RGBA16F/R32F/D32F format");
        }
        if (vt.imported && !rhi::has_flag(vt.desc.usage, rhi::TextureUsage::TransferSrc)) {
            return core::Error::make(
                core::ErrorCode::Unsupported,
                "Imported capture texture must have TextureUsage::TransferSrc");
        }
        vt.captured = true;
        if (!vt.imported) {
            vt.desc.usage = vt.desc.usage | rhi::TextureUsage::TransferSrc;
        }
        push_pass(cap.pass_index);
        if (cap.texture.version < vt.version_writer_pass.size()) {
            push_pass(vt.version_writer_pass[cap.texture.version]);
        }
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> mark_live_passes(RGCompiledData& data) {
    std::vector<uint32_t> stack;
    auto push_pass = [&](uint32_t idx) {
        if (idx < data.passes.size() && !data.passes[idx].alive) {
            data.passes[idx].alive = true;
            stack.push_back(idx);
        }
    };

    for (uint32_t i = 0U; i < data.passes.size(); ++i) {
        const auto& p = data.passes[i];
        bool is_root = p.side_effect;
        for (const auto& ta : p.tex_accesses) {
            if (ta.is_write && ta.id < data.textures.size() &&
                (data.textures[ta.id].imported || ta.usage == RGResourceUsage::Present)) {
                is_root = true;
            }
        }
        for (const auto& ba : p.buf_accesses) {
            if (ba.is_write && ba.id < data.buffers.size() && data.buffers[ba.id].imported) {
                is_root = true;
            }
        }
        if (is_root) {
            push_pass(i);
        }
    }

    if (auto cr = validate_and_mark_captures(data, stack); !cr) {
        return cr.error();
    }

    while (!stack.empty()) {
        const uint32_t idx = stack.back();
        stack.pop_back();
        const auto& p = data.passes[idx];
        for (const auto& ta : p.tex_accesses) {
            if (ta.id >= data.textures.size()) {
                continue;
            }
            const auto& vt = data.textures[ta.id];
            const uint32_t dep_ver =
                ta.is_write ? (ta.version > 0U ? ta.version - 1U : 0U) : ta.version;
            if (dep_ver < vt.version_writer_pass.size()) {
                push_pass(vt.version_writer_pass[dep_ver]);
            }
        }
        for (const auto& ba : p.buf_accesses) {
            if (ba.id >= data.buffers.size()) {
                continue;
            }
            const auto& vb = data.buffers[ba.id];
            const uint32_t dep_ver =
                ba.is_write ? (ba.version > 0U ? ba.version - 1U : 0U) : ba.version;
            if (dep_ver < vb.version_writer_pass.size()) {
                push_pass(vb.version_writer_pass[dep_ver]);
            }
        }
    }
    return core::Result<void>::success();
}

// Validates SSA version ordering and rejects conflicting intra-pass layouts (B3).
[[nodiscard]] core::Result<void> validate_ssa_and_intra_pass(const RGCompiledData& data) {
    std::vector<uint32_t> live_tex_ver(data.textures.size(), 0U);
    std::vector<uint32_t> live_buf_ver(data.buffers.size(), 0U);
    for (const auto& p : data.passes) {
        if (!p.alive) {
            continue;
        }
        std::unordered_map<uint32_t, rhi::BarrierLayout> pass_tex_layouts;
        for (const auto& ta : p.tex_accesses) {
            if (ta.id >= data.textures.size()) {
                continue;
            }
            const rhi::BarrierLayout layout = usage_to_sync(ta.usage).layout;
            if (auto it = pass_tex_layouts.find(ta.id);
                it != pass_tex_layouts.end() && it->second != layout) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "Conflicting intra-pass texture layouts in pass: " +
                                             p.name);
            }
            pass_tex_layouts[ta.id] = layout;
            if (!ta.is_write && ta.version < live_tex_ver[ta.id]) {
                return core::Error::make(
                    core::ErrorCode::InvalidArgument,
                    "RenderGraph SSA hazard: superseded texture version read in pass: " + p.name);
            }
            if (ta.is_write) {
                live_tex_ver[ta.id] = std::max(live_tex_ver[ta.id], ta.version);
            }
        }
        for (const auto& ba : p.buf_accesses) {
            if (ba.id >= data.buffers.size()) {
                continue;
            }
            if (!ba.is_write && ba.version < live_buf_ver[ba.id]) {
                return core::Error::make(
                    core::ErrorCode::InvalidArgument,
                    "RenderGraph SSA hazard: superseded buffer version read in pass: " + p.name);
            }
            if (ba.is_write) {
                live_buf_ver[ba.id] = std::max(live_buf_ver[ba.id], ba.version);
            }
        }
    }
    return core::Result<void>::success();
}

void compute_lifetimes(RGCompiledData& data) {
    for (uint32_t i = 0U; i < data.passes.size(); ++i) {
        if (!data.passes[i].alive) {
            continue;
        }
        for (const auto& ta : data.passes[i].tex_accesses) {
            if (ta.id < data.textures.size()) {
                auto& vt = data.textures[ta.id];
                vt.first_pass = std::min(vt.first_pass, i);
                vt.last_pass = std::max(vt.last_pass, i);
            }
        }
        for (const auto& ba : data.passes[i].buf_accesses) {
            if (ba.id < data.buffers.size()) {
                auto& vb = data.buffers[ba.id];
                vb.first_pass = std::min(vb.first_pass, i);
                vb.last_pass = std::max(vb.last_pass, i);
            }
        }
    }
    for (const auto& cap : data.captures) {
        if (cap.pass_index != kInvalidRGResource && cap.texture.id < data.textures.size()) {
            auto& vt = data.textures[cap.texture.id];
            vt.first_pass = std::min(vt.first_pass, cap.pass_index);
            vt.last_pass = std::max(vt.last_pass, cap.pass_index);
        }
    }
}

[[nodiscard]] core::Result<void> allocate_transients(TransientPool& pool, RGCompiledData& data,
                                                     RGStats& stats) {
    pool.begin_frame();
    for (auto& vt : data.textures) {
        if (vt.imported || vt.first_pass == kInvalidRGResource) {
            continue;
        }
        bool reused = false;
        auto res = pool.acquire_texture(vt.desc, vt.first_pass, vt.last_pass, reused);
        if (!res) {
            return res.error();
        }
        vt.physical = res.value();
        if (reused) {
            ++stats.transient_textures_reused;
        } else {
            ++stats.transient_textures_allocated;
        }
    }
    for (auto& vb : data.buffers) {
        if (vb.imported || vb.first_pass == kInvalidRGResource) {
            continue;
        }
        bool reused = false;
        auto res = pool.acquire_buffer(vb.desc, vb.first_pass, vb.last_pass, reused);
        if (!res) {
            return res.error();
        }
        vb.physical = res.value();
        if (reused) {
            ++stats.transient_buffers_reused;
        } else {
            ++stats.transient_buffers_allocated;
        }
    }
    return core::Result<void>::success();
}

void copy_barriers_to_arena(core::LinearArena& arena, const std::vector<rhi::TextureBarrier>& tbars,
                            const std::vector<rhi::BufferBarrier>& bbars, PassBarrierBatch& out) {
    out = {};
    if (!tbars.empty()) {
        void* mem = arena.allocate(sizeof(rhi::TextureBarrier) * tbars.size(),
                                   alignof(rhi::TextureBarrier));
        std::memcpy(mem, tbars.data(), sizeof(rhi::TextureBarrier) * tbars.size());
        out.tex_barriers = static_cast<rhi::TextureBarrier*>(mem);
        out.tex_count = static_cast<uint32_t>(tbars.size());
    }
    if (!bbars.empty()) {
        void* mem =
            arena.allocate(sizeof(rhi::BufferBarrier) * bbars.size(), alignof(rhi::BufferBarrier));
        std::memcpy(mem, bbars.data(), sizeof(rhi::BufferBarrier) * bbars.size());
        out.buf_barriers = static_cast<rhi::BufferBarrier*>(mem);
        out.buf_count = static_cast<uint32_t>(bbars.size());
    }
}

void emit_epilogue_barriers(core::LinearArena& arena,
                            const std::unordered_map<uint64_t, PhysicalTexState>& tex_states,
                            RGCompiledData& data, RGStats& stats) {
    std::vector<rhi::TextureBarrier> tbars;
    for (const auto& vt : data.textures) {
        if (!vt.imported || !vt.physical.is_valid() ||
            vt.final_layout == rhi::BarrierLayout::Undefined) {
            continue;
        }
        const auto it = tex_states.find(vt.physical.pack());
        if (it != tex_states.end() && it->second.layout != vt.final_layout) {
            const RGResourceUsage dst_usage =
                vt.final_layout == rhi::BarrierLayout::PresentSrc
                    ? RGResourceUsage::Present
                    : (vt.final_layout == rhi::BarrierLayout::TransferSrc
                           ? RGResourceUsage::TransferSrc
                           : RGResourceUsage::ShaderRead);
            const UsageSyncInfo dst = usage_to_sync(dst_usage);
            tbars.push_back(rhi::TextureBarrier{
                .texture = vt.physical,
                .src_sync = it->second.sync,
                .src_access = it->second.access,
                .dst_sync = dst.sync,
                .dst_access = dst.access,
                .old_layout = it->second.layout,
                .new_layout = vt.final_layout,
            });
            ++stats.barrier_count;
        }
    }
    copy_barriers_to_arena(arena, tbars, {}, data.epilogue_barriers);
}

void synthesize_barriers(core::LinearArena& arena, RGCompiledData& data, RGStats& stats) {
    std::unordered_map<uint64_t, PhysicalTexState> tex_states;
    std::unordered_map<uint64_t, PhysicalBufState> buf_states;
    std::vector<bool> vt_initialized(data.textures.size(), false);

    for (size_t i = 0U; i < data.textures.size(); ++i) {
        const auto& vt = data.textures[i];
        if (vt.imported && vt.physical.is_valid()) {
            vt_initialized[i] = true;
            tex_states[vt.physical.pack()] = PhysicalTexState{
                vt.initial_layout, rhi::BarrierSync::AllCommands, rhi::BarrierAccess::None, false};
        }
    }

    std::vector<rhi::TextureBarrier> tbars;
    std::vector<rhi::BufferBarrier> bbars;
    for (uint32_t pi = 0U; pi < data.passes.size(); ++pi) {
        auto& p = data.passes[pi];
        if (!p.alive) {
            continue;
        }
        tbars.clear();
        bbars.clear();
        for (const auto& ta : p.tex_accesses) {
            if (ta.id >= data.textures.size() || !data.textures[ta.id].physical.is_valid()) {
                continue;
            }
            const auto& vt = data.textures[ta.id];
            auto& st = tex_states[vt.physical.pack()];
            const bool first_init = !vt_initialized[ta.id];
            vt_initialized[ta.id] = true;
            const rhi::BarrierLayout old_layout =
                first_init ? rhi::BarrierLayout::Undefined : st.layout;
            const UsageSyncInfo dst = usage_to_sync(ta.usage);
            if ((old_layout != dst.layout) || st.dirty_write || dst.is_write) {
                tbars.push_back(rhi::TextureBarrier{
                    .texture = vt.physical,
                    .src_sync = st.sync,
                    .src_access = st.access,
                    .dst_sync = dst.sync,
                    .dst_access = dst.access,
                    .old_layout = old_layout,
                    .new_layout = dst.layout,
                });
                ++stats.barrier_count;
            }
            st = PhysicalTexState{dst.layout, dst.sync, dst.access, dst.is_write};
        }
        for (const auto& ba : p.buf_accesses) {
            if (ba.id >= data.buffers.size() || !data.buffers[ba.id].physical.is_valid()) {
                continue;
            }
            const auto& vb = data.buffers[ba.id];
            auto& st = buf_states[vb.physical.pack()];
            const UsageSyncInfo dst = usage_to_sync(ba.usage);
            if (st.dirty_write || dst.is_write) {
                bbars.push_back(rhi::BufferBarrier{
                    .buffer = vb.physical,
                    .src_sync = st.sync,
                    .src_access = st.access,
                    .dst_sync = dst.sync,
                    .dst_access = dst.access,
                });
                ++stats.barrier_count;
            }
            st = PhysicalBufState{dst.sync, dst.access, dst.is_write};
        }
        copy_barriers_to_arena(arena, tbars, bbars, p.pre_barriers);

        for (auto& cap : data.captures) {
            if (cap.pass_index == pi && cap.texture.id < data.textures.size() &&
                data.textures[cap.texture.id].physical.is_valid()) {
                auto& st = tex_states[data.textures[cap.texture.id].physical.pack()];
                cap.pre_layout = st.layout;
                cap.pre_sync = st.sync;
                cap.pre_access = st.access;
                st = PhysicalTexState{rhi::BarrierLayout::TransferSrc, rhi::BarrierSync::Transfer,
                                      rhi::BarrierAccess::TransferRead, false};
            }
        }
    }
    emit_epilogue_barriers(arena, tex_states, data, stats);
}

} // namespace

UsageSyncInfo usage_to_sync(RGResourceUsage usage) noexcept {
    switch (usage) {
    case RGResourceUsage::ColorAttachment:
        return {rhi::BarrierSync::ColorAttachmentOutput,
                rhi::BarrierAccess::ColorAttachmentRead | rhi::BarrierAccess::ColorAttachmentWrite,
                rhi::BarrierLayout::ColorAttachment, true};
    case RGResourceUsage::DepthStencilWrite:
        return {rhi::BarrierSync::EarlyFragmentTests | rhi::BarrierSync::LateFragmentTests,
                rhi::BarrierAccess::DepthStencilRead | rhi::BarrierAccess::DepthStencilWrite,
                rhi::BarrierLayout::DepthStencilAttachment, true};
    case RGResourceUsage::DepthStencilRead:
        return {rhi::BarrierSync::EarlyFragmentTests | rhi::BarrierSync::LateFragmentTests,
                rhi::BarrierAccess::DepthStencilRead, rhi::BarrierLayout::DepthStencilReadOnly,
                false};
    case RGResourceUsage::ShaderRead:
        return {rhi::BarrierSync::VertexShader | rhi::BarrierSync::FragmentShader |
                    rhi::BarrierSync::ComputeShader,
                rhi::BarrierAccess::ShaderRead, rhi::BarrierLayout::ShaderReadOnly, false};
    case RGResourceUsage::StorageRead:
        return {rhi::BarrierSync::ComputeShader | rhi::BarrierSync::FragmentShader,
                rhi::BarrierAccess::ShaderRead, rhi::BarrierLayout::General, false};
    case RGResourceUsage::StorageWrite:
        return {rhi::BarrierSync::ComputeShader | rhi::BarrierSync::FragmentShader,
                rhi::BarrierAccess::ShaderRead | rhi::BarrierAccess::ShaderWrite,
                rhi::BarrierLayout::General, true};
    case RGResourceUsage::TransferSrc:
        return {rhi::BarrierSync::Transfer, rhi::BarrierAccess::TransferRead,
                rhi::BarrierLayout::TransferSrc, false};
    case RGResourceUsage::TransferDst:
        return {rhi::BarrierSync::Transfer, rhi::BarrierAccess::TransferWrite,
                rhi::BarrierLayout::TransferDst, true};
    case RGResourceUsage::Present:
        return {rhi::BarrierSync::AllCommands, rhi::BarrierAccess::None,
                rhi::BarrierLayout::PresentSrc, false};
    case RGResourceUsage::Undefined:
        break;
    }
    return {};
}

core::Result<void> compile_render_graph(rhi::IDevice&, core::LinearArena& arena,
                                        TransientPool& pool, RGCompiledData& data, RGStats& stats) {
    stats = {};
    stats.total_passes = static_cast<uint32_t>(data.passes.size());
    if (auto r = mark_live_passes(data); !r) {
        return r.error();
    }
    if (auto r = validate_ssa_and_intra_pass(data); !r) {
        return r.error();
    }
    compute_lifetimes(data);
    if (auto r = allocate_transients(pool, data, stats); !r) {
        return r.error();
    }
    synthesize_barriers(arena, data, stats);

    for (const auto& p : data.passes) {
        if (p.alive) {
            ++stats.executed_passes;
        } else {
            ++stats.culled_passes;
        }
        stats.pass_timings.push_back(RGPassTiming{p.name, 0.0, !p.alive});
    }
    stats.arena_used_bytes = arena.used_bytes();
    return core::Result<void>::success();
}

} // namespace astral::render::detail
