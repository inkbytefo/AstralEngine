#include "pbr_renderer_state.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace astral::render::detail {

namespace {

[[nodiscard]] bool is_srgb_format(rhi::Format fmt) noexcept {
    return fmt == rhi::Format::RGBA8Srgb || fmt == rhi::Format::BGRA8Srgb;
}

template <typename T>
void upload_frame_data(rhi::IDevice& dev, rhi::BufferHandle buf, const T& val) noexcept {
    if (void* ptr = dev.buffer_mapped_ptr(buf)) {
        std::memcpy(ptr, &val, sizeof(T));
    }
}

template <typename T>
void push_struct(rhi::ICommandList& cmd, rhi::ShaderStage stages, const T& val) {
    cmd.push_constants(stages, 0U,
                       std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&val), sizeof(T)));
}

void register_shadow_pass(PbrRendererState& st, RenderGraph& graph,
                          const std::shared_ptr<PreparedFrameScene>& prepared,
                          const PbrFrameBuffers& fb, uint32_t atlas_sz,
                          const std::shared_ptr<PassHandles>& ph) {
    const uint32_t shadow_buf_idx = st.device.buffer_bindless_index(fb.shadow_buf);
    const uint32_t inst_buf_idx = st.device.buffer_bindless_index(fb.instance_buf);
    graph.add_pass(
        "ShadowPass", rhi::QueueType::Graphics,
        [ph, atlas_sz](RGPassBuilder& b) {
            rhi::TextureDesc td{atlas_sz,
                                atlas_sz,
                                1U,
                                1U,
                                1U,
                                rhi::Format::D32Sfloat,
                                rhi::TextureDimension::Tex2D,
                                rhi::TextureUsage::DepthStencilAttachment |
                                    rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferSrc,
                                "RGShadowAtlas"};
            ph->shadow = b.write(b.create_texture(td), RGResourceUsage::DepthStencilWrite);
        },
        [&st, prepared, ph, atlas_sz, shadow_buf_idx, inst_buf_idx](rhi::ICommandList& cmd,
                                                                    const RGPassResources& res) {
            const rhi::TextureHandle atlas = res.texture(ph->shadow);
            prepared->frame_data.ibl_spec_4_aux[1] = st.device.texture_bindless_index(atlas);
            rhi::RenderingInfo ri{
                atlas_sz, atlas_sz, {}, {atlas, rhi::LoadOp::Clear, rhi::StoreOp::Store, 0.0f, 0U}};
            cmd.begin_rendering(ri);
            cmd.bind_pipeline(st.pipes.shadow_opaque);
            for (uint32_t ti = 0U; ti < prepared->shadow_plan.tiles.size(); ++ti) {
                cmd.set_viewport(prepared->shadow_plan.viewports[ti]);
                cmd.set_scissor(prepared->shadow_plan.scissors[ti]);
                for (const auto& d : prepared->opaque_draws) {
                    if (!d.cast_shadows) {
                        continue;
                    }
                    push_struct(cmd, rhi::ShaderStage::All,
                                ShadowPush{shadow_buf_idx, inst_buf_idx, ti, d.instance_index});
                    cmd.bind_vertex_buffer(0U, d.vertex_buffer);
                    cmd.bind_index_buffer(d.index_buffer, true);
                    cmd.draw_indexed(d.index_count);
                }
            }
            cmd.end_rendering();
        });
}

