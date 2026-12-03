#pragma once

#include "astral/core/handle.hpp"
#include "astral/core/math.hpp"
#include "astral/core/result.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace astral::rhi {

// Strongly typed 64-bit generational handles (zero Vulkan types in public headers — ADR-006).
struct BufferTag {};
struct TextureTag {};
struct SamplerTag {};
struct PipelineTag {};
struct QueryPoolTag {};
struct SwapchainTag {};

using BufferHandle = core::Handle<BufferTag>;
using TextureHandle = core::Handle<TextureTag>;
using SamplerHandle = core::Handle<SamplerTag>;
using PipelineHandle = core::Handle<PipelineTag>;
using QueryPoolHandle = core::Handle<QueryPoolTag>;
using SwapchainHandle = core::Handle<SwapchainTag>;

constexpr uint32_t kInvalidBindlessIndex = 0xFFFFFFFFU;
constexpr uint32_t kMaxPushConstantBytes = 128U;
constexpr uint32_t kFramesInFlight = 2U;

struct SyncToken {
    uint64_t value = 0U;
    [[nodiscard]] constexpr bool is_valid() const noexcept { return value != 0U; }
    [[nodiscard]] constexpr bool operator==(const SyncToken&) const noexcept = default;
};

enum class BackendType : uint8_t {
    Vulkan = 0,
    Null,
};

enum class QueueType : uint8_t {
    Graphics = 0,
    Compute,
    Transfer,
};

enum class Format : uint8_t {
    Undefined = 0,
    R8Unorm,
    RG8Unorm,
    RGBA8Unorm,
    RGBA8Srgb,
    BGRA8Unorm,
    BGRA8Srgb,
    R16Sfloat,
    RG16Sfloat,
    RGBA16Sfloat,
    R32Sfloat,
    RG32Sfloat,
    RGB32Sfloat,
    RGBA32Sfloat,
    RGB10A2Unorm,
    D32Sfloat,
    D32SfloatS8Uint,
    BC7Unorm,
    BC7Srgb,
};

[[nodiscard]] constexpr bool is_depth_format(Format fmt) noexcept {
    return fmt == Format::D32Sfloat || fmt == Format::D32SfloatS8Uint;
}

[[nodiscard]] constexpr uint32_t format_bytes_per_pixel(Format fmt) noexcept {
    switch (fmt) {
    case Format::R8Unorm:
        return 1U;
    case Format::RG8Unorm:
    case Format::R16Sfloat:
        return 2U;
    case Format::RGBA8Unorm:
    case Format::RGBA8Srgb:
    case Format::BGRA8Unorm:
    case Format::BGRA8Srgb:
    case Format::RG16Sfloat:
    case Format::R32Sfloat:
    case Format::RGB10A2Unorm:
    case Format::D32Sfloat:
        return 4U;
    case Format::D32SfloatS8Uint:
        return 5U;
    case Format::RGBA16Sfloat:
    case Format::RG32Sfloat:
        return 8U;
    case Format::RGB32Sfloat:
        return 12U;
    case Format::RGBA32Sfloat:
        return 16U;
    default:
        return 0U;
    }
}

enum class BufferUsage : uint32_t {
    None = 0U,
    Vertex = 1U << 0U,
    Index = 1U << 1U,
    Uniform = 1U << 2U,
    Storage = 1U << 3U,
    Indirect = 1U << 4U,
    TransferSrc = 1U << 5U,
    TransferDst = 1U << 6U,
    ShaderDeviceAddress = 1U << 7U,
};

