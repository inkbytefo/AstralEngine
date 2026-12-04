#include "astral/core/reflect.hpp"

#include "editor_internal.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

namespace astral::editor::detail {

namespace {

[[nodiscard]] uint64_t property_merge_key(std::string_view comp, std::string_view field) noexcept {
    const uint64_t h1 = core::fnv1a_64(comp);
    const uint64_t h2 = core::fnv1a_64(field);
    return (h1 ^ (h2 + 0x9E3779B97F4A7C15ULL + (h1 << 6U) + (h1 >> 2U))) | 1ULL;
}

[[nodiscard]] bool read_json_floats(const core::JsonValue& val, const char* const* keys, float* out,
                                    size_t count) noexcept {
    if (val.is_array()) {
        const auto* arr = val.as_array();
        if (!arr || arr->size() < count) {
            return false;
        }
        for (size_t i = 0U; i < count; ++i) {
            out[i] = (*arr)[i].is_number() ? static_cast<float>((*arr)[i].as_double()) : 0.0f;
        }
        return true;
    }
    if (val.is_object()) {
        for (size_t i = 0U; i < count; ++i) {
            const auto* fv = val.find(keys[i]);
            out[i] = (fv && fv->is_number()) ? static_cast<float>(fv->as_double()) : 0.0f;
        }
        return true;
    }
    return false;
}

[[nodiscard]] core::JsonValue floats_to_json_array(const float* src, size_t count) {
    core::JsonValue::Array arr;
    arr.reserve(count);
    for (size_t i = 0U; i < count; ++i) {
        arr.emplace_back(static_cast<double>(src[i]));
    }
    return core::JsonValue(std::move(arr));
}

void dispatch_property_edit(editor_core::EditorDocument* doc, const editor_core::PropertyNode& node,
                            core::JsonValue value, UiInteractionState& ui) {
    if (!doc) {
        return;
    }
    const uint64_t key = property_merge_key(node.component_name, node.field_path);
    if (auto r = doc->set_property_on_selection(node.component_name, node.field_path,
                                                std::move(value), key);
        !r) {
        ui.inspector_error = r.error().message;
    } else {
        ui.inspector_error.clear();
    }
}

template <typename T>
[[nodiscard]] bool extract_int_bounds(const core::FieldAttr& attr, T& out_lo, T& out_hi) noexcept {
    if (!core::has_flag(attr.flags, core::FieldAttrFlags::HasRange) ||
        !std::isfinite(attr.min_value) || !std::isfinite(attr.max_value) ||
        attr.min_value > attr.max_value) {
        return false;
    }
    const double lo_d = std::ceil(attr.min_value);
    const double hi_d = std::floor(attr.max_value);
    if constexpr (std::is_same_v<T, int32_t>) {
        constexpr double kMin = -2147483648.0;
        constexpr double kMax = 2147483647.0;
        if (lo_d > kMax || hi_d < kMin) {
            return false;
        }
        out_lo = lo_d <= kMin ? std::numeric_limits<int32_t>::min() : static_cast<int32_t>(lo_d);
        out_hi = hi_d >= kMax ? std::numeric_limits<int32_t>::max() : static_cast<int32_t>(hi_d);
    } else if constexpr (std::is_same_v<T, uint32_t>) {
        constexpr double kMax = 4294967295.0;
        if (lo_d > kMax || hi_d < 0.0) {
            return false;
        }
        out_lo = lo_d <= 0.0 ? 0U : static_cast<uint32_t>(lo_d);
        out_hi = hi_d >= kMax ? std::numeric_limits<uint32_t>::max() : static_cast<uint32_t>(hi_d);
    } else if constexpr (std::is_same_v<T, int64_t>) {
        constexpr double kMin = -9223372036854775808.0;
        constexpr double kMaxExcl = 9223372036854775808.0;
        if (lo_d >= kMaxExcl || hi_d < kMin) {
            return false;
        }
        out_lo = lo_d <= kMin ? std::numeric_limits<int64_t>::min() : static_cast<int64_t>(lo_d);
        out_hi =
            hi_d >= kMaxExcl ? std::numeric_limits<int64_t>::max() : static_cast<int64_t>(hi_d);
    } else {
        constexpr double kMaxExcl = 18446744073709551616.0;
        if (lo_d >= kMaxExcl || hi_d < 0.0) {
            return false;
        }
        out_lo = lo_d <= 0.0 ? 0ULL : static_cast<uint64_t>(lo_d);
        out_hi =
            hi_d >= kMaxExcl ? std::numeric_limits<uint64_t>::max() : static_cast<uint64_t>(hi_d);
    }
    return out_lo <= out_hi;
}

void draw_float_scalar_widget(const editor_core::PropertyNode& node,
                              editor_core::EditorDocument* doc, UiInteractionState& ui) {
    const std::string lbl = node.mixed ? (node.label + " (mixed)") : node.label;
    const bool has_range = core::has_flag(node.attr.flags, core::FieldAttrFlags::HasRange) &&
                           std::isfinite(node.attr.min_value) &&
                           std::isfinite(node.attr.max_value) &&
                           node.attr.min_value <= node.attr.max_value;
    if (node.kind == core::FieldKind::Bool) {
        bool v = node.value.is_bool() ? node.value.as_bool() : false;
        if (ImGui::Checkbox(lbl.c_str(), &v)) {
            dispatch_property_edit(doc, node, core::JsonValue(v), ui);
        }
    } else if (node.kind == core::FieldKind::Float) {
        float v = node.value.is_number() ? static_cast<float>(node.value.as_double()) : 0.0f;
        const double max_f = static_cast<double>(std::numeric_limits<float>::max());
        bool edited = false;
        if (has_range) {
            const float lo = static_cast<float>(std::clamp(node.attr.min_value, -max_f, max_f));
            const float hi = static_cast<float>(std::clamp(node.attr.max_value, -max_f, max_f));
            edited = (static_cast<double>(hi) - static_cast<double>(lo) <= 1e30)
                         ? ImGui::SliderFloat(lbl.c_str(), &v, lo, hi, "%.3f",
                                              ImGuiSliderFlags_AlwaysClamp)
                         : ImGui::DragFloat(lbl.c_str(), &v, 0.05f, lo, hi);
            if (edited) {
                v = std::clamp(v, lo, hi);
            }
        } else {
            edited = ImGui::DragFloat(lbl.c_str(), &v, 0.05f);
        }
        if (edited) {
            dispatch_property_edit(doc, node, core::JsonValue(static_cast<double>(v)), ui);
        }
    } else if (node.kind == core::FieldKind::Double) {
        double v = node.value.is_number() ? node.value.as_double() : 0.0;
        bool edited = false;
        if (has_range) {
            const double lo = node.attr.min_value;
            const double hi = node.attr.max_value;
            edited =
                (hi - lo <= 1e150)
                    ? ImGui::SliderScalar(lbl.c_str(), ImGuiDataType_Double, &v, &lo, &hi, "%.6g",
                                          ImGuiSliderFlags_AlwaysClamp)
                    : ImGui::DragScalar(lbl.c_str(), ImGuiDataType_Double, &v, 0.05f, &lo, &hi);
            if (edited) {
                v = std::clamp(v, lo, hi);
            }
        } else {
            edited = ImGui::DragScalar(lbl.c_str(), ImGuiDataType_Double, &v, 0.05f);
        }
        if (edited) {
            dispatch_property_edit(doc, node, core::JsonValue(v), ui);
        }
    }
}

template <typename T>
[[nodiscard]] bool draw_bounded_int_scalar(const char* lbl, ImGuiDataType dtype, T& v,
                                           const core::FieldAttr& attr, bool use_drag) {
    T lo{};
    T hi{};
    const bool ranged = extract_int_bounds(attr, lo, hi);
    bool use_slider = false;
    if (ranged) {
        if constexpr (sizeof(T) == 4U) {
            const uint32_t span = static_cast<uint32_t>(hi) - static_cast<uint32_t>(lo);
            use_slider = span <= static_cast<uint32_t>(std::numeric_limits<int32_t>::max()) / 2U;
        } else {
            const uint64_t span = static_cast<uint64_t>(hi) - static_cast<uint64_t>(lo);
            use_slider = span <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) / 2ULL;
        }
    }
    const bool edited = use_slider ? ImGui::SliderScalar(lbl, dtype, &v, &lo, &hi, nullptr,
                                                         ImGuiSliderFlags_AlwaysClamp)
                                   : (use_drag ? ImGui::DragScalar(lbl, dtype, &v, 1.0f)
                                               : ImGui::InputScalar(lbl, dtype, &v));
    if (edited && ranged) {
        v = std::clamp(v, lo, hi);
    }
    return edited;
}

void draw_int_scalar_widget(const editor_core::PropertyNode& node, editor_core::EditorDocument* doc,
                            UiInteractionState& ui) {
    const std::string lbl = node.mixed ? (node.label + " (mixed)") : node.label;
    if (node.kind == core::FieldKind::Int32) {
        int32_t v = node.value.is_int() ? static_cast<int32_t>(node.value.as_int()) : 0;
        if (draw_bounded_int_scalar(lbl.c_str(), ImGuiDataType_S32, v, node.attr, true)) {
            dispatch_property_edit(doc, node, core::JsonValue(static_cast<int64_t>(v)), ui);
        }
    } else if (node.kind == core::FieldKind::UInt32) {
        uint32_t v = node.value.is_int() && node.value.as_int() >= 0
                         ? static_cast<uint32_t>(node.value.as_int())
                         : 0U;
        if (draw_bounded_int_scalar(lbl.c_str(), ImGuiDataType_U32, v, node.attr, true)) {
            dispatch_property_edit(doc, node, core::JsonValue(static_cast<int64_t>(v)), ui);
        }
    } else if (node.kind == core::FieldKind::Int64) {
        int64_t v = node.value.is_int() ? node.value.as_int() : 0;
        if (draw_bounded_int_scalar(lbl.c_str(), ImGuiDataType_S64, v, node.attr, false)) {
            dispatch_property_edit(doc, node, core::JsonValue(v), ui);
        }
    } else if (node.kind == core::FieldKind::UInt64) {
        uint64_t v = 0U;
        if (node.value.is_int() && node.value.as_int() >= 0) {
            v = static_cast<uint64_t>(node.value.as_int());
        } else if (node.value.is_string()) {
            const std::string_view s = node.value.as_string();
            (void)std::from_chars(s.data(), s.data() + s.size(), v);
        }
        if (draw_bounded_int_scalar(lbl.c_str(), ImGuiDataType_U64, v, node.attr, false)) {
            core::JsonValue jv = v <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max())
                                     ? core::JsonValue(static_cast<int64_t>(v))
                                     : core::JsonValue(std::to_string(v));
            dispatch_property_edit(doc, node, std::move(jv), ui);
        }
    }
}

