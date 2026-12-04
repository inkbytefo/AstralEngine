#include "editor_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>

namespace astral::editor::detail {

namespace {

struct ImGuiPush {
    float scale[2]{0.0f, 0.0f};
    float translate[2]{0.0f, 0.0f};
    uint32_t tex_idx = rhi::kInvalidBindlessIndex;
    uint32_t samp_idx = rhi::kInvalidBindlessIndex;
    uint32_t is_srgb_target = 0U;
    uint32_t pad = 0U;
};
static_assert(sizeof(ImGuiPush) == 32U);

struct ImGuiCmdRecord {
    rhi::Scissor scissor{};
    uint32_t tex_idx = rhi::kInvalidBindlessIndex;
    uint32_t elem_count = 0U;
    uint32_t idx_offset = 0U;
    int32_t vtx_offset = 0;
};

struct ImGuiDrawBatch {
    rhi::PipelineHandle pipeline{};
    rhi::BufferHandle vertex_buffer{};
    rhi::BufferHandle index_buffer{};
    float scale[2]{0.0f, 0.0f};
    float translate[2]{0.0f, 0.0f};
    uint32_t sampler_idx = rhi::kInvalidBindlessIndex;
    uint32_t is_srgb_target = 0U;
    uint32_t target_width = 0U;
    uint32_t target_height = 0U;
    std::vector<ImGuiCmdRecord> commands;
};

[[nodiscard]] bool is_srgb_target_format(rhi::Format fmt) noexcept {
    return fmt == rhi::Format::RGBA8Srgb || fmt == rhi::Format::BGRA8Srgb;
}

[[nodiscard]] core::Result<void> compile_imgui_shaders(shader::ShaderCompiler& compiler,
                                                       std::string_view shader_dir,
                                                       std::vector<uint32_t>& out_vs,
                                                       std::vector<uint32_t>& out_fs) {
    const std::filesystem::path dir = shader_dir.empty()
                                          ? std::filesystem::path(ASTRAL_EDITOR_SHADER_DIR)
                                          : std::filesystem::path(shader_dir);
    const std::string src_path = (dir / "imgui.slang").string();

    shader::ShaderCompileRequest vs_req{};
    vs_req.source_path = src_path;
    vs_req.entry_point = "vs_imgui";
    vs_req.stage = shader::ShaderStage::Vertex;
    vs_req.include_dirs.push_back(dir.string());
    vs_req.validate_spirv = true;
    auto vs = compiler.compile(vs_req);
    if (!vs) {
        return vs.error();
    }

    shader::ShaderCompileRequest fs_req = vs_req;
    fs_req.entry_point = "fs_imgui";
    fs_req.stage = shader::ShaderStage::Fragment;
    auto fs = compiler.compile(fs_req);
    if (!fs) {
        return fs.error();
    }
    out_vs = std::move(vs.value().spirv);
    out_fs = std::move(fs.value().spirv);
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<rhi::TextureHandle> upload_font_atlas(rhi::IDevice& device) {
    ImGuiIO& io = ImGui::GetIO();
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    if (!pixels || width <= 0 || height <= 0) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "ImGui font atlas generation returned empty bitmap");
    }

    rhi::TextureDesc td{};
    td.width = static_cast<uint32_t>(width);
    td.height = static_cast<uint32_t>(height);
    td.format = rhi::Format::RGBA8Unorm;
    td.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    td.debug_name = "ImGuiFontAtlas";
    auto tex = device.create_texture(td);
    if (!tex) {
        return tex.error();
    }

    const size_t byte_count = static_cast<size_t>(width) * static_cast<size_t>(height) * 4U;
    rhi::BufferTextureCopy region{};
    region.width = td.width;
    region.height = td.height;
    auto tok =
        device.upload_texture_async(tex.value(), std::span<const uint8_t>(pixels, byte_count),
                                    region, rhi::BarrierLayout::ShaderReadOnly);
    if (!tok) {
        device.destroy_texture(tex.value());
        return tok.error();
    }
    device.wait_token(tok.value());

