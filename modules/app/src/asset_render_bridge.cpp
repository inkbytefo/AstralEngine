#include "astral/app/asset_render_bridge.hpp"

#include <cstring>
#include <utility>

namespace astral::app {

namespace {

[[nodiscard]] rhi::Format to_rhi_format(assets::TexturePixelFormat fmt) noexcept {
    switch (fmt) {
    case assets::TexturePixelFormat::RGBA8Unorm:
        return rhi::Format::RGBA8Unorm;
    case assets::TexturePixelFormat::RGBA8Srgb:
        return rhi::Format::RGBA8Srgb;
    case assets::TexturePixelFormat::RGBA32Sfloat:
        return rhi::Format::RGBA32Sfloat;
    }
    return rhi::Format::RGBA8Unorm;
}

[[nodiscard]] render::AlphaMode to_render_alpha(assets::AlphaMode m) noexcept {
    switch (m) {
    case assets::AlphaMode::Opaque:
        return render::AlphaMode::Opaque;
    case assets::AlphaMode::Mask:
        return render::AlphaMode::Mask;
    case assets::AlphaMode::Blend:
        return render::AlphaMode::Blend;
    }
    return render::AlphaMode::Opaque;
}

[[nodiscard]] render::LightType to_render_light_type(assets::SceneLightType t) noexcept {
    switch (t) {
    case assets::SceneLightType::Directional:
        return render::LightType::Directional;
    case assets::SceneLightType::Point:
        return render::LightType::Point;
    case assets::SceneLightType::Spot:
        return render::LightType::Spot;
    }
    return render::LightType::Point;
}

[[nodiscard]] core::Result<void> validate_mesh_data(const assets::MeshData& mesh) {
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "MeshData is empty");
    }
    const size_t vcount = mesh.vertices.size();
    for (const uint32_t idx : mesh.indices) {
        if (static_cast<size_t>(idx) >= vcount) {
            return core::Error::make(core::ErrorCode::ValidationFailed,
                                     "MeshData index out of vertex bounds");
        }
    }
    for (const auto& sm : mesh.submeshes) {
        const size_t end = static_cast<size_t>(sm.first_index) + sm.index_count;
        if (sm.index_count == 0U || end > mesh.indices.size()) {
            return core::Error::make(core::ErrorCode::ValidationFailed,
                                     "MeshData submesh index range out of bounds");
        }
    }
    return core::Result<void>::success();
}

[[nodiscard]] std::vector<render::RenderVertex>
convert_vertices(const std::vector<assets::MeshVertex>& src) {
    static_assert(sizeof(assets::MeshVertex) == sizeof(render::RenderVertex));
    std::vector<render::RenderVertex> verts(src.size());
    for (size_t i = 0U; i < src.size(); ++i) {
        const auto& s = src[i];
        verts[i] = {
            {s.position.x, s.position.y, s.position.z},
            {s.normal.x, s.normal.y, s.normal.z},
            {s.tangent.x, s.tangent.y, s.tangent.z, s.tangent.w},
            {s.uv.x, s.uv.y},
        };
    }
    return verts;
}

[[nodiscard]] core::Result<void> validate_scene_asset(const assets::SceneAssetData& asset) {
    auto check_idx = [](int32_t idx, size_t limit, const char* what) -> core::Result<void> {
        if (idx < -1 || (idx >= 0 && static_cast<size_t>(idx) >= limit)) {
            return core::Error::make(core::ErrorCode::ValidationFailed,
                                     std::string("Out-of-range ") + what + " index in scene asset");
        }
        return core::Result<void>::success();
    };
    for (const auto& mat : asset.materials) {
        for (int32_t ti :
             {mat.base_color_texture, mat.normal_texture, mat.metallic_roughness_texture,
              mat.occlusion_texture, mat.emissive_texture}) {
            if (auto r = check_idx(ti, asset.textures.size(), "texture"); !r) {
                return r.error();
            }
        }
    }
    for (const auto& mesh : asset.meshes) {
        if (auto r = validate_mesh_data(mesh); !r) {
            return r.error();
        }
        for (const auto& sm : mesh.submeshes) {
            if (auto r = check_idx(sm.material_index, asset.materials.size(), "material"); !r) {
                return r.error();
            }
        }
    }
    for (const auto& nd : asset.nodes) {
        if (auto r = check_idx(nd.parent_index, asset.nodes.size(), "node parent"); !r) {
            return r.error();
        }
        if (auto r = check_idx(nd.mesh_index, asset.meshes.size(), "node mesh"); !r) {
            return r.error();
        }
        if (auto r = check_idx(nd.light_index, asset.lights.size(), "node light"); !r) {
            return r.error();
        }
    }
    return core::Result<void>::success();
}

