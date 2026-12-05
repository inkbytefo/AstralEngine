#pragma once

#include "astral/core/result.hpp"
#include "astral/render/pbr_renderer.hpp"

#include "pbr_gpu_types.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace astral::render::detail {

struct PbrPipelines {
    rhi::PipelineHandle cs_brdf_lut;
    rhi::PipelineHandle cs_ibl_irradiance;
    rhi::PipelineHandle cs_ibl_specular;
    rhi::PipelineHandle shadow_opaque;
    rhi::PipelineHandle prepass_cull_back;
    rhi::PipelineHandle prepass_double_sided;
    rhi::PipelineHandle cs_gtao;
    rhi::PipelineHandle cs_gtao_denoise;
    rhi::PipelineHandle pbr_opaque;
    rhi::PipelineHandle pbr_opaque_double_sided;
    rhi::PipelineHandle pbr_transparent;
    rhi::PipelineHandle skybox;
    rhi::PipelineHandle cs_bloom_down;
    rhi::PipelineHandle cs_bloom_up;
    std::unordered_map<uint8_t, rhi::PipelineHandle> tonemap_by_format;
    std::vector<uint32_t> tonemap_vs_spirv;
    std::vector<uint32_t> tonemap_fs_spirv;
};

struct PbrIblResources {
    rhi::TextureHandle brdf_lut;
    rhi::TextureHandle irradiance;
    std::array<rhi::TextureHandle, kIblSpecLevels> specular{};
    bool brdf_generated = false;
    uint64_t baked_env_generation = 0U;
};

struct PbrFrameBuffers {
    rhi::BufferHandle frame_buf;
    rhi::BufferHandle material_buf;
    rhi::BufferHandle light_buf;
    rhi::BufferHandle shadow_buf;
    rhi::BufferHandle instance_buf;
};

struct PbrSamplers {
    rhi::SamplerHandle linear_repeat;
    rhi::SamplerHandle linear_clamp;
    rhi::SamplerHandle nearest_clamp;
};

struct SortedDrawItem {
    uint64_t sort_key = 0U;
    uint32_t instance_index = 0U;
    rhi::BufferHandle vertex_buffer;
    rhi::BufferHandle index_buffer;
    uint32_t index_count = 0U;
    bool double_sided = false;
    bool cast_shadows = true;
};

struct ShadowPassPlan {
    uint32_t atlas_size = 2048U;
    std::vector<GpuShadowTile> tiles;
    std::vector<rhi::Viewport> viewports;
    std::vector<rhi::Scissor> scissors;
};

struct PreparedFrameScene {
    std::vector<GpuMaterial> materials;
    std::vector<GpuLight> lights;
    std::vector<GpuDrawInstance> instances;
    std::vector<SortedDrawItem> opaque_draws;
    std::vector<SortedDrawItem> transparent_draws;
    ShadowPassPlan shadow_plan;
    GpuFrameData frame_data{};
};

struct PassHandles {
    std::vector<RGTextureHandle> ibl_deps;
    RGTextureHandle shadow{};
    RGTextureHandle depth{};
    RGTextureHandle normals{};
    RGTextureHandle gtao{};
    RGTextureHandle hdr_opaque{};
    RGTextureHandle hdr{};
    RGTextureHandle bloom{};
    RGTextureHandle out{};
};

struct PbrRendererState {
    rhi::IDevice& device;
    shader::ShaderCompiler& compiler;
    std::string shader_dir;
    ShaderBytecodeLoader spirv_loader;
    PbrPipelines pipes;
    PbrIblResources ibl;
    PbrSamplers samplers;
    std::array<PbrFrameBuffers, rhi::kFramesInFlight> frame_bufs{};
    uint32_t frame_slot = 0U;
    bool initialized = false;

    PbrRendererState(rhi::IDevice& dev, shader::ShaderCompiler& comp, std::string dir,
                     ShaderBytecodeLoader loader)
        : device(dev), compiler(comp), shader_dir(std::move(dir)), spirv_loader(std::move(loader)) {
    }
};

[[nodiscard]] core::Result<void> init_pbr_pipelines_and_resources(PbrRendererState& st);
void destroy_pbr_resources(PbrRendererState& st) noexcept;
[[nodiscard]] core::Result<rhi::PipelineHandle> get_or_create_tonemap_pipeline(PbrRendererState& st,
                                                                               rhi::Format fmt);

[[nodiscard]] core::Result<void> build_brdf_lut_and_ibl_textures(PbrRendererState& st);
[[nodiscard]] core::Result<void> prefilter_environment_ibl(PbrRendererState& st,
                                                           const RenderScene& scene);
void register_ibl_prefilter_pass(PbrRendererState& st, RenderGraph& graph, const RenderScene& scene,
                                 const std::shared_ptr<PassHandles>& ph);

void build_shadow_plan(const RenderScene& scene, const RenderCamera& camera, uint32_t atlas_size,
                       std::vector<GpuLight>& gpu_lights, ShadowPassPlan& out_plan);

void register_shadow_and_prepass(PbrRendererState& st, RenderGraph& graph,
                                 const std::shared_ptr<PreparedFrameScene>& prepared,
                                 const PbrFrameBuffers& fb, const PbrRenderSettings& settings,
                                 uint32_t w, uint32_t h, const std::shared_ptr<PassHandles>& ph);
void register_gtao_passes(PbrRendererState& st, RenderGraph& graph,
                          const std::shared_ptr<PreparedFrameScene>& prepared,
                          const PbrFrameBuffers& fb, const PbrRenderSettings& settings, uint32_t w,
                          uint32_t h, const std::shared_ptr<PassHandles>& ph);
void register_forward_and_sky_passes(PbrRendererState& st, RenderGraph& graph,
                                     const std::shared_ptr<PreparedFrameScene>& prepared,
                                     const PbrFrameBuffers& fb, const PbrRenderSettings& settings,
                                     uint32_t w, uint32_t h,
                                     const std::shared_ptr<PassHandles>& ph);
void register_post_passes(PbrRendererState& st, RenderGraph& graph,
                          const PbrRenderSettings& settings, const RenderTargetSpec& target,
                          rhi::PipelineHandle tonemap_pipe, const std::shared_ptr<PassHandles>& ph);

} // namespace astral::render::detail
