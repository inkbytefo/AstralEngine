#pragma once

#include "astral/assets/types.hpp"
#include "astral/core/result.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace astral::assets {

// Decodes PNG/JPG/TGA/BMP (-> RGBA8) or Radiance .hdr (-> RGBA32Sfloat HDRI) via stb_image (src/).
[[nodiscard]] core::Result<TextureData> load_image_from_memory(std::span<const uint8_t> bytes,
                                                               std::string_view name,
                                                               bool force_hdr = false,
                                                               bool srgb = true);
[[nodiscard]] core::Result<TextureData>
load_image_from_file(std::string_view path, bool force_hdr = false, bool srgb = true);

// Imports glTF 2.0 / GLB scenes (meshes, tangents, PBR+clearcoat materials, hierarchy, lights,
// cameras, textures) privately via cgltf in src/ (ADR-010).
[[nodiscard]] core::Result<SceneAssetData> load_gltf_from_file(std::string_view path);
[[nodiscard]] core::Result<SceneAssetData> load_gltf_from_memory(std::span<const uint8_t> glb_bytes,
                                                                 std::string_view debug_name);

void compute_mesh_bounds(MeshData& mesh) noexcept;
void compute_mesh_tangents(MeshData& mesh) noexcept;

// Procedural UV+tangent-mapped geometry helpers for showcase scenes, tests, and gameplay.
[[nodiscard]] MeshData make_box_mesh(math::Vec3 half_extents = {0.5f, 0.5f, 0.5f},
                                     std::string_view name = "Box");
[[nodiscard]] MeshData make_sphere_mesh(float radius = 0.5f, uint32_t segments = 32U,
                                        uint32_t rings = 16U, std::string_view name = "Sphere");
[[nodiscard]] MeshData make_plane_mesh(float width = 1.0f, float depth = 1.0f,
                                       std::string_view name = "Plane");
[[nodiscard]] MeshData make_cylinder_mesh(float radius = 0.5f, float height = 1.0f,
                                          uint32_t segments = 24U,
                                          std::string_view name = "Cylinder");

} // namespace astral::assets
