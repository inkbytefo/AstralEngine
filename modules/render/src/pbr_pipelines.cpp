#include "pbr_renderer_state.hpp"

#include <filesystem>

namespace astral::render::detail {

namespace {

[[nodiscard]] core::Result<shader::CompiledShader> compile_pbr_shader(PbrRendererState& st,
                                                                      std::string_view file,
                                                                      std::string_view entry,
                                                                      shader::ShaderStage stage) {
    if (st.spirv_loader) {
        auto loaded = st.spirv_loader(file, entry, stage);
        if (!loaded) {
            return loaded.error();
        }
        constexpr uint32_t kSpirvMagic = 0x07230203U;
        if (loaded.value().size() < 5U || loaded.value()[0] != kSpirvMagic) {
            return core::Error::make(core::ErrorCode::ValidationFailed,
                                     "Invalid precompiled SPIR-V bytecode for " +
                                         std::string(file) + ":" + std::string(entry));
        }
        shader::CompiledShader compiled{};
        compiled.stage = stage;
        compiled.entry_point = std::string(entry);
        compiled.spirv = std::move(loaded.value());
        return compiled;
    }
    if (st.shader_dir.empty()) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "PbrRenderer shader_dir is empty and no SPIR-V loader was bound");
    }
    const std::filesystem::path full = std::filesystem::path(st.shader_dir) / file;
    shader::ShaderCompileRequest req{};
    req.source_path = full.string();
    req.entry_point = std::string(entry);
    req.stage = stage;
    req.include_dirs = {st.shader_dir};
    req.validate_spirv = true;
    return st.compiler.compile(req);
}

[[nodiscard]] core::Result<rhi::PipelineHandle>
make_compute_pipe(PbrRendererState& st, std::string_view file, std::string_view entry,
                  uint32_t push_bytes, std::string_view debug_name) {
    auto sh = compile_pbr_shader(st, file, entry, shader::ShaderStage::Compute);
    if (!sh) {
        return sh.error();
    }
    rhi::ComputePipelineDesc desc{};
    desc.compute_spirv = sh.value().spirv;
    desc.entry = entry;
    desc.push_constant_size = push_bytes;
    desc.debug_name = std::string(debug_name);
    return st.device.create_compute_pipeline(desc);
}

[[nodiscard]] std::vector<rhi::VertexBinding> pbr_vertex_bindings() {
    return {
        rhi::VertexBinding{.binding = 0U, .stride = sizeof(RenderVertex), .per_instance = false}};
}

[[nodiscard]] std::vector<rhi::VertexAttribute> pbr_vertex_attributes() {
    return {
        {.location = 0U, .binding = 0U, .format = rhi::Format::RGB32Sfloat, .offset = 0U},
        {.location = 1U, .binding = 0U, .format = rhi::Format::RGB32Sfloat, .offset = 12U},
        {.location = 2U, .binding = 0U, .format = rhi::Format::RGBA32Sfloat, .offset = 24U},
        {.location = 3U, .binding = 0U, .format = rhi::Format::RG32Sfloat, .offset = 40U},
    };
}