// Iterative hierarchy resolution rejecting any parent cycle cleanly.
[[nodiscard]] core::Result<std::vector<math::Mat4>>
resolve_node_worlds_iterative(const assets::SceneAssetData& asset) {
    const size_t n = asset.nodes.size();
    std::vector<math::Mat4> worlds(n, math::Mat4::identity());
    std::vector<uint8_t> state(n, 0U); // 0=unvisited, 1=visiting, 2=done
    std::vector<size_t> chain;

    for (size_t start = 0U; start < n; ++start) {
        if (state[start] == 2U) {
            continue;
        }
        chain.clear();
        size_t cur = start;
        while (true) {
            if (state[cur] == 1U) {
                return core::Error::make(core::ErrorCode::ValidationFailed,
                                         "Cycle detected in SceneAssetData node hierarchy");
            }
            if (state[cur] == 2U) {
                break;
            }
            state[cur] = 1U;
            chain.push_back(cur);
            const int32_t parent = asset.nodes[cur].parent_index;
            if (parent < 0) {
                break;
            }
            cur = static_cast<size_t>(parent);
        }
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            const size_t idx = *it;
            const auto& nd = asset.nodes[idx];
            const math::Mat4 local = nd.local_transform.to_matrix();
            worlds[idx] = nd.parent_index >= 0
                              ? (worlds[static_cast<size_t>(nd.parent_index)] * local)
                              : local;
            state[idx] = 2U;
        }
    }
    return worlds;
}

struct UploadRollbackGuard {
    render::RenderScene& scene;
    UploadedSceneHandles& handles;
    bool committed = false;

    ~UploadRollbackGuard() {
        if (committed) {
            return;
        }
        for (const auto h : handles.objects) {
            scene.destroy_object(h);
        }
        for (const auto h : handles.lights) {
            scene.destroy_light(h);
        }
        for (const auto h : handles.meshes) {
            scene.destroy_mesh(h);
        }
        for (const auto h : handles.materials) {
            scene.destroy_material(h);
        }
        for (const auto h : handles.textures) {
            scene.destroy_texture(h);
        }
    }
};

[[nodiscard]] core::Result<void>
upload_slot_textures(render::RenderScene& scene, const assets::SceneAssetData& asset,
                     std::vector<render::TextureProxyHandle>& color_tex,
                     std::vector<render::TextureProxyHandle>& linear_tex,
                     UploadedSceneHandles& out) {
    const size_t tcount = asset.textures.size();
    std::vector<bool> need_color(tcount, false);
    std::vector<bool> need_linear(tcount, false);
    for (const auto& mat : asset.materials) {
        if (mat.base_color_texture >= 0) {
            need_color[static_cast<size_t>(mat.base_color_texture)] = true;
        }
        if (mat.emissive_texture >= 0) {
            need_color[static_cast<size_t>(mat.emissive_texture)] = true;
        }
        for (int32_t li :
             {mat.normal_texture, mat.metallic_roughness_texture, mat.occlusion_texture}) {
            if (li >= 0) {
                need_linear[static_cast<size_t>(li)] = true;
            }
        }
    }
    color_tex.resize(tcount);
    linear_tex.resize(tcount);
    for (size_t i = 0U; i < tcount; ++i) {
        const auto& src = asset.textures[i];
        if (!src.valid()) {
            continue;
        }
        const bool is_hdr = (src.format == assets::TexturePixelFormat::RGBA32Sfloat);
        if (need_color[i] ||
            (!need_linear[i] && src.format == assets::TexturePixelFormat::RGBA8Srgb)) {
            const rhi::Format fmt = is_hdr ? rhi::Format::RGBA32Sfloat : rhi::Format::RGBA8Srgb;
            auto r = scene.create_texture({src.width, src.height, fmt, src.bytes, src.name});
            if (!r) {
                return r.error();
            }
            color_tex[i] = r.value();
            out.textures.push_back(r.value());
        }
        if (need_linear[i] || (!need_color[i] && !color_tex[i].is_valid())) {
            if (is_hdr && color_tex[i].is_valid()) {
                linear_tex[i] = color_tex[i];
            } else {
                const rhi::Format fmt =
                    is_hdr ? rhi::Format::RGBA32Sfloat : rhi::Format::RGBA8Unorm;
                auto r = scene.create_texture(
                    {src.width, src.height, fmt, src.bytes, src.name + "_linear"});
                if (!r) {
                    return r.error();
                }
                linear_tex[i] = r.value();
                out.textures.push_back(r.value());
            }
        }
    }
    return core::Result<void>::success();
}