void draw_text_and_enum_widget(const editor_core::PropertyNode& node,
                               editor_core::EditorDocument* doc, UiInteractionState& ui) {
    const std::string lbl = node.mixed ? (node.label + " (mixed)") : node.label;
    if (node.kind == core::FieldKind::Enum && !node.enum_names.empty()) {
        const std::string cur =
            node.value.is_string() ? std::string(node.value.as_string()) : std::string{};
        const char* preview = node.mixed ? "<mixed>" : (cur.empty() ? "<unset>" : cur.c_str());
        if (ImGui::BeginCombo(lbl.c_str(), preview)) {
            for (const std::string& name : node.enum_names) {
                const bool sel = (!node.mixed && cur == name);
                if (ImGui::Selectable(name.c_str(), sel)) {
                    dispatch_property_edit(doc, node, core::JsonValue(name), ui);
                }
            }
            ImGui::EndCombo();
        }
        return;
    }

    char buf[256]{};
    if (!node.mixed && node.value.is_string()) {
        const std::string_view s = node.value.as_string();
        const size_t n = std::min(s.size(), sizeof(buf) - 1U);
        std::memcpy(buf, s.data(), n);
    }
    if (ImGui::InputText(lbl.c_str(), buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue)) {
        dispatch_property_edit(doc, node, core::JsonValue(std::string(buf)), ui);
    }
}