void register_skybox_pass(PbrRendererState& st, RenderGraph& graph, uint32_t frame_buf_idx,
                          uint32_t w, uint32_t h, const std::shared_ptr<PassHandles>& ph) {
    graph.add_pass(
        "SkyboxPass", rhi::QueueType::Graphics,
        [ph](RGPassBuilder& b) {
            b.read(ph->depth, RGResourceUsage::DepthStencilRead);
            ph->hdr = b.write(ph->hdr, RGResourceUsage::ColorAttachment);
        },
        [&st, ph, w, h, frame_buf_idx](rhi::ICommandList& cmd, const RGPassResources& res) {
            rhi::RenderingInfo ri{};
            ri.width = w;
            ri.height = h;
            ri.color_attachments = {{res.texture(ph->hdr), rhi::LoadOp::Load, rhi::StoreOp::Store}};
            ri.depth_attachment = {
                res.texture(ph->depth), rhi::LoadOp::Load, rhi::StoreOp::Store, 0.0f, 0U, true};
            cmd.begin_rendering(ri);
            cmd.set_viewport(
                {0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f});
            cmd.set_scissor({0, 0, w, h});
            cmd.bind_pipeline(st.pipes.skybox);
            push_struct(cmd, rhi::ShaderStage::All, SkyPush{frame_buf_idx});
            cmd.draw(3U);
            cmd.end_rendering();
        });
}

void register_transparent_pass(PbrRendererState& st, RenderGraph& graph,
                               const std::shared_ptr<PreparedFrameScene>& prepared,
                               uint32_t frame_buf_idx, uint32_t w, uint32_t h,
                               const std::shared_ptr<PassHandles>& ph) {
    graph.add_pass(
        "TransparentForwardPass", rhi::QueueType::Graphics,
        [ph](RGPassBuilder& b) {
            b.read(ph->depth, RGResourceUsage::DepthStencilRead);
            if (ph->shadow.valid()) {
                b.read(ph->shadow, RGResourceUsage::ShaderRead);
            }
            if (ph->gtao.valid()) {
                b.read(ph->gtao, RGResourceUsage::ShaderRead);
            }
            ph->hdr = b.write(ph->hdr, RGResourceUsage::ColorAttachment);
        },
        [&st, prepared, ph, w, h, frame_buf_idx](rhi::ICommandList& cmd,
                                                 const RGPassResources& res) {
            rhi::RenderingInfo ri{};
            ri.width = w;
            ri.height = h;
            ri.color_attachments = {{res.texture(ph->hdr), rhi::LoadOp::Load, rhi::StoreOp::Store}};
            ri.depth_attachment = {
                res.texture(ph->depth), rhi::LoadOp::Load, rhi::StoreOp::Store, 0.0f, 0U, true};
            cmd.begin_rendering(ri);
            cmd.set_viewport(
                {0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f});
            cmd.set_scissor({0, 0, w, h});
            cmd.bind_pipeline(st.pipes.pbr_transparent);
            for (const auto& d : prepared->transparent_draws) {
                push_struct(cmd, rhi::ShaderStage::All, PbrPush{frame_buf_idx, d.instance_index});
                cmd.bind_vertex_buffer(0U, d.vertex_buffer);
                cmd.bind_index_buffer(d.index_buffer, true);
                cmd.draw_indexed(d.index_count);
            }
            cmd.end_rendering();
        });
}

