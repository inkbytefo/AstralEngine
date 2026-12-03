#include "astral/render/image_io.hpp"

#include "app_rpc.hpp"

#include <cmath>
#include <string>

namespace astral::app::detail {

namespace {

[[nodiscard]] core::JsonValue
make_schema(std::initializer_list<std::pair<const char*, const char*>> props,
            std::initializer_list<const char*> req = {}) {
    core::JsonValue::Object p_obj;
    for (const auto& [k, t] : props) {
        core::JsonValue::Object f;
        f.emplace("type", core::JsonValue(t));
        p_obj.emplace(k, core::JsonValue(std::move(f)));
    }
    core::JsonValue::Object schema;
    schema.emplace("type", core::JsonValue("object"));
    schema.emplace("properties", core::JsonValue(std::move(p_obj)));
    if (req.size() > 0U) {
        core::JsonValue::Array req_arr;
        for (const char* r : req) {
            req_arr.emplace_back(r);
        }
        schema.emplace("required", core::JsonValue(std::move(req_arr)));
    }
    return core::JsonValue(std::move(schema));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_list_passes(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.render_graph) {
        return RpcError::make(RpcErrorCode::kNotReady, "RenderGraph is not enabled");
    }
    core::JsonValue::Array arr;
    for (const auto& t : hooks.render_graph->last_stats().pass_timings) {
        core::JsonValue::Object o;
        o.emplace("name", core::JsonValue(t.name));
        o.emplace("gpu_ms", core::JsonValue(t.gpu_ms));
        o.emplace("culled", core::JsonValue(t.culled));
        arr.emplace_back(std::move(o));
    }
    core::JsonValue::Object out;
    out.emplace("passes", core::JsonValue(std::move(arr)));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_get_stats(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.render_graph || !hooks.rhi) {
        return RpcError::make(RpcErrorCode::kNotReady, "GPU renderer is not enabled");
    }
    const auto& st = hooks.render_graph->last_stats();
    core::JsonValue::Object out;
    out.emplace("total_passes", core::JsonValue(st.total_passes));
    out.emplace("executed_passes", core::JsonValue(st.executed_passes));
    out.emplace("culled_passes", core::JsonValue(st.culled_passes));
    out.emplace("barrier_count", core::JsonValue(st.barrier_count));
    out.emplace("transient_textures_allocated", core::JsonValue(st.transient_textures_allocated));
    out.emplace("transient_textures_reused", core::JsonValue(st.transient_textures_reused));
    out.emplace("arena_used_bytes", core::JsonValue(static_cast<int64_t>(st.arena_used_bytes)));
    out.emplace("validation_errors", core::JsonValue(hooks.rhi->validation_error_count()));
    out.emplace("validation_warnings", core::JsonValue(hooks.rhi->validation_warning_count()));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_screenshot(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.capture_screenshot || !hooks.rhi || !hooks.render_graph) {
        return RpcError::make(RpcErrorCode::kNotReady, "GPU renderer is not enabled");
    }
    const auto* path_v = params.find("path");
    if (!path_v || !path_v->is_string() || path_v->as_string().empty()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "Missing non-empty 'path' string");
    }
    std::string pass_name = "final";
    if (const auto* pn = params.find("pass_name")) {
        if (!pn->is_string() || pn->as_string().empty()) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'pass_name' must be a non-empty string");
        }
        pass_name = std::string(pn->as_string());
    }
    auto res = hooks.capture_screenshot(pass_name, std::string(path_v->as_string()));
    if (!res) {
        return RpcError::make(RpcErrorCode::kInternalError, res.error().message);
    }
    const auto& st = hooks.render_graph->last_stats();
    core::JsonValue::Object out;
    out.emplace("path", core::JsonValue(std::string(path_v->as_string())));
    out.emplace("pass_name", core::JsonValue(pass_name));
    out.emplace("executed_passes", core::JsonValue(st.executed_passes));
    out.emplace("culled_passes", core::JsonValue(st.culled_passes));
    out.emplace("validation_errors", core::JsonValue(hooks.rhi->validation_error_count()));
    out.emplace("validation_warnings", core::JsonValue(hooks.rhi->validation_warning_count()));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_assert_no_validation(const AppRpcHooks& hooks, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    if (!hooks.rhi || !hooks.rhi->capabilities().validation_active) {
        return RpcError::make(RpcErrorCode::kNotReady,
                              "Vulkan validation layer or debug messenger is not active");
    }
    const uint32_t errs = hooks.rhi->validation_error_count();
    const uint32_t warns = hooks.rhi->validation_warning_count();
    if (errs > 0U || warns > 0U) {
        return RpcError::make(RpcErrorCode::kInternalError,
                              "Vulkan validation issues detected: errors=" + std::to_string(errs) +
                                  " warnings=" + std::to_string(warns));
    }
    core::JsonValue::Object out;
    out.emplace("ok", core::JsonValue(true));
    out.emplace("validation_active", core::JsonValue(true));
    out.emplace("errors", core::JsonValue(errs));
    out.emplace("warnings", core::JsonValue(warns));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_compare_golden(const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be a JSON object");
    }
    const auto* act = params.find("actual_png");
    const auto* exp = params.find("expected_png");
    if (!act || !act->is_string() || act->as_string().empty() || !exp || !exp->is_string() ||
        exp->as_string().empty()) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Requires non-empty 'actual_png' and 'expected_png' strings");
    }
    std::string diff_path;
    if (const auto* d = params.find("diff_png")) {
        if (!d->is_string()) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'diff_png' must be a string");
        }
        diff_path = std::string(d->as_string());
    }
    render::GoldenCompareOptions opts{};
    if (const auto* p = params.find("min_psnr_db")) {
        if (!p->is_number() || !std::isfinite(p->as_double()) || p->as_double() < 0.0) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'min_psnr_db' must be a finite number >= 0");
        }
        opts.min_psnr_db = p->as_double();
    }
    if (const auto* s = params.find("min_ssim")) {
        if (!s->is_number() || !std::isfinite(s->as_double()) || s->as_double() < 0.0 ||
            s->as_double() > 1.0) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'min_ssim' must be a finite number in [0.0, 1.0]");
        }
        opts.min_ssim = s->as_double();
    }
    if (const auto* c = params.find("max_channel_delta")) {
        if (!c->is_int() || c->as_int() < 0 || c->as_int() > 255) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'max_channel_delta' must be an integer in [0, 255]");
        }
        opts.max_channel_delta = static_cast<uint8_t>(c->as_int());
    }
    auto cmp = render::compare_png_files(act->as_string(), exp->as_string(), diff_path, opts);
    if (!cmp) {
        return RpcError::make(RpcErrorCode::kInternalError, cmp.error().message);
    }
    const auto& r = cmp.value();
    if (!r.passed) {
        return RpcError::make(
            RpcErrorCode::kInternalError,
            "Golden image mismatch: max_delta=" + std::to_string(r.max_channel_delta) +
                " ssim=" + std::to_string(r.ssim));
    }
    core::JsonValue::Object out;
    out.emplace("passed", core::JsonValue(r.passed));
    out.emplace("psnr_db", core::JsonValue(std::isfinite(r.psnr_db) ? r.psnr_db : 999.0));
    out.emplace("ssim", core::JsonValue(r.ssim));
    out.emplace("max_channel_delta", core::JsonValue(static_cast<uint32_t>(r.max_channel_delta)));
    out.emplace("mismatched_pixels", core::JsonValue(static_cast<int64_t>(r.mismatched_pixels)));
    return core::JsonValue(std::move(out));
}

} // namespace

