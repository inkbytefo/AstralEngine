#include "pbr_renderer_state.hpp"

#include <cstring>

namespace astral::render::detail {

namespace {

constexpr uint32_t kBrdfLutSize = 128U;
constexpr uint32_t kIrradianceSize = 64U;
constexpr std::array<uint32_t, kIblSpecLevels> kSpecSizes = {256U, 128U, 64U, 32U, 16U};
constexpr std::array<float, kIblSpecLevels> kSpecRoughnesses = {0.04f, 0.25f, 0.50f, 0.75f, 1.0f};

[[nodiscard]] core::Result<rhi::TextureHandle> create_ibl_tex(rhi::IDevice& dev, uint32_t size,
                                                              const char* name) {
    rhi::TextureDesc td{};
    td.width = size;
    td.height = size;
    td.format = rhi::Format::RGBA16Sfloat;
    td.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;
    td.debug_name = name;
    return dev.create_texture(td);
}

void push_ibl(rhi::ICommandList& cmd, const IblPush& pc) {
    cmd.push_constants(rhi::ShaderStage::Compute, 0U,
                       std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&pc), sizeof(pc)));
}

void record_ibl_dispatches(PbrRendererState& st, const EnvironmentDesc& env, uint32_t hdri_bindless,
                           bool bake_brdf, rhi::ICommandList& cmd) {
    IblPush base_pc{};
    base_pc.hdri_tex = hdri_bindless;
    base_pc.linear_clamp_samp = st.device.sampler_bindless_index(st.samplers.linear_clamp);
    base_pc.intensity = env.intensity;
    base_pc.rotation_rad = env.rotation_rad;
    base_pc.sky_zenith[0] = env.sky_zenith.x;
    base_pc.sky_zenith[1] = env.sky_zenith.y;
    base_pc.sky_zenith[2] = env.sky_zenith.z;
    base_pc.sky_horizon[0] = env.sky_horizon.x;
    base_pc.sky_horizon[1] = env.sky_horizon.y;
    base_pc.sky_horizon[2] = env.sky_horizon.z;
    base_pc.ground_color[0] = env.ground_color.x;
    base_pc.ground_color[1] = env.ground_color.y;
    base_pc.ground_color[2] = env.ground_color.z;

    if (bake_brdf) {
        IblPush pc = base_pc;
        pc.dst_rw_tex = st.device.texture_storage_index(st.ibl.brdf_lut);
        pc.width = kBrdfLutSize;
        pc.height = kBrdfLutSize;
        cmd.bind_pipeline(st.pipes.cs_brdf_lut);
        push_ibl(cmd, pc);
        cmd.dispatch((kBrdfLutSize + 7U) / 8U, (kBrdfLutSize + 7U) / 8U, 1U);
    }

    {
        IblPush pc = base_pc;
        pc.dst_rw_tex = st.device.texture_storage_index(st.ibl.irradiance);
        pc.width = kIrradianceSize;
        pc.height = kIrradianceSize;
        cmd.bind_pipeline(st.pipes.cs_ibl_irradiance);
        push_ibl(cmd, pc);
        cmd.dispatch((kIrradianceSize + 7U) / 8U, (kIrradianceSize + 7U) / 8U, 1U);
    }

    cmd.bind_pipeline(st.pipes.cs_ibl_specular);
    for (uint32_t i = 0U; i < kIblSpecLevels; ++i) {
        IblPush pc = base_pc;
        pc.dst_rw_tex = st.device.texture_storage_index(st.ibl.specular[i]);
        pc.width = kSpecSizes[i];
        pc.height = kSpecSizes[i];
        pc.roughness = kSpecRoughnesses[i];
        push_ibl(cmd, pc);
        cmd.dispatch((kSpecSizes[i] + 7U) / 8U, (kSpecSizes[i] + 7U) / 8U, 1U);
    }
}

} // namespace

core::Result<void> build_brdf_lut_and_ibl_textures(PbrRendererState& st) {
    auto brdf = create_ibl_tex(st.device, kBrdfLutSize, "PbrBrdfLut");
    if (!brdf) {
        return brdf.error();
    }
    st.ibl.brdf_lut = brdf.value();
    auto irr = create_ibl_tex(st.device, kIrradianceSize, "PbrIblIrradiance");
    if (!irr) {
        return irr.error();
    }
    st.ibl.irradiance = irr.value();
    for (uint32_t i = 0U; i < kIblSpecLevels; ++i) {
        const std::string name = "PbrIblSpec_" + std::to_string(i);
        auto sp = create_ibl_tex(st.device, kSpecSizes[i], name.c_str());
        if (!sp) {
            return sp.error();
        }
        st.ibl.specular[i] = sp.value();
    }
    st.ibl.brdf_generated = false;
    st.ibl.baked_env_generation = 0U;
    return core::Result<void>::success();
}