struct CompactedMeshSlice {
    std::vector<render::RenderVertex> vertices;
    std::vector<uint32_t> indices;
};

[[nodiscard]] CompactedMeshSlice
compact_submesh_slice(const std::vector<render::RenderVertex>& all_verts,
                      std::span<const uint32_t> src_indices, std::vector<uint32_t>& remap,
                      std::vector<uint32_t>& touched) {
    constexpr uint32_t kUnmapped = 0xFFFFFFFFU;
    CompactedMeshSlice out{};
    out.indices.reserve(src_indices.size());
    touched.clear();
    for (const uint32_t orig_idx : src_indices) {
        uint32_t mapped = remap[orig_idx];
        if (mapped == kUnmapped) {
            mapped = static_cast<uint32_t>(out.vertices.size());
            remap[orig_idx] = mapped;
            touched.push_back(orig_idx);
            out.vertices.push_back(all_verts[orig_idx]);
        }
        out.indices.push_back(mapped);
    }
    for (const uint32_t orig_idx : touched) {
        remap[orig_idx] = kUnmapped;
    }
    return out;
}

[[nodiscard]] core::Result<void> upload_mesh_slices(
    render::RenderScene& scene, const assets::SceneAssetData& asset,
    std::vector<std::vector<std::pair<render::MeshProxyHandle, int32_t>>>& mesh_parts,
    UploadedSceneHandles& out) {
    constexpr uint32_t kUnmapped = 0xFFFFFFFFU;
    mesh_parts.resize(asset.meshes.size());
    std::vector<uint32_t> remap;
    std::vector<uint32_t> touched;

    for (size_t i = 0U; i < asset.meshes.size(); ++i) {
        const auto& m = asset.meshes[i];
        const auto verts = convert_vertices(m.vertices);
        if (remap.size() < verts.size()) {
            remap.assign(verts.size(), kUnmapped);
        }
        if (m.submeshes.empty()) {
            const auto compacted = compact_submesh_slice(verts, m.indices, remap, touched);
            auto r = scene.create_mesh({compacted.vertices, compacted.indices, m.bounds, m.name});
            if (!r) {
                return r.error();
            }
            out.meshes.push_back(r.value());
            mesh_parts[i].emplace_back(r.value(), -1);
            continue;
        }
        for (size_t s = 0U; s < m.submeshes.size(); ++s) {
            const auto& sm = m.submeshes[s];
            const std::string part_name =
                m.submeshes.size() == 1U ? m.name : (m.name + "_sub" + std::to_string(s));
            const std::span<const uint32_t> slice(m.indices.data() + sm.first_index,
                                                  sm.index_count);
            const auto compacted = compact_submesh_slice(verts, slice, remap, touched);
            auto r =
                scene.create_mesh({compacted.vertices, compacted.indices, sm.bounds, part_name});
            if (!r) {
                return r.error();
            }
            out.meshes.push_back(r.value());
            mesh_parts[i].emplace_back(r.value(), sm.material_index);
        }
    }
    return core::Result<void>::success();
}

} // namespace

core::Result<render::MeshProxyHandle> upload_mesh_to_scene(render::RenderScene& scene,
                                                           const assets::MeshData& mesh) {
    if (auto v = validate_mesh_data(mesh); !v) {
        return v.error();
    }
    const auto verts = convert_vertices(mesh.vertices);
    return scene.create_mesh({verts, mesh.indices, mesh.bounds, mesh.name});
}

core::Result<render::TextureProxyHandle> upload_texture_to_scene(render::RenderScene& scene,
                                                                 const assets::TextureData& tex) {
    if (!tex.valid()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "TextureData is invalid");
    }
    return scene.create_texture(
        {tex.width, tex.height, to_rhi_format(tex.format), tex.bytes, tex.name});
}