void draw_vector_widget(const editor_core::PropertyNode& node, editor_core::EditorDocument* doc,
                        UiInteractionState& ui) {
    const std::string lbl = node.mixed ? (node.label + " (mixed)") : node.label;
    static constexpr const char* kXyzw[4] = {"x", "y", "z", "w"};
    static constexpr const char* kRgba[4] = {"r", "g", "b", "a"};
    const bool is_color = (node.kind == core::FieldKind::Color) ||
                          core::has_flag(node.attr.flags, core::FieldAttrFlags::Color);

    float v[4]{0.0f, 0.0f, 0.0f, 1.0f};
    const size_t count = (node.kind == core::FieldKind::Vec2)
                             ? 2U
                             : ((node.kind == core::FieldKind::Vec3) ? 3U : 4U);
    (void)read_json_floats(node.value, is_color ? kRgba : kXyzw, v, count);

    bool edited = false;
    if (is_color && count == 4U) {
        edited = ImGui::ColorEdit4(lbl.c_str(), v);
    } else if (is_color && count == 3U) {
        edited = ImGui::ColorEdit3(lbl.c_str(), v);
    } else if (count == 2U) {
        edited = ImGui::DragFloat2(lbl.c_str(), v, 0.05f);
    } else if (count == 3U) {
        edited = ImGui::DragFloat3(lbl.c_str(), v, 0.05f);
    } else {
        edited = ImGui::DragFloat4(lbl.c_str(), v, 0.02f);
    }
    if (edited) {
        dispatch_property_edit(doc, node, floats_to_json_array(v, count), ui);
    }
}