    io.Fonts->SetTexID(encode_bindless_texture(device.texture_bindless_index(tex.value())));
    return tex.value();
}

void build_draw_commands(const ImDrawData& draw_data, uint32_t target_w, uint32_t target_h,
                         uint32_t default_font_idx, ImGuiDrawBatch& batch,
                         uint64_t& out_draw_calls) {
    const ImVec2 clip_off = draw_data.DisplayPos;
    const ImVec2 clip_scale = draw_data.FramebufferScale;
    uint32_t global_vtx_offset = 0U;
    uint32_t global_idx_offset = 0U;

    for (int n = 0; n < draw_data.CmdListsCount; ++n) {
        const ImDrawList* list = draw_data.CmdLists[n];
        for (int ci = 0; ci < list->CmdBuffer.Size; ++ci) {
            const ImDrawCmd& pcmd = list->CmdBuffer[ci];
            if (pcmd.UserCallback != nullptr || pcmd.ElemCount == 0U) {
                continue;
            }
            const float x0 = std::clamp((pcmd.ClipRect.x - clip_off.x) * clip_scale.x, 0.0f,
                                        static_cast<float>(target_w));
            const float y0 = std::clamp((pcmd.ClipRect.y - clip_off.y) * clip_scale.y, 0.0f,
                                        static_cast<float>(target_h));
            const float x1 = std::clamp((pcmd.ClipRect.z - clip_off.x) * clip_scale.x, 0.0f,
                                        static_cast<float>(target_w));
            const float y1 = std::clamp((pcmd.ClipRect.w - clip_off.y) * clip_scale.y, 0.0f,
                                        static_cast<float>(target_h));
            if (x1 <= x0 || y1 <= y0) {
                continue;
            }
            const auto sx = static_cast<int32_t>(std::floor(x0));
            const auto sy = static_cast<int32_t>(std::floor(y0));
            const auto sw = static_cast<uint32_t>(std::ceil(x1)) - static_cast<uint32_t>(sx);
            const auto sh = static_cast<uint32_t>(std::ceil(y1)) - static_cast<uint32_t>(sy);
            if (sw == 0U || sh == 0U) {
                continue;
            }

            uint32_t tex_idx = decode_bindless_texture(pcmd.GetTexID());
            if (tex_idx == rhi::kInvalidBindlessIndex) {
                tex_idx = default_font_idx;
            }
            batch.commands.push_back(ImGuiCmdRecord{
                rhi::Scissor{sx, sy, sw, sh},
                tex_idx,
                pcmd.ElemCount,
                global_idx_offset + pcmd.IdxOffset,
                static_cast<int32_t>(global_vtx_offset + pcmd.VtxOffset),
            });
            ++out_draw_calls;
        }
        global_idx_offset += static_cast<uint32_t>(list->IdxBuffer.Size);
        global_vtx_offset += static_cast<uint32_t>(list->VtxBuffer.Size);
    }
}

void execute_imgui_batch(rhi::ICommandList& cmd, rhi::TextureHandle color_tex,
                         const ImGuiDrawBatch& batch) {
    rhi::RenderingInfo ri{};
    ri.width = batch.target_width;
    ri.height = batch.target_height;
    ri.color_attachments = {{color_tex, rhi::LoadOp::Clear, rhi::StoreOp::Store,
                             math::Vec4{0.09f, 0.10f, 0.12f, 1.0f}}};
    cmd.begin_rendering(ri);
    if (!batch.commands.empty() && batch.pipeline.is_valid() && batch.vertex_buffer.is_valid() &&
        batch.index_buffer.is_valid()) {
        cmd.set_viewport({0.0f, 0.0f, static_cast<float>(batch.target_width),
                          static_cast<float>(batch.target_height), 0.0f, 1.0f});
        cmd.bind_pipeline(batch.pipeline);
        cmd.bind_vertex_buffer(0U, batch.vertex_buffer, 0U);
        constexpr bool kIdxUint32 = (sizeof(ImDrawIdx) == 4U);
        cmd.bind_index_buffer(batch.index_buffer, kIdxUint32, 0U);
        for (const auto& rec : batch.commands) {
            cmd.set_scissor(rec.scissor);
            const ImGuiPush pc{{batch.scale[0], batch.scale[1]},
                               {batch.translate[0], batch.translate[1]},
                               rec.tex_idx,
                               batch.sampler_idx,
                               batch.is_srgb_target,
                               0U};
            cmd.push_constants(
                rhi::ShaderStage::AllGraphics, 0U,
                std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&pc), sizeof(pc)));
            cmd.draw_indexed(rec.elem_count, 1U, rec.idx_offset, rec.vtx_offset, 0U);
        }
    }
    cmd.end_rendering();
}

