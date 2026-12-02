#include "astral/assets/importers.hpp"

#include "gltf_helpers.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace astral::assets {

namespace {

namespace fs = std::filesystem;

struct CgltfDeleter {
    void operator()(cgltf_data* d) const noexcept {
        if (d) {
            cgltf_free(d);
        }
    }
};
using UniqueGltf = std::unique_ptr<cgltf_data, CgltfDeleter>;

struct SandboxedFileContext {
    fs::path canon_base_dir;
};

cgltf_result cgltf_deny_read_cb(const cgltf_memory_options*, const cgltf_file_options*, const char*,
                                cgltf_size*, void**) {
    return cgltf_result_io_error;
}

cgltf_result cgltf_sandboxed_read_cb(const cgltf_memory_options*,
                                     const cgltf_file_options* file_opts, const char* req_path,
                                     cgltf_size* size, void** data) {
    if (!file_opts || !file_opts->user_data || !req_path || !size || !data) {
        return cgltf_result_invalid_options;
    }
    const auto* ctx = static_cast<const SandboxedFileContext*>(file_opts->user_data);
    std::error_code ec;
    const fs::path p = detail::gltf_utf8_path(req_path);
    if (fs::is_symlink(p, ec) || !fs::is_regular_file(p, ec)) {
        return cgltf_result_file_not_found;
    }
    const fs::path canon_file = fs::canonical(p, ec);
    if (ec || !detail::gltf_path_within_root(ctx->canon_base_dir, canon_file)) {
        return cgltf_result_io_error;
    }
    std::ifstream ifs(canon_file, std::ios::binary | std::ios::ate);
    const auto sz = ifs ? ifs.tellg() : std::streampos(-1);
    if (sz < 0) {
        return cgltf_result_io_error;
    }
    const auto byte_count = static_cast<size_t>(sz);
    void* buf = std::malloc(std::max<size_t>(byte_count, 1U));
    if (!buf) {
        return cgltf_result_out_of_memory;
    }
    ifs.seekg(0);
    if (byte_count > 0U && !ifs.read(static_cast<char*>(buf), static_cast<std::streamsize>(sz))) {
        std::free(buf);
        return cgltf_result_io_error;
    }
    *size = static_cast<cgltf_size>(byte_count);
    *data = buf;
    return cgltf_result_success;
}

void cgltf_sandboxed_release_cb(const cgltf_memory_options*, const cgltf_file_options*,
                                void* data) {
    std::free(data);
}

[[nodiscard]] int32_t find_texture_index(const cgltf_data& gltf,
                                         const cgltf_texture_view& view) noexcept {
    if (!view.texture || !view.texture->image || !gltf.images) {
        return -1;
    }
    return static_cast<int32_t>(view.texture->image - gltf.images);
}

core::Result<void> import_textures(const cgltf_data& gltf, const fs::path& base_dir,
                                   SceneAssetData& out) {
    out.textures.reserve(gltf.images_count);
    for (cgltf_size i = 0U; i < gltf.images_count; ++i) {
        const cgltf_image& img = gltf.images[i];
        TextureData td{};
        td.name = img.name ? img.name : ("image_" + std::to_string(i));
        if (img.buffer_view && img.buffer_view->buffer && img.buffer_view->buffer->data) {
            const auto* base = static_cast<const uint8_t*>(img.buffer_view->buffer->data) +
                               img.buffer_view->offset;
            if (auto loaded = load_image_from_memory(
                    std::span<const uint8_t>(base, img.buffer_view->size), td.name, false, true);
                loaded.ok()) {
                td = std::move(loaded.value());
            }
        } else if (img.uri) {
            const std::string_view uri(img.uri);
            if (uri.starts_with("data:")) {
                const size_t comma = uri.find(',');
                if (comma != std::string_view::npos &&
                    uri.substr(0U, comma).find(";base64") != std::string_view::npos) {
                    if (auto bytes = detail::gltf_decode_base64(uri.substr(comma + 1U));
                        bytes.ok()) {
                        if (auto loaded =
                                load_image_from_memory(bytes.value(), td.name, false, true);
                            loaded.ok()) {
                            td = std::move(loaded.value());
                        }
                    }
                }
            } else {
                auto safe = detail::gltf_resolve_sandboxed_uri(base_dir, uri);
                if (!safe) {
                    return safe.error();
                }
                if (auto loaded =
                        load_image_from_file(detail::gltf_path_to_utf8(safe.value()), false, true);
                    loaded.ok()) {
                    td = std::move(loaded.value());
                }
            }
        }
        out.textures.push_back(std::move(td));
    }
    return core::Result<void>::success();
}

void import_materials(const cgltf_data& gltf, SceneAssetData& out) {
    out.materials.reserve(gltf.materials_count);
    for (cgltf_size i = 0U; i < gltf.materials_count; ++i) {
        const cgltf_material& gm = gltf.materials[i];
        MaterialData mat{};
        mat.name = gm.name ? gm.name : ("material_" + std::to_string(i));
        if (gm.has_pbr_metallic_roughness) {
            const auto& pbr = gm.pbr_metallic_roughness;
            mat.base_color_factor = {pbr.base_color_factor[0], pbr.base_color_factor[1],
                                     pbr.base_color_factor[2], pbr.base_color_factor[3]};
            mat.metallic_factor = pbr.metallic_factor;
            mat.roughness_factor = pbr.roughness_factor;
            mat.base_color_texture = find_texture_index(gltf, pbr.base_color_texture);
            mat.metallic_roughness_texture =
                find_texture_index(gltf, pbr.metallic_roughness_texture);
        }
        mat.normal_texture = find_texture_index(gltf, gm.normal_texture);
        mat.occlusion_texture = find_texture_index(gltf, gm.occlusion_texture);
        mat.emissive_texture = find_texture_index(gltf, gm.emissive_texture);
        mat.emissive_factor = {gm.emissive_factor[0], gm.emissive_factor[1], gm.emissive_factor[2]};
        if (gm.has_emissive_strength) {
            mat.emissive_strength = gm.emissive_strength.emissive_strength;
        }
        if (gm.has_clearcoat) {
            mat.clearcoat_factor = gm.clearcoat.clearcoat_factor;
            mat.clearcoat_roughness = gm.clearcoat.clearcoat_roughness_factor;
        }
        if (gm.has_ior) {
            mat.ior = gm.ior.ior;
        }
        mat.alpha_cutoff = gm.alpha_cutoff;
        mat.double_sided = gm.double_sided != 0;
        if (gm.alpha_mode == cgltf_alpha_mode_mask) {
            mat.alpha_mode = AlphaMode::Mask;
        } else if (gm.alpha_mode == cgltf_alpha_mode_blend) {
            mat.alpha_mode = AlphaMode::Blend;
        }
        out.materials.push_back(std::move(mat));
    }
}

void generate_primitive_normals(MeshData& mesh, uint32_t base_vertex, uint32_t vertex_count,
                                uint32_t first_index) noexcept {
    for (uint32_t vi = base_vertex; vi < base_vertex + vertex_count; ++vi) {
        mesh.vertices[vi].normal = math::Vec3::zero();
    }
    for (size_t i = first_index; i + 2U < mesh.indices.size(); i += 3U) {
        const uint32_t i0 = mesh.indices[i];
        const uint32_t i1 = mesh.indices[i + 1U];
        const uint32_t i2 = mesh.indices[i + 2U];
        const math::Vec3 e1 = mesh.vertices[i1].position - mesh.vertices[i0].position;
        const math::Vec3 e2 = mesh.vertices[i2].position - mesh.vertices[i0].position;
        const math::Vec3 fn = math::cross(e1, e2);
        mesh.vertices[i0].normal += fn;
        mesh.vertices[i1].normal += fn;
        mesh.vertices[i2].normal += fn;
    }
    for (uint32_t vi = base_vertex; vi < base_vertex + vertex_count; ++vi) {
        const math::Vec3 n = mesh.vertices[vi].normal;
        mesh.vertices[vi].normal =
            math::length_sq(n) > 1e-12f ? math::normalize(n) : math::Vec3::unit_y();
    }
}

core::Result<void> import_primitive(const cgltf_data& gltf, const cgltf_primitive& prim,
                                    MeshData& mesh, bool& needs_tangents) {
    if (prim.type != cgltf_primitive_type_triangles) {
        return core::Result<void>::success();
    }
    const cgltf_accessor* pos_acc = nullptr;
    const cgltf_accessor* norm_acc = nullptr;
    const cgltf_accessor* tan_acc = nullptr;
    const cgltf_accessor* uv_acc = nullptr;
    for (cgltf_size a = 0U; a < prim.attributes_count; ++a) {
        const auto& attr = prim.attributes[a];
        if (attr.type == cgltf_attribute_type_position) {
            pos_acc = attr.data;
        } else if (attr.type == cgltf_attribute_type_normal) {
            norm_acc = attr.data;
        } else if (attr.type == cgltf_attribute_type_tangent) {
            tan_acc = attr.data;
        } else if (attr.type == cgltf_attribute_type_texcoord && attr.index == 0) {
            uv_acc = attr.data;
        }
    }
    if (!pos_acc || pos_acc->count == 0U) {
        return core::Result<void>::success();
    }

    const auto base_vertex = static_cast<uint32_t>(mesh.vertices.size());
    const auto first_index = static_cast<uint32_t>(mesh.indices.size());
    mesh.vertices.resize(base_vertex + pos_acc->count);
    for (cgltf_size vi = 0U; vi < pos_acc->count; ++vi) {
        MeshVertex& v = mesh.vertices[base_vertex + vi];
        float tmp[4]{0, 0, 0, 1};
        if (cgltf_accessor_read_float(pos_acc, vi, tmp, 3) != 0) {
            v.position = {tmp[0], tmp[1], tmp[2]};
        }
        if (norm_acc && vi < norm_acc->count &&
            cgltf_accessor_read_float(norm_acc, vi, tmp, 3) != 0) {
            v.normal = math::normalize(math::Vec3{tmp[0], tmp[1], tmp[2]});
        }
        if (tan_acc && vi < tan_acc->count && cgltf_accessor_read_float(tan_acc, vi, tmp, 4) != 0) {
            v.tangent = {tmp[0], tmp[1], tmp[2], tmp[3]};
        } else {
            needs_tangents = true;
        }
        if (uv_acc && vi < uv_acc->count && cgltf_accessor_read_float(uv_acc, vi, tmp, 2) != 0) {
            v.uv = {tmp[0], tmp[1]};
        }
    }

    if (prim.indices) {
        mesh.indices.reserve(mesh.indices.size() + prim.indices->count);
        for (cgltf_size ii = 0U; ii < prim.indices->count; ++ii) {
            const cgltf_size idx = cgltf_accessor_read_index(prim.indices, ii);
            if (idx >= pos_acc->count) {
                return core::Error::make(core::ErrorCode::ValidationFailed,
                                         "glTF primitive index out of bounds");
            }
            mesh.indices.push_back(base_vertex + static_cast<uint32_t>(idx));
        }
    } else {
        for (cgltf_size ii = 0U; ii < pos_acc->count; ++ii) {
            mesh.indices.push_back(base_vertex + static_cast<uint32_t>(ii));
        }
    }

    if (!norm_acc) {
        generate_primitive_normals(mesh, base_vertex, static_cast<uint32_t>(pos_acc->count),
                                   first_index);
    }

    const int32_t mat_idx = (prim.material && gltf.materials)
                                ? static_cast<int32_t>(prim.material - gltf.materials)
                                : -1;
    mesh.submeshes.push_back(Submesh{
        first_index,
        static_cast<uint32_t>(mesh.indices.size()) - first_index,
        mat_idx,
        {},
    });
    return core::Result<void>::success();
}

core::Result<void> import_meshes(const cgltf_data& gltf, SceneAssetData& out) {
    out.meshes.reserve(gltf.meshes_count);
    for (cgltf_size i = 0U; i < gltf.meshes_count; ++i) {
        const cgltf_mesh& gm = gltf.meshes[i];
        MeshData mesh{};
        mesh.name = gm.name ? gm.name : ("mesh_" + std::to_string(i));
        bool needs_tangents = false;
        for (cgltf_size p = 0U; p < gm.primitives_count; ++p) {
            if (auto pr = import_primitive(gltf, gm.primitives[p], mesh, needs_tangents); !pr) {
                return pr.error();
            }
        }
        if (needs_tangents) {
            compute_mesh_tangents(mesh);
        }
        compute_mesh_bounds(mesh);
        out.meshes.push_back(std::move(mesh));
    }
    return core::Result<void>::success();
}

void import_lights_and_cameras(const cgltf_data& gltf, SceneAssetData& out) {
    for (cgltf_size i = 0U; i < gltf.lights_count; ++i) {
        const cgltf_light& gl = gltf.lights[i];
        SceneLightData ld{};
        ld.name = gl.name ? gl.name : ("light_" + std::to_string(i));
        if (gl.type == cgltf_light_type_directional) {
            ld.type = SceneLightType::Directional;
        } else if (gl.type == cgltf_light_type_spot) {
            ld.type = SceneLightType::Spot;
        } else {
            ld.type = SceneLightType::Point;
        }
        ld.color = {gl.color[0], gl.color[1], gl.color[2]};
        ld.intensity = gl.intensity;
        ld.range = gl.range;
        ld.inner_cone_rad = gl.spot_inner_cone_angle;
        ld.outer_cone_rad = gl.spot_outer_cone_angle;
        out.lights.push_back(std::move(ld));
    }
    for (cgltf_size i = 0U; i < gltf.cameras_count; ++i) {
        const cgltf_camera& gc = gltf.cameras[i];
        SceneCameraData cd{};
        cd.name = gc.name ? gc.name : ("camera_" + std::to_string(i));
        if (gc.type == cgltf_camera_type_perspective) {
            cd.fov_y_rad = gc.data.perspective.yfov;
            cd.near_plane = gc.data.perspective.znear;
            cd.far_plane = gc.data.perspective.has_zfar ? gc.data.perspective.zfar : 500.0f;
        } else {
            cd.is_orthographic = true;
            cd.near_plane = gc.data.orthographic.znear;
            cd.far_plane = gc.data.orthographic.zfar;
        }
        out.cameras.push_back(std::move(cd));
    }
}

void import_nodes(const cgltf_data& gltf, SceneAssetData& out) {
    out.nodes.reserve(gltf.nodes_count);
    for (cgltf_size i = 0U; i < gltf.nodes_count; ++i) {
        const cgltf_node& gn = gltf.nodes[i];
        SceneNodeData nd{};
        nd.name = gn.name ? gn.name : ("node_" + std::to_string(i));
        nd.parent_index =
            (gn.parent && gltf.nodes) ? static_cast<int32_t>(gn.parent - gltf.nodes) : -1;
        if (gn.has_matrix != 0) {
            nd.local_transform = detail::gltf_decompose_trs_matrix(gn.matrix);
        } else {
            if (gn.has_translation != 0) {
                nd.local_transform.position = {gn.translation[0], gn.translation[1],
                                               gn.translation[2]};
            }
            if (gn.has_rotation != 0) {
                nd.local_transform.rotation =
                    math::Quat{gn.rotation[0], gn.rotation[1], gn.rotation[2], gn.rotation[3]}
                        .normalized();
            }
            if (gn.has_scale != 0) {
                nd.local_transform.scale = {gn.scale[0], gn.scale[1], gn.scale[2]};
            }
        }
        nd.mesh_index = (gn.mesh && gltf.meshes) ? static_cast<int32_t>(gn.mesh - gltf.meshes) : -1;
        nd.light_index =
            (gn.light && gltf.lights) ? static_cast<int32_t>(gn.light - gltf.lights) : -1;
        nd.camera_index =
            (gn.camera && gltf.cameras) ? static_cast<int32_t>(gn.camera - gltf.cameras) : -1;
        out.nodes.push_back(std::move(nd));
    }
}

[[nodiscard]] core::Result<SceneAssetData>
convert_gltf(const cgltf_data& gltf, std::string_view name, const fs::path& base_dir) {
    SceneAssetData out{};
    out.name = std::string(name);
    if (auto tr = import_textures(gltf, base_dir, out); !tr) {
        return tr.error();
    }
    import_materials(gltf, out);
    if (auto mr = import_meshes(gltf, out); !mr) {
        return mr.error();
    }
    import_lights_and_cameras(gltf, out);
    import_nodes(gltf, out);
    return out;
}

} // namespace