RGTextureHandle add_bloom_step(PbrRendererState& st, RenderGraph& graph, std::string_view name,
                               RGTextureHandle src, RGTextureHandle add_base, uint32_t dw,
                               uint32_t dh, bool upsample, bool first_down, float threshold) {
    const uint32_t clamp_samp = st.device.sampler_bindless_index(st.samplers.linear_clamp);
    auto dst = std::make_shared<RGTextureHandle>();
    graph.add_pass(
        name, rhi::QueueType::Graphics,
        [dst, src, add_base, dw, dh, upsample, nm = std::string(name)](RGPassBuilder& b) {
            b.read(src, RGResourceUsage::ShaderRead);
            if (upsample && add_base.valid()) {
                b.read(add_base, RGResourceUsage::ShaderRead);
            }
            rhi::TextureDesc bd{dw,
                                dh,
                                1U,
                                1U,
                                1U,
                                rhi::Format::RGBA16Sfloat,
                                rhi::TextureDimension::Tex2D,
                                rhi::TextureUsage::Storage | rhi::TextureUsage::Sampled |
                                    rhi::TextureUsage::TransferSrc,
                                nm};
            *dst = b.write(b.create_texture(bd), RGResourceUsage::StorageWrite);
        },
        [&st, src, add_base, dst, dw, dh, clamp_samp, upsample, first_down,
         threshold](rhi::ICommandList& cmd, const RGPassResources& res) {
            cmd.bind_pipeline(upsample ? st.pipes.cs_bloom_up : st.pipes.cs_bloom_down);
            BloomPush bp{st.device.texture_bindless_index(res.texture(src)),
                         st.device.texture_storage_index(res.texture(*dst)),
                         clamp_samp,
                         dw,
                         dh,
                         threshold,
                         upsample ? 0.75f : 0.0f,
                         first_down ? 1U : 0U,
                         (upsample && add_base.valid())
                             ? st.device.texture_bindless_index(res.texture(add_base))
                             : rhi::kInvalidBindlessIndex};
            push_struct(cmd, rhi::ShaderStage::Compute, bp);
            cmd.dispatch((dw + 7U) / 8U, (dh + 7U) / 8U, 1U);
        });
    return *dst;
}

} // namespace

void register_shadow_and_prepass(PbrRendererState& st, RenderGraph& graph,
                                 const std::shared_ptr<PreparedFrameScene>& prepared,
                                 const PbrFrameBuffers& fb, const PbrRenderSettings& settings,
                                 uint32_t w, uint32_t h, const std::shared_ptr<PassHandles>& ph) {
    if (settings.enable_shadows && !prepared->shadow_plan.tiles.empty()) {
        register_shadow_pass(st, graph, prepared, fb, prepared->shadow_plan.atlas_size, ph);
    }
    const uint32_t frame_buf_idx = st.device.buffer_bindless_index(fb.frame_buf);
    graph.add_pass(
        "DepthNormalPrepass", rhi::QueueType::Graphics,
        [ph, w, h](RGPassBuilder& b) {
            rhi::TextureDesc dd{w,
                                h,
                                1U,
                                1U,
                                1U,
                                rhi::Format::D32Sfloat,
                                rhi::TextureDimension::Tex2D,
                                rhi::TextureUsage::DepthStencilAttachment |
                                    rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferSrc,
                                "RGDepthPrepass"};
            ph->depth = b.write(b.create_texture(dd), RGResourceUsage::DepthStencilWrite);
            rhi::TextureDesc nd{w,
                                h,
                                1U,
                                1U,
                                1U,
                                rhi::Format::RGBA16Sfloat,
                                rhi::TextureDimension::Tex2D,
                                rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled |
                                    rhi::TextureUsage::TransferSrc,
                                "RGViewNormals"};
            ph->normals = b.write(b.create_texture(nd), RGResourceUsage::ColorAttachment);
        },
        [&st, prepared, fb, ph, w, h, frame_buf_idx](rhi::ICommandList& cmd,
                                                     const RGPassResources& res) {
            const rhi::TextureHandle dt = res.texture(ph->depth);
            const rhi::TextureHandle nt = res.texture(ph->normals);
            prepared->frame_data.extra_indices[1] = st.device.texture_bindless_index(dt);
            prepared->frame_data.extra_indices[2] = st.device.texture_bindless_index(nt);
            upload_frame_data(st.device, fb.frame_buf, prepared->frame_data);

            rhi::RenderingInfo ri{};
            ri.width = w;
            ri.height = h;
            ri.color_attachments = {
                {nt, rhi::LoadOp::Clear, rhi::StoreOp::Store, {0.5f, 0.5f, 1.0f, 1.0f}}};
            ri.depth_attachment = {dt, rhi::LoadOp::Clear, rhi::StoreOp::Store, 0.0f, 0U};
            cmd.begin_rendering(ri);
            cmd.set_viewport(
                {0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f});
            cmd.set_scissor({0, 0, w, h});
            rhi::PipelineHandle cur{};
            for (const auto& d : prepared->opaque_draws) {
                const auto want =
                    d.double_sided ? st.pipes.prepass_double_sided : st.pipes.prepass_cull_back;
                if (want != cur) {
                    cmd.bind_pipeline(want);
                    cur = want;
                }
                push_struct(cmd, rhi::ShaderStage::All,
                            PrepassPush{frame_buf_idx, d.instance_index});
                cmd.bind_vertex_buffer(0U, d.vertex_buffer);
                cmd.bind_index_buffer(d.index_buffer, true);
                cmd.draw_indexed(d.index_count);
            }
            cmd.end_rendering();
        });
}