void upload_draw_lists(const ImDrawData& draw_data, ImDrawVert* vtx_dst,
                       ImDrawIdx* idx_dst) noexcept {
    for (int n = 0; n < draw_data.CmdListsCount; ++n) {
        const ImDrawList* list = draw_data.CmdLists[n];
        std::memcpy(vtx_dst, list->VtxBuffer.Data,
                    static_cast<size_t>(list->VtxBuffer.Size) * sizeof(ImDrawVert));
        std::memcpy(idx_dst, list->IdxBuffer.Data,
                    static_cast<size_t>(list->IdxBuffer.Size) * sizeof(ImDrawIdx));
        vtx_dst += list->VtxBuffer.Size;
        idx_dst += list->IdxBuffer.Size;
    }
}

} // namespace

core::Result<void> ImGuiRhiRenderer::init(rhi::IDevice& device, shader::ShaderCompiler& compiler,
                                          std::string_view shader_dir) {
    shutdown();
    device_ = &device;
    if (auto sr = compile_imgui_shaders(compiler, shader_dir, vs_spirv_, fs_spirv_); !sr) {
        shutdown();
        return sr.error();
    }

    rhi::SamplerDesc sdesc{};
    sdesc.min_filter = rhi::Filter::Linear;
    sdesc.mag_filter = rhi::Filter::Linear;
    sdesc.mip_filter = rhi::Filter::Linear;
    sdesc.address_u = rhi::AddressMode::ClampToEdge;
    sdesc.address_v = rhi::AddressMode::ClampToEdge;
    sdesc.address_w = rhi::AddressMode::ClampToEdge;
    sdesc.debug_name = "ImGuiLinearClamp";
    auto samp = device_->create_sampler(sdesc);
    if (!samp) {
        shutdown();
        return samp.error();
    }
    font_sampler_ = samp.value();

    auto ft = upload_font_atlas(*device_);
    if (!ft) {
        shutdown();
        return ft.error();
    }
    font_texture_ = ft.value();

    ImGuiIO& io = ImGui::GetIO();
    io.BackendRendererName = "astral_rhi";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    initialized_ = true;
    return core::Result<void>::success();
}

void ImGuiRhiRenderer::shutdown() noexcept {
    if (device_) {
        for (auto& [fmt_key, pipe] : pipelines_) {
            (void)fmt_key;
            if (pipe.is_valid()) {
                device_->destroy_pipeline(pipe);
            }
        }
        pipelines_.clear();
        for (auto& fb : frame_bufs_) {
            if (fb.vertex_buffer.is_valid()) {
                device_->destroy_buffer(fb.vertex_buffer);
            }
            if (fb.index_buffer.is_valid()) {
                device_->destroy_buffer(fb.index_buffer);
            }
            fb = {};
        }
        if (font_texture_.is_valid()) {
            device_->destroy_texture(font_texture_);
            font_texture_ = {};
        }
        if (font_sampler_.is_valid()) {
            device_->destroy_sampler(font_sampler_);
            font_sampler_ = {};
        }
    }
    vs_spirv_.clear();
    fs_spirv_.clear();
    device_ = nullptr;
    frame_cursor_ = 0U;
    initialized_ = false;
}