core::Result<SceneAssetData> load_gltf_from_file(std::string_view path) {
    const fs::path file_path = detail::gltf_utf8_path(path);
    std::error_code ec;
    if (!fs::is_regular_file(file_path, ec)) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "glTF file not found: " + std::string(path));
    }
    std::ifstream ifs(file_path, std::ios::binary | std::ios::ate);
    const auto sz = ifs ? ifs.tellg() : std::streampos(-1);
    if (sz <= 0) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed reading glTF file: " + std::string(path));
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    ifs.seekg(0);
    if (!ifs.read(reinterpret_cast<char*>(bytes.data()), sz)) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed reading glTF file: " + std::string(path));
    }

    const fs::path base_dir =
        file_path.parent_path().empty() ? fs::current_path(ec) : file_path.parent_path();
    const fs::path canon_base = fs::canonical(base_dir, ec);
    if (ec) {
        return core::Error::make(core::ErrorCode::IoError, "Failed resolving glTF base directory");
    }

    SandboxedFileContext ctx{canon_base};
    cgltf_options opts{};
    opts.file.read = &cgltf_sandboxed_read_cb;
    opts.file.release = &cgltf_sandboxed_release_cb;
    opts.file.user_data = &ctx;

    cgltf_data* raw = nullptr;
    if (cgltf_parse(&opts, bytes.data(), bytes.size(), &raw) != cgltf_result_success || !raw) {
        return core::Error::make(core::ErrorCode::ParseError,
                                 "cgltf_parse failed: " + std::string(path));
    }
    UniqueGltf guard(raw);

    for (cgltf_size i = 0U; i < raw->buffers_count; ++i) {
        const char* uri = raw->buffers[i].uri;
        if (uri && !std::string_view(uri).starts_with("data:")) {
            if (auto safe = detail::gltf_resolve_sandboxed_uri(canon_base, uri); !safe) {
                return safe.error();
            }
        }
    }

    const std::string base_utf8 = detail::gltf_path_to_utf8(canon_base / file_path.filename());
    if (cgltf_load_buffers(&opts, raw, base_utf8.c_str()) != cgltf_result_success) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "cgltf_load_buffers failed: " + std::string(path));
    }
    if (cgltf_validate(raw) != cgltf_result_success) {
        return core::Error::make(core::ErrorCode::ValidationFailed,
                                 "cgltf_validate failed: " + std::string(path));
    }
    return convert_gltf(*raw, path, canon_base);
}

core::Result<SceneAssetData> load_gltf_from_memory(std::span<const uint8_t> glb_bytes,
                                                   std::string_view debug_name) {
    if (glb_bytes.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Empty glTF/GLB buffer");
    }
    cgltf_options opts{};
    opts.file.read = &cgltf_deny_read_cb;
    cgltf_data* raw = nullptr;
    if (cgltf_parse(&opts, glb_bytes.data(), glb_bytes.size(), &raw) != cgltf_result_success ||
        !raw) {
        return core::Error::make(core::ErrorCode::ParseError,
                                 "cgltf_parse failed: " + std::string(debug_name));
    }
    UniqueGltf guard(raw);
    if (cgltf_load_buffers(&opts, raw, nullptr) != cgltf_result_success) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "cgltf_load_buffers failed for in-memory GLB");
    }
    if (cgltf_validate(raw) != cgltf_result_success) {
        return core::Error::make(core::ErrorCode::ValidationFailed,
                                 "cgltf_validate failed: " + std::string(debug_name));
    }
    return convert_gltf(*raw, debug_name, {});
}

} // namespace astral::assets