void register_gtao_passes(PbrRendererState& st, RenderGraph& graph,
                          const std::shared_ptr<PreparedFrameScene>& prepared,
                          const PbrFrameBuffers& fb, const PbrRenderSettings& settings, uint32_t w,
                          uint32_t h, const std::shared_ptr<PassHandles>& ph) {
    if (!settings.enable_gtao) {
        return;
    }
    const uint32_t frame_buf_idx = st.device.buffer_bindless_index(fb.frame_buf);
    auto gtao_raw = std::make_shared<RGTextureHandle>();
    graph.add_pass(
        "GTAOPass", rhi::QueueType::Graphics,
        [ph, gtao_raw, w, h](RGPassBuilder& b) {
            b.read(ph->depth, RGResourceUsage::ShaderRead);
            b.read(ph->normals, RGResourceUsage::ShaderRead);
            rhi::TextureDesc gd{w,
                                h,
                                1U,
                                1U,
                                1U,
                                rhi::Format::RGBA16Sfloat,
                                rhi::TextureDimension::Tex2D,
                                rhi::TextureUsage::Storage | rhi::TextureUsage::Sampled |
                                    rhi::TextureUsage::TransferSrc,
                                "RGGtaoRaw"};
            *gtao_raw = b.write(b.create_texture(gd), RGResourceUsage::StorageWrite);
        },
        [&st, gtao_raw, w, h, frame_buf_idx, r = settings.gtao_radius,
         in = settings.gtao_intensity](rhi::ICommandList& cmd, const RGPassResources& res) {
            cmd.bind_pipeline(st.pipes.cs_gtao);
            GtaoPush gp{frame_buf_idx,
                        rhi::kInvalidBindlessIndex,
                        st.device.texture_storage_index(res.texture(*gtao_raw)),
                        w,
                        h,
                        r,
                        in,
                        0.0f};
            push_struct(cmd, rhi::ShaderStage::Compute, gp);
            cmd.dispatch((w + 7U) / 8U, (h + 7U) / 8U, 1U);
        });

    graph.add_pass(
        "GTAODenoisePass", rhi::QueueType::Graphics,
        [ph, gtao_raw, w, h](RGPassBuilder& b) {
            b.read(*gtao_raw, RGResourceUsage::ShaderRead);
            rhi::TextureDesc gd{w,
                                h,
                                1U,
                                1U,
                                1U,
                                rhi::Format::RGBA16Sfloat,
                                rhi::TextureDimension::Tex2D,
                                rhi::TextureUsage::Storage | rhi::TextureUsage::Sampled |
                                    rhi::TextureUsage::TransferSrc,
                                "RGGtaoDenoised"};
            ph->gtao = b.write(b.create_texture(gd), RGResourceUsage::StorageWrite);
        },
        [&st, prepared, fb, gtao_raw, ph, w, h, frame_buf_idx](rhi::ICommandList& cmd,
                                                               const RGPassResources& res) {
            const rhi::TextureHandle dst_t = res.texture(ph->gtao);
            prepared->frame_data.ibl_spec_4_aux[2] = st.device.texture_bindless_index(dst_t);
            upload_frame_data(st.device, fb.frame_buf, prepared->frame_data);
            cmd.bind_pipeline(st.pipes.cs_gtao_denoise);
            GtaoPush gp{frame_buf_idx,
                        st.device.texture_bindless_index(res.texture(*gtao_raw)),
                        st.device.texture_storage_index(dst_t),
                        w,
                        h,
                        0.0f,
                        0.0f,
                        0.0f};
            push_struct(cmd, rhi::ShaderStage::Compute, gp);
            cmd.dispatch((w + 7U) / 8U, (h + 7U) / 8U, 1U);
        });
}

