#include "astral/render/pbr_renderer.hpp"

#include "pbr_renderer_state.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace astral::render {

namespace {

using namespace detail;

template <typename T>
void upload_mapped(rhi::IDevice& dev, rhi::BufferHandle buf, const T* src, size_t count) noexcept {
    if (count == 0U || !buf.is_valid()) {
        return;
    }
    if (void* ptr = dev.buffer_mapped_ptr(buf)) {
        std::memcpy(ptr, src, sizeof(T) * count);
    }
}

[[nodiscard]] uint64_t make_draw_sort_key(uint32_t mat_idx, bool double_sided, float dist_sq,
                                          bool transparent) noexcept {
    const uint32_t d_quant = static_cast<uint32_t>(std::clamp(dist_sq * 64.0f, 0.0f, 16777215.0f));
    if (transparent) {
        return (static_cast<uint64_t>(16777215U - d_quant) << 32U) |
               static_cast<uint64_t>(mat_idx & 0xFFFFU);
    }
    return (static_cast<uint64_t>(double_sided ? 1U : 0U) << 56U) |
           (static_cast<uint64_t>(mat_idx & 0xFFFFU) << 32U) | static_cast<uint64_t>(d_quant);
}

void pack_materials_and_lights(PbrRendererState& st, const RenderScene& scene,
                               const RenderCamera& cam, const PbrRenderSettings& settings,
                               std::unordered_map<uint64_t, uint32_t>& mat_map,
                               std::vector<AlphaMode>& mat_alpha,
                               std::vector<bool>& mat_double_sided, PreparedFrameScene& out) {
    auto resolve_tex = [&](TextureProxyHandle h) -> uint32_t {
        if (const auto* tp = scene.get_texture(h)) {
            return st.device.texture_bindless_index(tp->texture);
        }
        return rhi::kInvalidBindlessIndex;
    };
    out.materials.push_back(GpuMaterial{});
    mat_alpha.push_back(AlphaMode::Opaque);
    mat_double_sided.push_back(false);

    scene.materials().for_each([&](MaterialProxyHandle h, const MaterialDesc& m) {
        if (out.materials.size() >= kMaxMaterialsPerFrame) {
            return;
        }
        const auto idx = static_cast<uint32_t>(out.materials.size());
        mat_map.emplace(h.pack(), idx);
        GpuMaterial gm{};
        gm.base_color[0] = m.base_color_factor.x;
        gm.base_color[1] = m.base_color_factor.y;
        gm.base_color[2] = m.base_color_factor.z;
        gm.base_color[3] = m.base_color_factor.w;
        gm.emissive_strength[0] = m.emissive_factor.x;
        gm.emissive_strength[1] = m.emissive_factor.y;
        gm.emissive_strength[2] = m.emissive_factor.z;
        gm.emissive_strength[3] = m.emissive_strength;
        gm.pbr_params[0] = m.metallic_factor;
        gm.pbr_params[1] = m.roughness_factor;
        gm.pbr_params[2] = m.clearcoat_factor;
        gm.pbr_params[3] = m.clearcoat_roughness;
        gm.misc_params[0] = m.ior;
        gm.misc_params[1] = m.alpha_cutoff;
        gm.misc_params[2] = static_cast<float>((m.double_sided ? 1U : 0U) |
                                               (m.alpha_mode == AlphaMode::Mask ? 2U : 0U));
        gm.tex_indices_0[0] = resolve_tex(m.base_color_tex);
        gm.tex_indices_0[1] = resolve_tex(m.normal_tex);
        gm.tex_indices_0[2] = resolve_tex(m.metallic_roughness_tex);
        gm.tex_indices_0[3] = resolve_tex(m.occlusion_tex);
        gm.tex_indices_1[0] = resolve_tex(m.emissive_tex);
        out.materials.push_back(gm);
        mat_alpha.push_back(m.alpha_mode);
        mat_double_sided.push_back(m.double_sided);
    });

    scene.lights().for_each([&](LightProxyHandle, const LightDesc& l) {
        if (out.lights.size() >= kMaxLightsPerFrame) {
            return;
        }
        GpuLight gl{};
        gl.pos_type[0] = l.position.x;
        gl.pos_type[1] = l.position.y;
        gl.pos_type[2] = l.position.z;
        gl.pos_type[3] = static_cast<float>(static_cast<uint8_t>(l.type));
        const math::Vec3 d = math::normalize(l.direction);
        gl.dir_range[0] = d.x;
        gl.dir_range[1] = d.y;
        gl.dir_range[2] = d.z;
        gl.dir_range[3] = l.range;
        gl.color_intensity[0] = l.color.x;
        gl.color_intensity[1] = l.color.y;
        gl.color_intensity[2] = l.color.z;
        gl.color_intensity[3] = l.intensity;
        gl.spot_shadow[0] = std::cos(l.inner_cone_rad);
        gl.spot_shadow[1] = std::cos(l.outer_cone_rad);
        gl.spot_shadow[2] = -1.0f;
        out.lights.push_back(gl);
    });
    if (settings.enable_shadows) {
        build_shadow_plan(scene, cam, settings.shadow_atlas_size, out.lights, out.shadow_plan);
    }
}

void pack_draw_list(const RenderScene& scene, const RenderCamera& cam,
                    const std::unordered_map<uint64_t, uint32_t>& mat_map,
                    const std::vector<AlphaMode>& mat_alpha,
                    const std::vector<bool>& mat_double_sided, PreparedFrameScene& out) {
    scene.objects().for_each([&](RenderObjectHandle, const RenderObjectDesc& o) {
        if (!o.visible || out.instances.size() >= kMaxInstancesPerFrame) {
            return;
        }
        const auto* mesh = scene.get_mesh(o.mesh);
        if (!mesh || mesh->index_count == 0U) {
            return;
        }
        uint32_t mat_idx = 0U;
        if (auto it = mat_map.find(o.material.pack()); it != mat_map.end()) {
            mat_idx = it->second;
        }
        const auto inst_idx = static_cast<uint32_t>(out.instances.size());
        out.instances.push_back(
            GpuDrawInstance{o.world_matrix, o.world_matrix.inverse().transposed(), {mat_idx}});

        const math::Vec3 wp{o.world_matrix.cols[3].x, o.world_matrix.cols[3].y,
                            o.world_matrix.cols[3].z};
        const bool is_trans = (mat_alpha[mat_idx] == AlphaMode::Blend);
        const bool ds = mat_double_sided[mat_idx];
        SortedDrawItem item{
            make_draw_sort_key(mat_idx, ds, math::length_sq(wp - cam.position), is_trans),
            inst_idx,
            mesh->vertex_buffer,
            mesh->index_buffer,
            mesh->index_count,
            ds,
            o.cast_shadows && !is_trans,
        };
        (is_trans ? out.transparent_draws : out.opaque_draws).push_back(item);
    });
    auto cmp = [](const SortedDrawItem& a, const SortedDrawItem& b) {
        return a.sort_key < b.sort_key;
    };
    std::sort(out.opaque_draws.begin(), out.opaque_draws.end(), cmp);
    std::sort(out.transparent_draws.begin(), out.transparent_draws.end(), cmp);
}

void pack_frame_uniforms(PbrRendererState& st, const RenderScene& scene, const RenderCamera& cam,
                         const PbrRenderSettings& settings, const RenderTargetSpec& target,
                         const PbrFrameBuffers& fb, PreparedFrameScene& out) {
    const EnvironmentDesc& env = scene.environment();
    GpuFrameData& fd = out.frame_data;
    fd.view = cam.view;
    fd.proj = cam.projection;
    fd.view_proj = cam.view_projection;
    fd.inv_view_proj = cam.inv_view_projection;
    fd.inv_proj = cam.inv_projection;
    fd.camera_pos_near[0] = cam.position.x;
    fd.camera_pos_near[1] = cam.position.y;
    fd.camera_pos_near[2] = cam.position.z;
    fd.camera_pos_near[3] = cam.near_plane;
    fd.viewport_far_time[0] = static_cast<float>(target.width);
    fd.viewport_far_time[1] = static_cast<float>(target.height);
    fd.viewport_far_time[2] = cam.far_plane;
    fd.sky_zenith_int[0] = env.sky_zenith.x;
    fd.sky_zenith_int[1] = env.sky_zenith.y;
    fd.sky_zenith_int[2] = env.sky_zenith.z;
    fd.sky_zenith_int[3] = env.intensity;
    fd.sky_horizon_rot[0] = env.sky_horizon.x;
    fd.sky_horizon_rot[1] = env.sky_horizon.y;
    fd.sky_horizon_rot[2] = env.sky_horizon.z;
    fd.sky_horizon_rot[3] = env.rotation_rad;
    fd.ground_color_flags[0] = env.ground_color.x;
    fd.ground_color_flags[1] = env.ground_color.y;
    fd.ground_color_flags[2] = env.ground_color.z;
    fd.ground_color_flags[3] =
        static_cast<float>((settings.enable_shadows ? 1U : 0U) | (settings.enable_gtao ? 2U : 0U) |
                           (settings.enable_ibl ? 4U : 0U));
    fd.counts[0] = static_cast<uint32_t>(out.lights.size());
    fd.counts[1] = static_cast<uint32_t>(out.shadow_plan.tiles.size());
    fd.counts[2] = static_cast<uint32_t>(out.materials.size());
    fd.ibl_indices_0[0] = st.device.texture_bindless_index(st.ibl.brdf_lut);
    fd.ibl_indices_0[1] = st.device.texture_bindless_index(st.ibl.irradiance);
    fd.ibl_indices_0[2] =
        scene.get_texture(env.hdri_texture)
            ? st.device.texture_bindless_index(scene.get_texture(env.hdri_texture)->texture)
            : rhi::kInvalidBindlessIndex;
    fd.ibl_indices_0[3] = st.device.sampler_bindless_index(st.samplers.linear_clamp);
    for (uint32_t i = 0U; i < 4U; ++i) {
        fd.ibl_spec_0_3[i] = st.device.texture_bindless_index(st.ibl.specular[i]);
    }
    fd.ibl_spec_4_aux[0] = st.device.texture_bindless_index(st.ibl.specular[4]);
    fd.ibl_spec_4_aux[1] = rhi::kInvalidBindlessIndex;
    fd.ibl_spec_4_aux[2] = rhi::kInvalidBindlessIndex;
    fd.ibl_spec_4_aux[3] = st.device.sampler_bindless_index(st.samplers.linear_repeat);
    fd.buffer_indices[0] = st.device.buffer_bindless_index(fb.frame_buf);
    fd.buffer_indices[1] = st.device.buffer_bindless_index(fb.material_buf);
    fd.buffer_indices[2] = st.device.buffer_bindless_index(fb.light_buf);
    fd.buffer_indices[3] = st.device.buffer_bindless_index(fb.shadow_buf);
    fd.extra_indices[0] = st.device.buffer_bindless_index(fb.instance_buf);
    fd.extra_indices[1] = rhi::kInvalidBindlessIndex;
    fd.extra_indices[2] = rhi::kInvalidBindlessIndex;
    fd.extra_indices[3] = st.device.sampler_bindless_index(st.samplers.nearest_clamp);
}

void wire_pass_captures(RenderGraph& graph, const PassHandles& ph,
                        std::span<const PassCaptureRequest> captures) {
    for (const auto& cap : captures) {
        if (cap.pass_name == "TonemapAndGradePass" || cap.pass_name == "final") {
            graph.request_capture("TonemapAndGradePass", ph.out, cap.output_png_path);
        } else if (cap.pass_name == "OpaqueForwardPass" && ph.hdr_opaque.valid()) {
            graph.request_capture("OpaqueForwardPass", ph.hdr_opaque, cap.output_png_path);
        } else if (cap.pass_name == "GTAODenoisePass" && ph.gtao.valid()) {
            graph.request_capture("GTAODenoisePass", ph.gtao, cap.output_png_path);
        } else if (cap.pass_name == "DepthNormalPrepass" && ph.normals.valid()) {
            graph.request_capture("DepthNormalPrepass", ph.normals, cap.output_png_path);
        } else if (cap.pass_name == "BloomPass" && ph.bloom.valid()) {
            graph.request_capture("BloomPass", ph.bloom, cap.output_png_path);
        } else if (cap.pass_name == "ShadowPass" && ph.shadow.valid()) {
            graph.request_capture("ShadowPass", ph.shadow, cap.output_png_path);
        }
    }
}

} // namespace

