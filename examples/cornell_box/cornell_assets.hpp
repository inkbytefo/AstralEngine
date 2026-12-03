#pragma once

#include "astral/core/result.hpp"
#include "astral/render/render_scene.hpp"

#include <cstdint>
#include <vector>

namespace astral::cornell {

// Synthesizes a valid self-contained glTF 2.0 GLB (brushed-gold octahedral sculpture with
// KHR_materials_clearcoat) so Cornell Box exercises the full cgltf -> AssetBridge -> PBR pipeline.
[[nodiscard]] std::vector<uint8_t> build_gold_sculpture_glb();

// Synthesizes a smooth 64x32 Radiance .hdr (RGBE) soft studio environment dome so Cornell Box
// exercises the full stb_image HDRI float loader -> GPU IBLPrefilterPass pipeline.
[[nodiscard]] std::vector<uint8_t> build_studio_hdri_bytes();

// Populates the classic photoreal Cornell Box scene (red/green/white walls, overhead emissive
// panel, shadow-casting spot light, bounce fills, tall ivory box, clearcoat blue lacquered box,
// mirror-polished chrome sphere, and glTF 2.0 brushed-gold sculpture).
[[nodiscard]] core::Result<void> populate_cornell_box_scene(render::RenderScene& scene);

} // namespace astral::cornell
