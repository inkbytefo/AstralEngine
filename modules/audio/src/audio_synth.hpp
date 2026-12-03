#pragma once

#include "astral/audio/types.hpp"
#include "astral/core/result.hpp"

#include "audio_mixer.hpp"

#include <cstdint>
#include <memory>
#include <span>

namespace astral::audio::detail {

[[nodiscard]] core::Result<std::shared_ptr<PcmClipData>>
synthesize_pcm_clip(const SynthClipDesc& desc);

[[nodiscard]] core::Result<std::shared_ptr<PcmClipData>>
decode_audio_memory(std::span<const uint8_t> encoded_bytes, uint32_t target_sample_rate);

} // namespace astral::audio::detail