template <typename HandleT>
[[nodiscard]] core::Result<void> assign_or_fail(core::Result<HandleT> res, HandleT& dst) {
    if (!res) {
        return res.error();
    }
    dst = res.value();
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> create_samplers_and_buffers(PbrRendererState& st) {
    rhi::SamplerDesc repeat{};
    repeat.address_u = rhi::AddressMode::Repeat;
    repeat.address_v = rhi::AddressMode::Repeat;
    repeat.max_anisotropy = 8.0f;
    repeat.debug_name = "PbrLinearRepeat";
    rhi::SamplerDesc clamp{};
    clamp.address_u = rhi::AddressMode::ClampToEdge;
    clamp.address_v = rhi::AddressMode::ClampToEdge;
    clamp.debug_name = "PbrLinearClamp";
    rhi::SamplerDesc nearest = clamp;
    nearest.min_filter = rhi::Filter::Nearest;
    nearest.mag_filter = rhi::Filter::Nearest;
    nearest.mip_filter = rhi::Filter::Nearest;
    nearest.debug_name = "PbrNearestClamp";

    if (auto r = assign_or_fail(st.device.create_sampler(repeat), st.samplers.linear_repeat); !r) {
        return r.error();
    }
    if (auto r = assign_or_fail(st.device.create_sampler(clamp), st.samplers.linear_clamp); !r) {
        return r.error();
    }
    if (auto r = assign_or_fail(st.device.create_sampler(nearest), st.samplers.nearest_clamp); !r) {
        return r.error();
    }

    auto make_ssbo = [&](uint64_t bytes, const char* name, rhi::BufferHandle& dst) {
        rhi::BufferDesc bd{};
        bd.size = bytes;
        bd.usage = rhi::BufferUsage::Storage;
        bd.memory = rhi::MemoryUsage::CpuToGpu;
        bd.persistent_map = true;
        bd.debug_name = name;
        return assign_or_fail(st.device.create_buffer(bd), dst);
    };
    for (auto& fb : st.frame_bufs) {
        if (auto r = make_ssbo(sizeof(GpuFrameData), "PbrFrameBuf", fb.frame_buf); !r) {
            return r.error();
        }
        if (auto r = make_ssbo(sizeof(GpuMaterial) * kMaxMaterialsPerFrame, "PbrMaterialBuf",
                               fb.material_buf);
            !r) {
            return r.error();
        }
        if (auto r = make_ssbo(sizeof(GpuLight) * kMaxLightsPerFrame, "PbrLightBuf", fb.light_buf);
            !r) {
            return r.error();
        }
        if (auto r = make_ssbo(sizeof(GpuShadowTile) * kMaxShadowTilesPerFrame, "PbrShadowBuf",
                               fb.shadow_buf);
            !r) {
            return r.error();
        }
        if (auto r = make_ssbo(sizeof(GpuDrawInstance) * kMaxInstancesPerFrame, "PbrInstanceBuf",
                               fb.instance_buf);
            !r) {
            return r.error();
        }
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> create_compute_pipelines(PbrRendererState& st) {
    struct Spec {
        const char* file;
        const char* entry;
        uint32_t push_bytes;
        const char* name;
        rhi::PipelineHandle* dst;
    };
    const std::array<Spec, 7> specs = {{
        {"ibl_prefilter.slang", "cs_brdf_lut", sizeof(IblPush), "PbrBrdfLut",
         &st.pipes.cs_brdf_lut},
        {"ibl_prefilter.slang", "cs_ibl_irradiance", sizeof(IblPush), "PbrIblIrradiance",
         &st.pipes.cs_ibl_irradiance},
        {"ibl_prefilter.slang", "cs_ibl_specular", sizeof(IblPush), "PbrIblSpecular",
         &st.pipes.cs_ibl_specular},
        {"gtao.slang", "cs_gtao", sizeof(GtaoPush), "PbrGtao", &st.pipes.cs_gtao},
        {"gtao.slang", "cs_gtao_denoise", sizeof(GtaoPush), "PbrGtaoDenoise",
         &st.pipes.cs_gtao_denoise},
        {"bloom.slang", "cs_bloom_downsample", sizeof(BloomPush), "PbrBloomDown",
         &st.pipes.cs_bloom_down},
        {"bloom.slang", "cs_bloom_upsample", sizeof(BloomPush), "PbrBloomUp",
         &st.pipes.cs_bloom_up},
    }};
    for (const auto& s : specs) {
        if (auto r = assign_or_fail(make_compute_pipe(st, s.file, s.entry, s.push_bytes, s.name),
                                    *s.dst);
            !r) {
            return r.error();
        }
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> create_shadow_and_prepass_pipelines(PbrRendererState& st) {
    auto shadow_vs =
        compile_pbr_shader(st, "shadow_map.slang", "vs_shadow", shader::ShaderStage::Vertex);
    auto pre_vs = compile_pbr_shader(st, "depth_normal_prepass.slang", "vs_prepass",
                                     shader::ShaderStage::Vertex);
    auto pre_fs = compile_pbr_shader(st, "depth_normal_prepass.slang", "fs_prepass",
                                     shader::ShaderStage::Fragment);
    if (!shadow_vs || !pre_vs || !pre_fs) {
        return core::Error::make(core::ErrorCode::DeviceError,
                                 "Failed compiling shadow/prepass shaders");
    }

    rhi::GraphicsPipelineDesc sd{};
    sd.vertex_spirv = shadow_vs.value().spirv;
    sd.vertex_entry = "vs_shadow";
    sd.vertex_bindings = pbr_vertex_bindings();
    sd.vertex_attributes = {
        {.location = 0U, .binding = 0U, .format = rhi::Format::RGB32Sfloat, .offset = 0U},
    };
    sd.depth_format = rhi::Format::D32Sfloat;
    sd.cull_mode = rhi::CullMode::None;
    sd.front_face = rhi::FrontFace::CounterClockwise;
    sd.depth_compare = rhi::CompareOp::GreaterOrEqual;
    sd.push_constant_size = sizeof(ShadowPush);
    sd.debug_name = "PbrShadowPipe";
    if (auto r = assign_or_fail(st.device.create_graphics_pipeline(sd), st.pipes.shadow_opaque);
        !r) {
        return r.error();
    }

    rhi::GraphicsPipelineDesc pd{};
    pd.vertex_spirv = pre_vs.value().spirv;
    pd.fragment_spirv = pre_fs.value().spirv;
    pd.vertex_entry = "vs_prepass";
    pd.fragment_entry = "fs_prepass";
    pd.vertex_bindings = pbr_vertex_bindings();
    pd.vertex_attributes = {
        {.location = 0U, .binding = 0U, .format = rhi::Format::RGB32Sfloat, .offset = 0U},
        {.location = 1U, .binding = 0U, .format = rhi::Format::RGB32Sfloat, .offset = 12U},
        {.location = 3U, .binding = 0U, .format = rhi::Format::RG32Sfloat, .offset = 40U},
    };
    pd.color_formats = {rhi::Format::RGBA16Sfloat};
    pd.depth_format = rhi::Format::D32Sfloat;
    pd.cull_mode = rhi::CullMode::Back;
    pd.front_face = rhi::FrontFace::CounterClockwise;
    pd.depth_compare = rhi::CompareOp::GreaterOrEqual;
    pd.push_constant_size = sizeof(PrepassPush);
    pd.debug_name = "PbrPrepassBack";
    if (auto r = assign_or_fail(st.device.create_graphics_pipeline(pd), st.pipes.prepass_cull_back);
        !r) {
        return r.error();
    }
    pd.cull_mode = rhi::CullMode::None;
    pd.debug_name = "PbrPrepassDoubleSided";
    return assign_or_fail(st.device.create_graphics_pipeline(pd), st.pipes.prepass_double_sided);
}

[[nodiscard]] core::Result<void> create_forward_and_sky_pipelines(PbrRendererState& st) {
    auto pbr_vs =
        compile_pbr_shader(st, "pbr_forward.slang", "vs_pbr", shader::ShaderStage::Vertex);
    auto pbr_fs =
        compile_pbr_shader(st, "pbr_forward.slang", "fs_pbr", shader::ShaderStage::Fragment);
    auto sky_vs = compile_pbr_shader(st, "skybox.slang", "vs_skybox", shader::ShaderStage::Vertex);
    auto sky_fs =
        compile_pbr_shader(st, "skybox.slang", "fs_skybox", shader::ShaderStage::Fragment);
    auto tm_vs =
        compile_pbr_shader(st, "tonemap.slang", "vs_fullscreen", shader::ShaderStage::Vertex);
    auto tm_fs =
        compile_pbr_shader(st, "tonemap.slang", "fs_tonemap", shader::ShaderStage::Fragment);
    if (!pbr_vs || !pbr_fs || !sky_vs || !sky_fs || !tm_vs || !tm_fs) {
        return core::Error::make(core::ErrorCode::DeviceError,
                                 "Failed compiling forward/sky/tonemap shaders");
    }
    st.pipes.tonemap_vs_spirv = std::move(tm_vs.value().spirv);
    st.pipes.tonemap_fs_spirv = std::move(tm_fs.value().spirv);

    rhi::GraphicsPipelineDesc fd{};
    fd.vertex_spirv = pbr_vs.value().spirv;
    fd.fragment_spirv = pbr_fs.value().spirv;
    fd.vertex_entry = "vs_pbr";
    fd.fragment_entry = "fs_pbr";
    fd.vertex_bindings = pbr_vertex_bindings();
    fd.vertex_attributes = pbr_vertex_attributes();
    fd.color_formats = {rhi::Format::RGBA16Sfloat};
    fd.depth_format = rhi::Format::D32Sfloat;
    fd.cull_mode = rhi::CullMode::Back;
    fd.front_face = rhi::FrontFace::CounterClockwise;
    fd.depth_test = true;
    fd.depth_write = false;
    fd.depth_compare = rhi::CompareOp::GreaterOrEqual;
    fd.push_constant_size = sizeof(PbrPush);
    fd.debug_name = "PbrForwardOpaque";
    if (auto r = assign_or_fail(st.device.create_graphics_pipeline(fd), st.pipes.pbr_opaque); !r) {
        return r.error();
    }
    fd.cull_mode = rhi::CullMode::None;
    fd.debug_name = "PbrForwardDoubleSided";
    if (auto r = assign_or_fail(st.device.create_graphics_pipeline(fd),
                                st.pipes.pbr_opaque_double_sided);
        !r) {
        return r.error();
    }
    fd.blend_mode = rhi::BlendMode::AlphaBlend;
    fd.debug_name = "PbrForwardTransparent";
    if (auto r = assign_or_fail(st.device.create_graphics_pipeline(fd), st.pipes.pbr_transparent);
        !r) {
        return r.error();
    }

    rhi::GraphicsPipelineDesc skd{};
    skd.vertex_spirv = sky_vs.value().spirv;
    skd.fragment_spirv = sky_fs.value().spirv;
    skd.vertex_entry = "vs_skybox";
    skd.fragment_entry = "fs_skybox";
    skd.color_formats = {rhi::Format::RGBA16Sfloat};
    skd.depth_format = rhi::Format::D32Sfloat;
    skd.cull_mode = rhi::CullMode::None;
    skd.depth_test = true;
    skd.depth_write = false;
    skd.depth_compare = rhi::CompareOp::Equal;
    skd.push_constant_size = sizeof(SkyPush);
    skd.debug_name = "PbrSkyboxPipe";
    return assign_or_fail(st.device.create_graphics_pipeline(skd), st.pipes.skybox);
}

} // namespace

core::Result<rhi::PipelineHandle> get_or_create_tonemap_pipeline(PbrRendererState& st,
                                                                 rhi::Format fmt) {
    const auto key = static_cast<uint8_t>(fmt);
    if (auto it = st.pipes.tonemap_by_format.find(key); it != st.pipes.tonemap_by_format.end()) {
        return it->second;
    }
    rhi::GraphicsPipelineDesc td{};
    td.vertex_spirv = st.pipes.tonemap_vs_spirv;
    td.fragment_spirv = st.pipes.tonemap_fs_spirv;
    td.vertex_entry = "vs_fullscreen";
    td.fragment_entry = "fs_tonemap";
    td.color_formats = {fmt};
    td.cull_mode = rhi::CullMode::None;
    td.depth_test = false;
    td.depth_write = false;
    td.push_constant_size = sizeof(TonemapPush);
    td.debug_name = "PbrTonemapPipe";
    auto res = st.device.create_graphics_pipeline(td);
    if (!res) {
        return res.error();
    }
    st.pipes.tonemap_by_format.emplace(key, res.value());
    return res.value();
}

core::Result<void> init_pbr_pipelines_and_resources(PbrRendererState& st) {
    auto cleanup = [&](core::Error err) -> core::Result<void> {
        destroy_pbr_resources(st);
        return err;
    };
    if (auto r = create_samplers_and_buffers(st); !r) {
        return cleanup(r.error());
    }
    if (auto r = create_compute_pipelines(st); !r) {
        return cleanup(r.error());
    }
    if (auto r = create_shadow_and_prepass_pipelines(st); !r) {
        return cleanup(r.error());
    }
    if (auto r = create_forward_and_sky_pipelines(st); !r) {
        return cleanup(r.error());
    }
    if (auto r = build_brdf_lut_and_ibl_textures(st); !r) {
        return cleanup(r.error());
    }
    st.initialized = true;
    return core::Result<void>::success();
}

void destroy_pbr_resources(PbrRendererState& st) noexcept {
    for (auto* p :
         {&st.pipes.cs_brdf_lut, &st.pipes.cs_ibl_irradiance, &st.pipes.cs_ibl_specular,
          &st.pipes.shadow_opaque, &st.pipes.prepass_cull_back, &st.pipes.prepass_double_sided,
          &st.pipes.cs_gtao, &st.pipes.cs_gtao_denoise, &st.pipes.pbr_opaque,
          &st.pipes.pbr_opaque_double_sided, &st.pipes.pbr_transparent, &st.pipes.skybox,
          &st.pipes.cs_bloom_down, &st.pipes.cs_bloom_up}) {
        if (p->is_valid()) {
            st.device.destroy_pipeline(*p);
            *p = {};
        }
    }
    for (auto& kv : st.pipes.tonemap_by_format) {
        if (kv.second.is_valid()) {
            st.device.destroy_pipeline(kv.second);
        }
    }
    st.pipes.tonemap_by_format.clear();

    for (auto* t : {&st.ibl.brdf_lut, &st.ibl.irradiance}) {
        if (t->is_valid()) {
            st.device.destroy_texture(*t);
            *t = {};
        }
    }
    for (auto& t : st.ibl.specular) {
        if (t.is_valid()) {
            st.device.destroy_texture(t);
            t = {};
        }
    }
    for (auto* s :
         {&st.samplers.linear_repeat, &st.samplers.linear_clamp, &st.samplers.nearest_clamp}) {
        if (s->is_valid()) {
            st.device.destroy_sampler(*s);
            *s = {};
        }
    }
    for (auto& fb : st.frame_bufs) {
        for (auto* b :
             {&fb.frame_buf, &fb.material_buf, &fb.light_buf, &fb.shadow_buf, &fb.instance_buf}) {
            if (b->is_valid()) {
                st.device.destroy_buffer(*b);
                *b = {};
            }
        }
    }
    st.initialized = false;
}

} // namespace astral::render::detail