core::Result<rhi::PipelineHandle> ImGuiRhiRenderer::get_or_create_pipeline(rhi::Format fmt) {
    const auto key = static_cast<uint8_t>(fmt);
    if (auto it = pipelines_.find(key); it != pipelines_.end()) {
        return it->second;
    }
    rhi::GraphicsPipelineDesc desc{};
    desc.vertex_spirv = vs_spirv_;
    desc.fragment_spirv = fs_spirv_;
    desc.vertex_entry = "vs_imgui";
    desc.fragment_entry = "fs_imgui";
    desc.vertex_bindings = {
        rhi::VertexBinding{0U, static_cast<uint32_t>(sizeof(ImDrawVert)), false}};
    desc.vertex_attributes = {
        rhi::VertexAttribute{0U, 0U, rhi::Format::RG32Sfloat,
                             static_cast<uint32_t>(offsetof(ImDrawVert, pos))},
        rhi::VertexAttribute{1U, 0U, rhi::Format::RG32Sfloat,
                             static_cast<uint32_t>(offsetof(ImDrawVert, uv))},
        rhi::VertexAttribute{2U, 0U, rhi::Format::RGBA8Unorm,
                             static_cast<uint32_t>(offsetof(ImDrawVert, col))},
    };
    desc.color_formats = {fmt};
    desc.cull_mode = rhi::CullMode::None;
    desc.blend_mode = rhi::BlendMode::AlphaBlend;
    desc.depth_test = false;
    desc.depth_write = false;
    desc.push_constant_size = static_cast<uint32_t>(sizeof(ImGuiPush));
    desc.debug_name = "ImGuiPipeline";
    auto p = device_->create_graphics_pipeline(desc);
    if (!p) {
        return p.error();
    }
    pipelines_.emplace(key, p.value());
    return p.value();
}

core::Result<void> ImGuiRhiRenderer::ensure_frame_buffers(uint32_t slot, uint64_t vtx_bytes,
                                                          uint64_t idx_bytes) {
    FrameBuffers& fb = frame_bufs_[slot];
    if (vtx_bytes > fb.vertex_capacity) {
        if (fb.vertex_buffer.is_valid()) {
            device_->destroy_buffer(fb.vertex_buffer);
            fb.vertex_buffer = {};
        }
        const uint64_t alloc_bytes = std::max<uint64_t>(vtx_bytes * 2U, 64U * 1024U);
        rhi::BufferDesc bd{alloc_bytes, rhi::BufferUsage::Vertex, rhi::MemoryUsage::CpuToGpu, true,
                           "ImGuiVertexBuf"};
        auto b = device_->create_buffer(bd);
        if (!b) {
            return b.error();
        }
        fb.vertex_buffer = b.value();
        fb.vertex_capacity = alloc_bytes;
    }
    if (idx_bytes > fb.index_capacity) {
        if (fb.index_buffer.is_valid()) {
            device_->destroy_buffer(fb.index_buffer);
            fb.index_buffer = {};
        }
        const uint64_t alloc_bytes = std::max<uint64_t>(idx_bytes * 2U, 32U * 1024U);
        rhi::BufferDesc bd{alloc_bytes, rhi::BufferUsage::Index, rhi::MemoryUsage::CpuToGpu, true,
                           "ImGuiIndexBuf"};
        auto b = device_->create_buffer(bd);
        if (!b) {
            return b.error();
        }
        fb.index_buffer = b.value();
        fb.index_capacity = alloc_bytes;
    }
    return core::Result<void>::success();
}