void register_render_rpc_methods(agent_control::CommandRegistry& registry, AppRpcHooks hooks) {
    using namespace agent_control;
    registry.register_method(
        MethodSpec{.name = "render.list_passes",
                   .description = "Lists RenderGraph passes and GPU timings from the last frame.",
                   .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_list_passes(hooks, p);
        });

    registry.register_method(
        MethodSpec{.name = "render.get_stats",
                   .description = "Returns RenderGraph and Vulkan validation statistics.",
                   .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_get_stats(hooks, p);
        });

    registry.register_method(
        MethodSpec{.name = "render.screenshot",
                   .description = "Renders a frame and captures a RenderGraph pass target to PNG.",
                   .input_schema =
                       make_schema({{"path", "string"}, {"pass_name", "string"}}, {"path"}),
                   .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_screenshot(hooks, p);
        });

    registry.register_method(
        MethodSpec{.name = "test.assert_no_validation_errors",
                   .description = "Fails if any Vulkan Validation Layer error or warning occurred.",
                   .main_thread = true},
        [hooks](const core::JsonValue& p, const RpcContext&) {
            return handle_assert_no_validation(hooks, p);
        });

    registry.register_method(
        MethodSpec{.name = "test.compare_golden",
                   .description = "Compares two RGBA8 PNG files using PSNR, SSIM, and max delta.",
                   .input_schema = make_schema({{"actual_png", "string"},
                                                {"expected_png", "string"},
                                                {"diff_png", "string"},
                                                {"min_psnr_db", "number"},
                                                {"min_ssim", "number"},
                                                {"max_channel_delta", "integer"}},
                                               {"actual_png", "expected_png"}),
                   .main_thread = true},
        [](const core::JsonValue& p, const RpcContext&) { return handle_compare_golden(p); });
}

void unregister_render_rpc_methods(agent_control::CommandRegistry& registry) {
    (void)registry.unregister_method("render.list_passes");
    (void)registry.unregister_method("render.get_stats");
    (void)registry.unregister_method("render.screenshot");
    (void)registry.unregister_method("test.assert_no_validation_errors");
    (void)registry.unregister_method("test.compare_golden");
}

} // namespace astral::app::detail