void draw_dom_node(const editor_core::InspectorDom& dom, uint32_t node_id,
                   editor_core::EditorDocument* doc, bool read_only, UiInteractionState& ui) {
    if (node_id >= dom.nodes.size()) {
        return;
    }
    const editor_core::PropertyNode& node = dom.nodes[node_id];
    ImGui::PushID(static_cast<int>(node.id));

    if (node.is_component) {
        if (ImGui::CollapsingHeader(node.label.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            for (const uint32_t cid : node.children) {
                draw_dom_node(dom, cid, doc, read_only, ui);
            }
        }
        ImGui::PopID();
        return;
    }

    if (node.is_container) {
        if (ImGui::TreeNodeEx(node.label.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            for (const uint32_t cid : node.children) {
                draw_dom_node(dom, cid, doc, read_only, ui);
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
        return;
    }

    const bool disabled =
        read_only || core::has_flag(node.attr.flags, core::FieldAttrFlags::ReadOnly);
    ImGui::BeginDisabled(disabled);
    switch (node.kind) {
    case core::FieldKind::Bool:
    case core::FieldKind::Float:
    case core::FieldKind::Double:
        draw_float_scalar_widget(node, doc, ui);
        break;
    case core::FieldKind::Int32:
    case core::FieldKind::UInt32:
    case core::FieldKind::Int64:
    case core::FieldKind::UInt64:
        draw_int_scalar_widget(node, doc, ui);
        break;
    case core::FieldKind::String:
    case core::FieldKind::AssetId:
    case core::FieldKind::Enum:
        draw_text_and_enum_widget(node, doc, ui);
        break;
    case core::FieldKind::Vec2:
    case core::FieldKind::Vec3:
    case core::FieldKind::Vec4:
    case core::FieldKind::Quat:
    case core::FieldKind::Color:
        draw_vector_widget(node, doc, ui);
        break;
    case core::FieldKind::Transform:
    case core::FieldKind::Struct:
        break;
    }
    ImGui::EndDisabled();
    ImGui::PopID();
}

} // namespace

void draw_inspector_panel(editor_core::EditorSession& session, EditorPanelFlags& panels,
                          UiInteractionState& ui) {
    if (!panels.inspector) {
        return;
    }
    if (ImGui::Begin("Inspector", &panels.inspector)) {
        const bool in_pie = session.pie().is_active();
        auto* doc = session.active_document();
        const world::World* world = session.active_world();
        if (!doc || !world) {
            ImGui::TextDisabled("No active document.");
            ImGui::End();
            return;
        }
        if (doc->selection().empty()) {
            ImGui::TextDisabled("Select an entity to inspect reflected properties.");
            ImGui::End();
            return;
        }

        if (in_pie) {
            ui.cached_dom =
                editor_core::build_inspector_dom(*world, session.registry(), doc->selection(), 0U);
        } else {
            (void)doc->refresh_inspector(ui.cached_dom);
        }

        ImGui::Text("Selection: %zu entit%s", ui.cached_dom.selection.size(),
                    ui.cached_dom.selection.size() == 1U ? "y" : "ies");
        if (!ui.inspector_error.empty()) {
            ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "%s", ui.inspector_error.c_str());
        }
        ImGui::Separator();

        for (const editor_core::PropertyNode& n : ui.cached_dom.nodes) {
            if (n.parent_id == editor_core::kInvalidNodeId) {
                draw_dom_node(ui.cached_dom, n.id, in_pie ? nullptr : doc, in_pie, ui);
            }
        }
    }
    ImGui::End();
}

} // namespace astral::editor::detail
