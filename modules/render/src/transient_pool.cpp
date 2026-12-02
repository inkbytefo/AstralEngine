#include "transient_pool.hpp"

#include <algorithm>

namespace astral::render::detail {

namespace {

[[nodiscard]] bool same_texture_desc(const rhi::TextureDesc& a,
                                     const rhi::TextureDesc& b) noexcept {
    return a.width == b.width && a.height == b.height && a.depth == b.depth &&
           a.mip_levels == b.mip_levels && a.array_layers == b.array_layers &&
           a.format == b.format && a.dimension == b.dimension && a.usage == b.usage;
}

[[nodiscard]] bool same_buffer_desc(const rhi::BufferDesc& a, const rhi::BufferDesc& b) noexcept {
    return a.size == b.size && a.usage == b.usage && a.memory == b.memory &&
           a.persistent_map == b.persistent_map;
}

} // namespace

bool TransientPool::ranges_disjoint(const std::vector<std::pair<uint32_t, uint32_t>>& rs,
                                    uint32_t first, uint32_t last) noexcept {
    for (const auto& [r_first, r_last] : rs) {
        if (!(last < r_first || first > r_last)) {
            return false;
        }
    }
    return true;
}

void TransientPool::begin_frame() noexcept {
    ++frame_index_;
    for (auto& t : textures_) {
        t.active_ranges.clear();
    }
    for (auto& b : buffers_) {
        b.active_ranges.clear();
    }
}

void TransientPool::evict_unused(uint64_t max_idle_frames) noexcept {
    const uint64_t min_idle = std::max<uint64_t>(max_idle_frames, rhi::kFramesInFlight);
    auto tex_it = std::remove_if(textures_.begin(), textures_.end(), [&](const TextureEntry& e) {
        if (frame_index_ > e.last_used_frame && (frame_index_ - e.last_used_frame) > min_idle) {
            device_.destroy_texture(e.handle);
            return true;
        }
        return false;
    });
    textures_.erase(tex_it, textures_.end());

    auto buf_it = std::remove_if(buffers_.begin(), buffers_.end(), [&](const BufferEntry& e) {
        if (frame_index_ > e.last_used_frame && (frame_index_ - e.last_used_frame) > min_idle) {
            device_.destroy_buffer(e.handle);
            return true;
        }
        return false;
    });
    buffers_.erase(buf_it, buffers_.end());
}

void TransientPool::release_all() noexcept {
    for (const auto& t : textures_) {
        device_.destroy_texture(t.handle);
    }
    textures_.clear();
    for (const auto& b : buffers_) {
        device_.destroy_buffer(b.handle);
    }
    buffers_.clear();
}

core::Result<rhi::TextureHandle> TransientPool::acquire_texture(const rhi::TextureDesc& desc,
                                                                uint32_t first_pass,
                                                                uint32_t last_pass,
                                                                bool& out_reused) {
    for (auto& e : textures_) {
        // Allow same-frame disjoint-lifetime reuse, or cross-frame reuse only after kFramesInFlight
        // has elapsed (so begin_frame() has waited on the prior frame's timeline, B1).
        const bool frame_safe = (e.last_used_frame == frame_index_) ||
                                (frame_index_ >= e.last_used_frame + rhi::kFramesInFlight);
        if (frame_safe && same_texture_desc(e.desc, desc) &&
            ranges_disjoint(e.active_ranges, first_pass, last_pass)) {
            e.active_ranges.emplace_back(first_pass, last_pass);
            e.last_used_frame = frame_index_;
            out_reused = true;
            return e.handle;
        }
    }
    auto created = device_.create_texture(desc);
    if (!created) {
        return created.error();
    }
    out_reused = false;
    TextureEntry entry{};
    entry.desc = desc;
    entry.handle = created.value();
    entry.active_ranges.emplace_back(first_pass, last_pass);
    entry.last_used_frame = frame_index_;
    textures_.push_back(std::move(entry));
    return created.value();
}

core::Result<rhi::BufferHandle> TransientPool::acquire_buffer(const rhi::BufferDesc& desc,
                                                              uint32_t first_pass,
                                                              uint32_t last_pass,
                                                              bool& out_reused) {
    for (auto& e : buffers_) {
        const bool frame_safe = (e.last_used_frame == frame_index_) ||
                                (frame_index_ >= e.last_used_frame + rhi::kFramesInFlight);
        if (frame_safe && same_buffer_desc(e.desc, desc) &&
            ranges_disjoint(e.active_ranges, first_pass, last_pass)) {
            e.active_ranges.emplace_back(first_pass, last_pass);
            e.last_used_frame = frame_index_;
            out_reused = true;
            return e.handle;
        }
    }
    auto created = device_.create_buffer(desc);
    if (!created) {
        return created.error();
    }
    out_reused = false;
    BufferEntry entry{};
    entry.desc = desc;
    entry.handle = created.value();
    entry.active_ranges.emplace_back(first_pass, last_pass);
    entry.last_used_frame = frame_index_;
    buffers_.push_back(std::move(entry));
    return created.value();
}

} // namespace astral::render::detail