void register_forward_and_sky_passes(PbrRendererState& st, RenderGraph& graph,
                                     const std::shared_ptr<PreparedFrameScene>& prepared,
                                     const PbrFrameBuffers& fb, const PbrRenderSettings& settings,
                                     uint32_t w, uint32_t h,
                                     const std::shared_ptr<PassHandles>& ph) {
    const uint32_t frame_buf_idx = st.device.buffer_bindless_index(fb.frame_buf);
    graph.add_pass(
        "OpaqueForwardPass", rhi::QueueType::Graphics,
        [ph, w, h](RGPassBuilder& b) {
            for (const auto ibl_h : ph->ibl_deps) {
                b.read(ibl_h, RGResourceUsage::ShaderRead);
            }
            b.read(ph->depth, RGResourceUsage::DepthStencilRead);
            if (ph->shadow.valid()) {
                b.read(ph->shadow, RGResourceUsage::ShaderRead);
            }
            if (ph->gtao.valid()) {
                b.read(ph->gtao, RGResourceUsage::ShaderRead);
            }
            rhi::TextureDesc hd{w,
                                h,
                                1U,
                                1U,
                                1U,
                                rhi::Format::RGBA16Sfloat,
                                rhi::TextureDimension::Tex2D,
                                rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled |
                                    rhi::TextureUsage::TransferSrc,
                                "RGHdrColor"};
            ph->hdr = b.write(b.create_texture(hd), RGResourceUsage::ColorAttachment);
            ph->hdr_opaque = ph->hdr;
        },
        [&st, prepared, fb, ph, w, h, frame_buf_idx](rhi::ICommandList& cmd,
                                                     const RGPassResources& res) {
            upload_frame_data(st.device, fb.frame_buf, prepared->frame_data);
            rhi::RenderingInfo ri{};
            ri.width = w;
            ri.height = h;
            ri.color_attachments = {{res.texture(ph->hdr_opaque),
                                     rhi::LoadOp::Clear,
                                     rhi::StoreOp::Store,
                                     {0, 0, 0, 1}}};
            ri.depth_attachment = {
                res.texture(ph->depth), rhi::LoadOp::Load, rhi::StoreOp::Store, 0.0f, 0U, true};
            cmd.begin_rendering(ri);
            cmd.set_viewport(
                {0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f});
            cmd.set_scissor({0, 0, w, h});
            rhi::PipelineHandle cur{};
            for (const auto& d : prepared->opaque_draws) {
                const auto want =
                    d.double_sided ? st.pipes.pbr_opaque_double_sided : st.pipes.pbr_opaque;
                if (want != cur) {
                    cmd.bind_pipeline(want);
                    cur = want;
                }
                push_struct(cmd, rhi::ShaderStage::All, PbrPush{frame_buf_idx, d.instance_index});
                cmd.bind_vertex_buffer(0U, d.vertex_buffer);
                cmd.bind_index_buffer(d.index_buffer, true);
                cmd.draw_indexed(d.index_count);
            }
            cmd.end_rendering();
        });

    if (settings.enable_skybox) {
        register_skybox_pass(st, graph, frame_buf_idx, w, h, ph);
    }
    if (!prepared->transparent_draws.empty()) {
        register_transparent_pass(st, graph, prepared, frame_buf_idx, w, h, ph);
    }
}