[[nodiscard]] constexpr BufferUsage operator|(BufferUsage a, BufferUsage b) noexcept {
    return static_cast<BufferUsage>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
[[nodiscard]] constexpr bool has_flag(BufferUsage v, BufferUsage f) noexcept {
    return (static_cast<uint32_t>(v) & static_cast<uint32_t>(f)) != 0U;
}

enum class MemoryUsage : uint8_t {
    GpuOnly = 0,
    CpuToGpu,
    GpuToCpu,
};

enum class TextureUsage : uint32_t {
    None = 0U,
    Sampled = 1U << 0U,
    Storage = 1U << 1U,
    ColorAttachment = 1U << 2U,
    DepthStencilAttachment = 1U << 3U,
    TransferSrc = 1U << 4U,
    TransferDst = 1U << 5U,
};

[[nodiscard]] constexpr TextureUsage operator|(TextureUsage a, TextureUsage b) noexcept {
    return static_cast<TextureUsage>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
[[nodiscard]] constexpr bool has_flag(TextureUsage v, TextureUsage f) noexcept {
    return (static_cast<uint32_t>(v) & static_cast<uint32_t>(f)) != 0U;
}

enum class TextureDimension : uint8_t {
    Tex2D = 0,
    Tex2DArray,
    TexCube,
    Tex3D,
};

enum class Filter : uint8_t {
    Nearest = 0,
    Linear,
};

enum class AddressMode : uint8_t {
    Repeat = 0,
    MirroredRepeat,
    ClampToEdge,
    ClampToBorder,
};

enum class CompareOp : uint8_t {
    Never = 0,
    Less,
    Equal,
    LessOrEqual,
    Greater,
    NotEqual,
    GreaterOrEqual,
    Always,
};

enum class ShaderStage : uint32_t {
    None = 0U,
    Vertex = 1U << 0U,
    Fragment = 1U << 1U,
    Compute = 1U << 2U,
    AllGraphics = Vertex | Fragment,
    All = Vertex | Fragment | Compute,
};

[[nodiscard]] constexpr ShaderStage operator|(ShaderStage a, ShaderStage b) noexcept {
    return static_cast<ShaderStage>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
[[nodiscard]] constexpr bool has_flag(ShaderStage v, ShaderStage f) noexcept {
    return (static_cast<uint32_t>(v) & static_cast<uint32_t>(f)) != 0U;
}

enum class CullMode : uint8_t { None = 0, Front, Back };
enum class FrontFace : uint8_t { CounterClockwise = 0, Clockwise };
enum class PrimitiveTopology : uint8_t { TriangleList = 0, LineList, PointList };
enum class BlendMode : uint8_t { Opaque = 0, AlphaBlend, Additive };
enum class LoadOp : uint8_t { Load = 0, Clear, DontCare };
enum class StoreOp : uint8_t { Store = 0, DontCare };

// Synchronization2 unified barrier flags (ADR-006).
enum class BarrierSync : uint32_t {
    None = 0U,
    AllCommands = 1U << 0U,
    DrawIndirect = 1U << 1U,
    VertexInput = 1U << 2U,
    VertexShader = 1U << 3U,
    FragmentShader = 1U << 4U,
    EarlyFragmentTests = 1U << 5U,
    LateFragmentTests = 1U << 6U,
    ColorAttachmentOutput = 1U << 7U,
    ComputeShader = 1U << 8U,
    Transfer = 1U << 9U,
    Host = 1U << 10U,
};

[[nodiscard]] constexpr BarrierSync operator|(BarrierSync a, BarrierSync b) noexcept {
    return static_cast<BarrierSync>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
[[nodiscard]] constexpr bool has_flag(BarrierSync v, BarrierSync f) noexcept {
    return (static_cast<uint32_t>(v) & static_cast<uint32_t>(f)) != 0U;
}

enum class BarrierAccess : uint32_t {
    None = 0U,
    IndirectRead = 1U << 0U,
    IndexRead = 1U << 1U,
    VertexRead = 1U << 2U,
    UniformRead = 1U << 3U,
    ShaderRead = 1U << 4U,
    ShaderWrite = 1U << 5U,
    ColorAttachmentRead = 1U << 6U,
    ColorAttachmentWrite = 1U << 7U,
    DepthStencilRead = 1U << 8U,
    DepthStencilWrite = 1U << 9U,
    TransferRead = 1U << 10U,
    TransferWrite = 1U << 11U,
    HostRead = 1U << 12U,
    HostWrite = 1U << 13U,
    MemoryRead = 1U << 14U,
    MemoryWrite = 1U << 15U,
};

[[nodiscard]] constexpr BarrierAccess operator|(BarrierAccess a, BarrierAccess b) noexcept {
    return static_cast<BarrierAccess>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
[[nodiscard]] constexpr bool has_flag(BarrierAccess v, BarrierAccess f) noexcept {
    return (static_cast<uint32_t>(v) & static_cast<uint32_t>(f)) != 0U;
}

enum class BarrierLayout : uint8_t {
    Undefined = 0,
    General,
    ColorAttachment,
    DepthStencilAttachment,
    DepthStencilReadOnly,
    ShaderReadOnly,
    TransferSrc,
    TransferDst,
    PresentSrc,
};

struct BufferDesc {
    uint64_t size = 0U;
    BufferUsage usage = BufferUsage::None;
    MemoryUsage memory = MemoryUsage::GpuOnly;
    bool persistent_map = false;
    std::string debug_name;
};

struct TextureDesc {
    uint32_t width = 1U;
    uint32_t height = 1U;
    uint32_t depth = 1U;
    uint32_t mip_levels = 1U;
    uint32_t array_layers = 1U;
    Format format = Format::RGBA8Unorm;
    TextureDimension dimension = TextureDimension::Tex2D;
    TextureUsage usage = TextureUsage::Sampled;
    std::string debug_name;
};

struct SamplerDesc {
    Filter min_filter = Filter::Linear;
    Filter mag_filter = Filter::Linear;
    Filter mip_filter = Filter::Linear;
    AddressMode address_u = AddressMode::Repeat;
    AddressMode address_v = AddressMode::Repeat;
    AddressMode address_w = AddressMode::Repeat;
    float max_anisotropy = 1.0f;
    float min_lod = 0.0f;
    float max_lod = 16.0f;
    bool compare_enable = false;
    CompareOp compare_op = CompareOp::GreaterOrEqual;
    std::string debug_name;
};

struct VertexBinding {
    uint32_t binding = 0U;
    uint32_t stride = 0U;
    bool per_instance = false;
};

struct VertexAttribute {
    uint32_t location = 0U;
    uint32_t binding = 0U;
    Format format = Format::RGB32Sfloat;
    uint32_t offset = 0U;
};

struct GraphicsPipelineDesc {
    std::span<const uint32_t> vertex_spirv;
    std::span<const uint32_t> fragment_spirv;
    std::string_view vertex_entry = "main";
    std::string_view fragment_entry = "main";
    std::vector<VertexBinding> vertex_bindings;
    std::vector<VertexAttribute> vertex_attributes;
    std::vector<Format> color_formats;
    Format depth_format = Format::Undefined;
    PrimitiveTopology topology = PrimitiveTopology::TriangleList;
    CullMode cull_mode = CullMode::Back;
    FrontFace front_face = FrontFace::CounterClockwise;
    BlendMode blend_mode = BlendMode::Opaque;
    bool depth_test = true;
    bool depth_write = true;
    CompareOp depth_compare = CompareOp::GreaterOrEqual; // Reverse-Z default (ADR-002).
    uint32_t push_constant_size = 0U;
    std::string debug_name;
};

struct ComputePipelineDesc {
    std::span<const uint32_t> compute_spirv;
    std::string_view entry = "main";
    uint32_t push_constant_size = 0U;
    std::string debug_name;
};

struct ColorAttachmentDesc {
    TextureHandle texture;
    LoadOp load_op = LoadOp::Clear;
    StoreOp store_op = StoreOp::Store;
    math::Vec4 clear_color{0.0f, 0.0f, 0.0f, 1.0f};
    uint32_t mip_level = 0U;
    uint32_t array_layer = 0U;
};

struct DepthAttachmentDesc {
    TextureHandle texture;
    LoadOp load_op = LoadOp::Clear;
    StoreOp store_op = StoreOp::Store;
    float clear_depth = 0.0f; // Reverse-Z far = 0.0
    uint32_t clear_stencil = 0U;
    bool read_only = false;
};

struct RenderingInfo {
    uint32_t width = 0U;
    uint32_t height = 0U;
    std::vector<ColorAttachmentDesc> color_attachments;
    DepthAttachmentDesc depth_attachment;
};

struct BufferBarrier {
    BufferHandle buffer;
    BarrierSync src_sync = BarrierSync::None;
    BarrierAccess src_access = BarrierAccess::None;
    BarrierSync dst_sync = BarrierSync::None;
    BarrierAccess dst_access = BarrierAccess::None;
    uint64_t offset = 0U;
    uint64_t size = 0U; // 0 = whole buffer
};

struct TextureBarrier {
    TextureHandle texture;
    BarrierSync src_sync = BarrierSync::None;
    BarrierAccess src_access = BarrierAccess::None;
    BarrierSync dst_sync = BarrierSync::None;
    BarrierAccess dst_access = BarrierAccess::None;
    BarrierLayout old_layout = BarrierLayout::Undefined;
    BarrierLayout new_layout = BarrierLayout::Undefined;
    uint32_t base_mip = 0U;
    uint32_t mip_count = 0U; // 0 = remaining mips
    uint32_t base_layer = 0U;
    uint32_t layer_count = 0U; // 0 = remaining layers
};

struct Viewport {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float min_depth = 0.0f;
    float max_depth = 1.0f;
};

struct Scissor {
    int32_t x = 0;
    int32_t y = 0;
    uint32_t width = 0U;
    uint32_t height = 0U;
};

struct BufferTextureCopy {
    uint64_t buffer_offset = 0U;
    uint32_t width = 0U;
    uint32_t height = 0U;
    uint32_t depth = 1U;
    uint32_t mip_level = 0U;
    uint32_t array_layer = 0U;
};

struct DeviceDesc {
    BackendType backend = BackendType::Vulkan;
    bool enable_validation = true;
    bool headless = true;
    std::vector<std::string> required_instance_extensions;
    std::string app_name = "AstralEngine v4";
    std::string pipeline_cache_path;
    uint64_t staging_ring_bytes = 16U * 1024U * 1024U;
};

struct DeviceCapabilities {
    std::string device_name;
    uint32_t max_bindless_sampled_images = 0U;
    uint32_t max_bindless_storage_images = 0U;
    uint32_t max_bindless_storage_buffers = 0U;
    uint32_t max_bindless_samplers = 0U;
    uint32_t max_push_constant_bytes = 0U;
    float timestamp_period_ns = 1.0f;
    bool has_async_compute = false;
    bool has_dedicated_transfer = false;
    bool is_uma = false;
    bool supports_bda = false;
    bool validation_active = false;
};

struct VramBudget {
    uint64_t usage_bytes = 0U;
    uint64_t budget_bytes = 0U;
};

using SurfaceFactoryFn = std::function<core::Result<uint64_t>(void* vk_instance)>;

} // namespace astral::rhi