render::MaterialDesc
convert_material_desc(const assets::MaterialData& mat,
                      const std::vector<render::TextureProxyHandle>& color_textures,
                      const std::vector<render::TextureProxyHandle>& linear_textures) {
    const auto& lin = linear_textures.empty() ? color_textures : linear_textures;
    auto tex_at = [](const std::vector<render::TextureProxyHandle>& list,
                     int32_t idx) -> render::TextureProxyHandle {
        return (idx >= 0 && static_cast<size_t>(idx) < list.size()) ? list[static_cast<size_t>(idx)]
                                                                    : render::TextureProxyHandle{};
    };
    render::MaterialDesc out{};
    out.base_color_factor = mat.base_color_factor;
    out.emissive_factor = mat.emissive_factor;
    out.emissive_strength = mat.emissive_strength;
    out.metallic_factor = mat.metallic_factor;
    out.roughness_factor = mat.roughness_factor;
    out.clearcoat_factor = mat.clearcoat_factor;
    out.clearcoat_roughness = mat.clearcoat_roughness;
    out.ior = mat.ior;
    out.alpha_cutoff = mat.alpha_cutoff;
    out.alpha_mode = to_render_alpha(mat.alpha_mode);
    out.double_sided = mat.double_sided;
    out.base_color_tex = tex_at(color_textures, mat.base_color_texture);
    out.normal_tex = tex_at(lin, mat.normal_texture);
    out.metallic_roughness_tex = tex_at(lin, mat.metallic_roughness_texture);
    out.occlusion_tex = tex_at(lin, mat.occlusion_texture);
    out.emissive_tex = tex_at(color_textures, mat.emissive_texture);
    out.debug_name = mat.name;
    return out;
}

core::Result<UploadedSceneHandles> upload_scene_asset(render::RenderScene& scene,
                                                      const assets::SceneAssetData& asset,
                                                      const math::Mat4& root_transform) {
    if (auto v = validate_scene_asset(asset); !v) {
        return v.error();
    }
    auto worlds_res = resolve_node_worlds_iterative(asset);
    if (!worlds_res) {
        return worlds_res.error();
    }
    const auto& node_worlds = worlds_res.value();

    UploadedSceneHandles out{};
    UploadRollbackGuard rollback{scene, out, false};

    std::vector<render::TextureProxyHandle> color_tex;
    std::vector<render::TextureProxyHandle> linear_tex;
    if (auto tr = upload_slot_textures(scene, asset, color_tex, linear_tex, out); !tr) {
        return tr.error();
    }

    out.materials.reserve(asset.materials.size());
    for (const auto& mat : asset.materials) {
        out.materials.push_back(
            scene.create_material(convert_material_desc(mat, color_tex, linear_tex)));
    }

    // Upload per-submesh slices so every declared primitive index range binds its exact material
    // and compacts only its referenced vertices.
    std::vector<std::vector<std::pair<render::MeshProxyHandle, int32_t>>> mesh_parts;
    if (auto mr = upload_mesh_slices(scene, asset, mesh_parts, out); !mr) {
        return mr.error();
    }

    for (size_t i = 0U; i < asset.nodes.size(); ++i) {
        const math::Mat4 world_m = root_transform * node_worlds[i];
        const auto& nd = asset.nodes[i];
        if (nd.mesh_index >= 0) {
            for (const auto& [mh, mi] : mesh_parts[static_cast<size_t>(nd.mesh_index)]) {
                const render::MaterialProxyHandle mat_h =
                    mi >= 0 ? out.materials[static_cast<size_t>(mi)]
                            : render::MaterialProxyHandle{};
                out.objects.push_back(scene.create_object({mh, mat_h, world_m, true, true}));
            }
        }
        if (nd.light_index >= 0) {
            const auto& sl = asset.lights[static_cast<size_t>(nd.light_index)];
            render::LightDesc ld{};
            ld.type = to_render_light_type(sl.type);
            ld.position = world_m.transform_point(math::Vec3::zero());
            ld.direction = math::normalize(world_m.transform_vector({0.0f, 0.0f, -1.0f}));
            ld.color = sl.color;
            ld.intensity = sl.intensity;
            ld.range = sl.range;
            ld.inner_cone_rad = sl.inner_cone_rad;
            ld.outer_cone_rad = sl.outer_cone_rad;
            out.lights.push_back(scene.create_light(ld));
        }
    }

    rollback.committed = true;
    return out;
}

} // namespace astral::app