void register_post_passes(PbrRendererState& st, RenderGraph& graph,
                          const PbrRenderSettings& settings, const RenderTargetSpec& target,
                          rhi::PipelineHandle tonemap_pipe,
                          const std::shared_ptr<PassHandles>& ph) {
    const uint32_t w = target.width;
    const uint32_t h = target.height;
    const uint32_t clamp_samp = st.device.sampler_bindless_index(st.samplers.linear_clamp);

    if (settings.enable_bloom && settings.bloom_intensity > 0.0f && w >= 16U && h >= 16U) {
        const uint32_t w1 = std::max(w / 2U, 1U);
        const uint32_t h1 = std::max(h / 2U, 1U);
        const uint32_t w2 = std::max(w / 4U, 1U);
        const uint32_t h2 = std::max(h / 4U, 1U);
        const uint32_t w3 = std::max(w / 8U, 1U);
        const uint32_t h3 = std::max(h / 8U, 1U);
        const RGTextureHandle b1 = add_bloom_step(st, graph, "BloomDown0", ph->hdr, {}, w1, h1,
                                                  false, true, settings.bloom_threshold);
        const RGTextureHandle b2 =
            add_bloom_step(st, graph, "BloomDown1", b1, {}, w2, h2, false, false, 0.0f);
        const RGTextureHandle b3 =
            add_bloom_step(st, graph, "BloomDown2", b2, {}, w3, h3, false, false, 0.0f);
        const RGTextureHandle u2 =
            add_bloom_step(st, graph, "BloomUp1", b3, b2, w2, h2, true, false, 0.0f);
        ph->bloom = add_bloom_step(st, graph, "BloomPass", u2, b1, w1, h1, true, false, 0.0f);
    }

    rhi::TextureDesc od{w,
                        h,
                        1U,
                        1U,
                        1U,
                        target.format,
                        rhi::TextureDimension::Tex2D,
                        rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::TransferSrc,
                        "RGOutput"};
    ph->out =
        graph.import_texture(target.color_target, od, target.initial_layout, target.final_layout);
    const float exposure = std::exp2(settings.exposure_ev100);
    const uint32_t srgb = is_srgb_format(target.format) ? 0U : 1U;

    graph.add_pass(
        "TonemapAndGradePass", rhi::QueueType::Graphics,
        [ph](RGPassBuilder& b) {
            b.read(ph->hdr, RGResourceUsage::ShaderRead);
            if (ph->bloom.valid()) {
                b.read(ph->bloom, RGResourceUsage::ShaderRead);
            }
            ph->out = b.write(ph->out, RGResourceUsage::ColorAttachment);
            b.mark_side_effect();
        },
        [&st, tonemap_pipe, ph, w, h, clamp_samp, tm = static_cast<uint32_t>(settings.tonemap),
         exposure, bi = settings.bloom_intensity,
         srgb](rhi::ICommandList& cmd, const RGPassResources& res) {
            rhi::RenderingInfo ri{};
            ri.width = w;
            ri.height = h;
            ri.color_attachments = {
                {res.texture(ph->out), rhi::LoadOp::DontCare, rhi::StoreOp::Store}};
            cmd.begin_rendering(ri);
            cmd.set_viewport(
                {0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f});
            cmd.set_scissor({0, 0, w, h});
            cmd.bind_pipeline(tonemap_pipe);
            TonemapPush tp{st.device.texture_bindless_index(res.texture(ph->hdr)),
                           ph->bloom.valid()
                               ? st.device.texture_bindless_index(res.texture(ph->bloom))
                               : rhi::kInvalidBindlessIndex,
                           clamp_samp,
                           tm,
                           exposure,
                           bi,
                           srgb,
                           0U};
            push_struct(cmd, rhi::ShaderStage::All, tp);
            cmd.draw(3U);
            cmd.end_rendering();
        });
}

} // namespace astral::render::detail