core::Result<render::RGTextureHandle> ImGuiRhiRenderer::record_pass(
    render::RenderGraph& graph, const ImDrawData* draw_data, rhi::TextureHandle color_target,
    uint32_t target_width, uint32_t target_height, rhi::Format target_format,
    rhi::BarrierLayout target_initial_layout, rhi::BarrierLayout target_final_layout,
    rhi::TextureHandle sampled_viewport) {
    if (!initialized_ || !device_ || !color_target.is_valid() || target_width == 0U ||
        target_height == 0U) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "ImGuiRhiRenderer::record_pass invalid target or uninitialized");
    }

    auto pipe = get_or_create_pipeline(target_format);
    if (!pipe) {
        return pipe.error();
    }

    auto batch = std::make_shared<ImGuiDrawBatch>();
    batch->pipeline = pipe.value();
    batch->sampler_idx = device_->sampler_bindless_index(font_sampler_);
    batch->is_srgb_target = is_srgb_target_format(target_format) ? 1U : 0U;
    batch->target_width = target_width;
    batch->target_height = target_height;

    last_vertices_ = 0U;
    last_draw_calls_ = 0U;

    if (draw_data && draw_data->TotalVtxCount > 0 && draw_data->TotalIdxCount > 0 &&
        draw_data->DisplaySize.x > 0.0f && draw_data->DisplaySize.y > 0.0f) {
        const uint64_t vtx_bytes =
            static_cast<uint64_t>(draw_data->TotalVtxCount) * sizeof(ImDrawVert);
        const uint64_t idx_bytes =
            static_cast<uint64_t>(draw_data->TotalIdxCount) * sizeof(ImDrawIdx);
        const uint32_t slot = frame_cursor_++ % rhi::kFramesInFlight;
        if (auto br = ensure_frame_buffers(slot, vtx_bytes, idx_bytes); !br) {
            return br.error();
        }
        const FrameBuffers& fb = frame_bufs_[slot];
        auto* vtx_dst = static_cast<ImDrawVert*>(device_->buffer_mapped_ptr(fb.vertex_buffer));
        auto* idx_dst = static_cast<ImDrawIdx*>(device_->buffer_mapped_ptr(fb.index_buffer));
        if (!vtx_dst || !idx_dst) {
            return core::Error::make(core::ErrorCode::DeviceError,
                                     "ImGui dynamic buffers are not persistently mapped");
        }
        upload_draw_lists(*draw_data, vtx_dst, idx_dst);
        batch->vertex_buffer = fb.vertex_buffer;
        batch->index_buffer = fb.index_buffer;
        batch->scale[0] = 2.0f / draw_data->DisplaySize.x;
        batch->scale[1] = 2.0f / draw_data->DisplaySize.y;
        batch->translate[0] = -1.0f - draw_data->DisplayPos.x * batch->scale[0];
        batch->translate[1] = -1.0f - draw_data->DisplayPos.y * batch->scale[1];
        last_vertices_ = static_cast<uint64_t>(draw_data->TotalVtxCount);
        build_draw_commands(*draw_data, target_width, target_height,
                            device_->texture_bindless_index(font_texture_), *batch,
                            last_draw_calls_);
    }

    rhi::TextureUsage out_usage = rhi::TextureUsage::ColorAttachment;
    if (const auto td = device_->texture_desc(color_target)) {
        out_usage = td->usage;
    }
    const rhi::TextureDesc out_desc{
        target_width, target_height,   1U, 1U, 1U, target_format, rhi::TextureDimension::Tex2D,
        out_usage,    "EditorUiTarget"};
    render::RGTextureHandle out_rg =
        graph.import_texture(color_target, out_desc, target_initial_layout, target_final_layout);

    render::RGTextureHandle vp_rg{};
    if (sampled_viewport.is_valid()) {
        if (const auto vtd = device_->texture_desc(sampled_viewport)) {
            vp_rg = graph.import_texture(sampled_viewport, *vtd, rhi::BarrierLayout::Undefined,
                                         rhi::BarrierLayout::ShaderReadOnly);
        }
    }

    auto out_ref = std::make_shared<render::RGTextureHandle>(out_rg);
    graph.add_pass(
        "ImGuiPass", rhi::QueueType::Graphics,
        [out_ref, vp_rg](render::RGPassBuilder& b) {
            if (vp_rg.valid()) {
                b.read(vp_rg, render::RGResourceUsage::ShaderRead);
            }
            *out_ref = b.write(*out_ref, render::RGResourceUsage::ColorAttachment);
            b.mark_side_effect();
        },
        [out_ref, batch](rhi::ICommandList& cmd, const render::RGPassResources& res) {
            execute_imgui_batch(cmd, res.texture(*out_ref), *batch);
        });

    return *out_ref;
}

} // namespace astral::editor::detail