PbrRenderer::PbrRenderer(rhi::IDevice& device, shader::ShaderCompiler& compiler,
                         std::string shader_dir, ShaderBytecodeLoader spirv_loader)
    : state_(std::make_unique<detail::PbrRendererState>(device, compiler,
                                                        (!spirv_loader && shader_dir.empty())
                                                            ? std::string(ASTRAL_RENDER_SHADER_DIR)
                                                            : std::move(shader_dir),
                                                        std::move(spirv_loader))) {}

PbrRenderer::~PbrRenderer() {
    shutdown();
}

core::Result<void> PbrRenderer::init() {
    return state_->initialized ? core::Result<void>::success()
                               : detail::init_pbr_pipelines_and_resources(*state_);
}

void PbrRenderer::shutdown() noexcept {
    if (state_) {
        detail::destroy_pbr_resources(*state_);
    }
}

bool PbrRenderer::is_initialized() const noexcept {
    return state_ && state_->initialized;
}

core::Result<void> PbrRenderer::ensure_ibl_ready(const RenderScene& scene) {
    return detail::prefilter_environment_ibl(*state_, scene);
}

core::Result<void> PbrRenderer::render_frame(RenderGraph& graph, const RenderScene& scene,
                                             const RenderCamera& camera,
                                             const PbrRenderSettings& settings,
                                             const RenderTargetSpec& target,
                                             std::span<const PassCaptureRequest> captures) {
    if (!state_->initialized) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "PbrRenderer not initialized");
    }
    if (!target.color_target.is_valid() || target.width == 0U || target.height == 0U) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid RenderTargetSpec");
    }
    auto tm_pipe = detail::get_or_create_tonemap_pipeline(*state_, target.format);
    if (!tm_pipe) {
        return tm_pipe.error();
    }

    const PbrFrameBuffers& fb = state_->frame_bufs[state_->frame_slot];
    state_->frame_slot = (state_->frame_slot + 1U) % rhi::kFramesInFlight;

    auto prepared = std::make_shared<PreparedFrameScene>();
    std::unordered_map<uint64_t, uint32_t> mat_map;
    std::vector<AlphaMode> mat_alpha;
    std::vector<bool> mat_double_sided;
    pack_materials_and_lights(*state_, scene, camera, settings, mat_map, mat_alpha,
                              mat_double_sided, *prepared);
    pack_draw_list(scene, camera, mat_map, mat_alpha, mat_double_sided, *prepared);
    pack_frame_uniforms(*state_, scene, camera, settings, target, fb, *prepared);

    upload_mapped(state_->device, fb.material_buf, prepared->materials.data(),
                  prepared->materials.size());
    upload_mapped(state_->device, fb.light_buf, prepared->lights.data(), prepared->lights.size());
    upload_mapped(state_->device, fb.shadow_buf, prepared->shadow_plan.tiles.data(),
                  prepared->shadow_plan.tiles.size());
    upload_mapped(state_->device, fb.instance_buf, prepared->instances.data(),
                  prepared->instances.size());

    auto ph = std::make_shared<PassHandles>();
    register_ibl_prefilter_pass(*state_, graph, scene, ph);
    register_shadow_and_prepass(*state_, graph, prepared, fb, settings, target.width, target.height,
                                ph);
    register_gtao_passes(*state_, graph, prepared, fb, settings, target.width, target.height, ph);
    register_forward_and_sky_passes(*state_, graph, prepared, fb, settings, target.width,
                                    target.height, ph);
    register_post_passes(*state_, graph, settings, target, tm_pipe.value(), ph);
    wire_pass_captures(graph, *ph, captures);
    return core::Result<void>::success();
}

} // namespace astral::render
