#pragma once

#include "astral/rhi/types.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace astral::rhi {

// Backend-neutral GPU command recording interface with automatic barrier coalescing (ADR-006).
class ICommandList {
public:
    virtual ~ICommandList() = default;

    virtual void begin_debug_label(std::string_view label,
                                   math::Vec4 color = {0.2f, 0.6f, 1.0f, 1.0f}) = 0;
    virtual void end_debug_label() = 0;

    virtual void barrier(std::span<const BufferBarrier> buffer_barriers,
                         std::span<const TextureBarrier> texture_barriers) = 0;

    virtual void begin_rendering(const RenderingInfo& info) = 0;
    virtual void end_rendering() = 0;

    virtual void set_viewport(const Viewport& viewport) = 0;
    virtual void set_scissor(const Scissor& scissor) = 0;

    virtual void bind_pipeline(PipelineHandle pipeline) = 0;
    virtual void push_constants(ShaderStage stages, uint32_t offset,
                                std::span<const uint8_t> data) = 0;
    virtual void bind_vertex_buffer(uint32_t slot, BufferHandle buffer, uint64_t offset = 0U) = 0;
    virtual void bind_index_buffer(BufferHandle buffer, bool is_uint32 = true,
                                   uint64_t offset = 0U) = 0;

    virtual void draw(uint32_t vertex_count, uint32_t instance_count = 1U,
                      uint32_t first_vertex = 0U, uint32_t first_instance = 0U) = 0;
    virtual void draw_indexed(uint32_t index_count, uint32_t instance_count = 1U,
                              uint32_t first_index = 0U, int32_t vertex_offset = 0,
                              uint32_t first_instance = 0U) = 0;
    virtual void dispatch(uint32_t group_x, uint32_t group_y, uint32_t group_z) = 0;

    virtual void copy_buffer(BufferHandle src, uint64_t src_offset, BufferHandle dst,
                             uint64_t dst_offset, uint64_t bytes) = 0;
    virtual void copy_buffer_to_texture(BufferHandle src, TextureHandle dst,
                                        const BufferTextureCopy& region) = 0;
    virtual void copy_texture_to_buffer(TextureHandle src, BufferHandle dst,
                                        const BufferTextureCopy& region) = 0;
    virtual void blit_texture(TextureHandle src, TextureHandle dst,
                              Filter filter = Filter::Linear) = 0;

    virtual void reset_query_pool(QueryPoolHandle pool, uint32_t first, uint32_t count) = 0;
    virtual void write_timestamp(QueryPoolHandle pool, uint32_t index, BarrierSync stage) = 0;
};

} // namespace astral::rhi