void register_ibl_prefilter_pass(PbrRendererState& st, RenderGraph& graph, const RenderScene& scene,
                                 const std::shared_ptr<PassHandles>& ph) {
    const uint64_t target_gen = scene.environment_generation();
    const bool bake_brdf = !st.ibl.brdf_generated;
    if (!bake_brdf && st.ibl.baked_env_generation == target_gen) {
        return;
    }

    const EnvironmentDesc env = scene.environment();
    uint32_t hdri_bindless = rhi::kInvalidBindlessIndex;
    if (const auto* hdri_proxy = scene.get_texture(env.hdri_texture)) {
        hdri_bindless = st.device.texture_bindless_index(hdri_proxy->texture);
    }

    auto import_ibl = [&](rhi::TextureHandle h, uint32_t sz, const char* nm,
                          bool first_use) -> RGTextureHandle {
        rhi::TextureDesc td{sz,
                            sz,
                            1U,
                            1U,
                            1U,
                            rhi::Format::RGBA16Sfloat,
                            rhi::TextureDimension::Tex2D,
                            rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage,
                            nm};
        const auto init_layout =
            first_use ? rhi::BarrierLayout::Undefined : rhi::BarrierLayout::ShaderReadOnly;
        return graph.import_texture(h, td, init_layout, rhi::BarrierLayout::ShaderReadOnly);
    };

    const bool first_env = (st.ibl.baked_env_generation == 0U);
    std::vector<RGTextureHandle> targets;
    if (bake_brdf) {
        targets.push_back(import_ibl(st.ibl.brdf_lut, kBrdfLutSize, "PbrBrdfLut", true));
    }
    targets.push_back(
        import_ibl(st.ibl.irradiance, kIrradianceSize, "PbrIblIrradiance", first_env));
    for (uint32_t i = 0U; i < kIblSpecLevels; ++i) {
        targets.push_back(import_ibl(st.ibl.specular[i], kSpecSizes[i], "PbrIblSpec", first_env));
    }

    graph.add_pass(
        "IBLPrefilterPass", rhi::QueueType::Graphics,
        [ph, targets](RGPassBuilder& b) {
            for (const auto h : targets) {
                ph->ibl_deps.push_back(b.write(h, RGResourceUsage::StorageWrite));
            }
        },
        [&st, env, hdri_bindless, bake_brdf, target_gen](rhi::ICommandList& cmd,
                                                         const RGPassResources&) {
            record_ibl_dispatches(st, env, hdri_bindless, bake_brdf, cmd);
            st.ibl.brdf_generated = true;
            st.ibl.baked_env_generation = target_gen;
        });
}

core::Result<void> prefilter_environment_ibl(PbrRendererState& st, const RenderScene& scene) {
    if (!st.initialized) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "PbrRenderer not initialized");
    }
    const uint64_t target_gen = scene.environment_generation();
    const bool bake_brdf = !st.ibl.brdf_generated;
    if (!bake_brdf && st.ibl.baked_env_generation == target_gen) {
        return core::Result<void>::success();
    }
    // Out-of-frame idle wait prevents clobbering IBL textures read by an in-flight submission.
    st.device.wait_idle();
    if (auto bf = st.device.begin_frame(); !bf) {
        return bf.error();
    }
    auto cmd_res = st.device.begin_command_list(rhi::QueueType::Graphics);
    if (!cmd_res) {
        st.device.end_frame();
        return cmd_res.error();
    }
    rhi::ICommandList& cmd = *cmd_res.value();

    std::vector<rhi::TextureBarrier> to_gen;
    std::vector<rhi::TextureBarrier> to_read;
    auto add_barriers = [&](rhi::TextureHandle h, bool first_use) {
        to_gen.push_back(
            {h, rhi::BarrierSync::None, rhi::BarrierAccess::None, rhi::BarrierSync::ComputeShader,
             rhi::BarrierAccess::ShaderWrite,
             first_use ? rhi::BarrierLayout::Undefined : rhi::BarrierLayout::ShaderReadOnly,
             rhi::BarrierLayout::General});
        to_read.push_back({h, rhi::BarrierSync::ComputeShader, rhi::BarrierAccess::ShaderWrite,
                           rhi::BarrierSync::FragmentShader, rhi::BarrierAccess::ShaderRead,
                           rhi::BarrierLayout::General, rhi::BarrierLayout::ShaderReadOnly});
    };
    const bool first_env = (st.ibl.baked_env_generation == 0U);
    if (bake_brdf) {
        add_barriers(st.ibl.brdf_lut, true);
    }
    add_barriers(st.ibl.irradiance, first_env);
    for (uint32_t i = 0U; i < kIblSpecLevels; ++i) {
        add_barriers(st.ibl.specular[i], first_env);
    }

    const EnvironmentDesc& env = scene.environment();
    uint32_t hdri_bindless = rhi::kInvalidBindlessIndex;
    if (const auto* hdri_proxy = scene.get_texture(env.hdri_texture)) {
        hdri_bindless = st.device.texture_bindless_index(hdri_proxy->texture);
    }

    cmd.begin_debug_label("IBLPrefilterPass");
    cmd.barrier({}, to_gen);
    record_ibl_dispatches(st, env, hdri_bindless, bake_brdf, cmd);
    cmd.barrier({}, to_read);
    cmd.end_debug_label();

    auto sub = st.device.submit(cmd, true);
    st.device.end_frame();
    if (!sub) {
        return sub.error();
    }
    st.ibl.brdf_generated = true;
    st.ibl.baked_env_generation = target_gen;
    return core::Result<void>::success();
}

} // namespace astral::render::detail
