#include "astral/agent_control/registry.hpp"
#include "astral/core/reflect.hpp"
#include "astral/editor_core/command_stack.hpp"
#include "astral/editor_core/editor_document.hpp"
#include "astral/editor_core/editor_session.hpp"
#include "astral/editor_core/scene_serializer.hpp"
#include "astral/world/components.hpp"

#include "astral_test.hpp"

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

enum class V4Flags : uint8_t {
    A = 1,
    B = 2,
};

struct V4FlagsComp {
    V4Flags bits = V4Flags::A;
};

struct V4BigRangeComp {
    uint64_t big_u = 0ULL;
};

struct V4UnrefComp {
    int32_t tag = 5;
};

class V4HookCmd final : public astral::editor_core::IEditorCommand {
public:
    V4HookCmd(bool* fail_apply, bool* fail_revert)
        : fail_apply_(fail_apply), fail_revert_(fail_revert) {}

    [[nodiscard]] std::string_view label() const noexcept override { return "V4Hook"; }

    [[nodiscard]] astral::core::Result<void> apply(astral::world::World&,
                                                   const astral::core::TypeRegistry&) override {
        if (fail_apply_ && *fail_apply_) {
            return astral::core::Error::make(astral::core::ErrorCode::InvalidArgument, "fail");
        }
        return astral::core::Result<void>::success();
    }

    [[nodiscard]] astral::core::Result<void> revert(astral::world::World&,
                                                    const astral::core::TypeRegistry&) override {
        if (fail_revert_ && *fail_revert_) {
            return astral::core::Error::make(astral::core::ErrorCode::InvalidArgument, "fail");
        }
        return astral::core::Result<void>::success();
    }

private:
    bool* fail_apply_ = nullptr;
    bool* fail_revert_ = nullptr;
};

void register_v4_types(astral::core::TypeRegistry& reg) {
    astral::world::register_core_components(reg);
    reg.register_reflected<V4Flags>();
    reg.register_reflected<V4FlagsComp>();
    reg.register_reflected<V4BigRangeComp>();
}

[[nodiscard]] astral::agent_control::RpcResponse
call_v4_rpc(astral::agent_control::CommandRegistry& rpc, astral::world::World& w,
            const astral::core::TypeRegistry& tr, std::string method,
            astral::core::JsonValue params = astral::core::JsonValue::Object{}) {
    astral::agent_control::RpcRequest req{};
    req.id = astral::core::JsonValue(1);
    req.has_id = true;
    req.method = std::move(method);
    req.params = std::move(params);
    return rpc.dispatch(req, astral::agent_control::RpcContext{&w, &tr, nullptr, nullptr});
}

void write_u32_le(std::vector<uint8_t>& buf, size_t offset, uint32_t val) {
    std::memcpy(buf.data() + offset, &val, sizeof(uint32_t));
}

[[nodiscard]] size_t find_component_payload_offset(std::span<const uint8_t> bytes,
                                                   std::string_view cname) {
    for (size_t i = 0U; i + cname.size() + 12U <= bytes.size(); ++i) {
        if (std::string_view(reinterpret_cast<const char*>(bytes.data() + i), cname.size()) ==
            cname) {
            return i + cname.size();
        }
    }
    return bytes.size();
}

} // namespace

ASTRAL_REFLECT_ENUM(V4Flags, "V4Flags", astral::core::EnumEntry{"A", 1},
                    astral::core::EnumEntry{"B", 2});

ASTRAL_REFLECT_STRUCT(V4FlagsComp, "V4FlagsComp", ASTRAL_FIELD(V4FlagsComp, bits));

ASTRAL_REFLECT_STRUCT(V4BigRangeComp, "V4BigRangeComp",
                      ASTRAL_FIELD_ATTR(V4BigRangeComp, big_u,
                                        astral::core::FieldAttr::range(0.0, 9007199254740992.0)));

ASTRAL_TEST(editor_core_v4_nested_tx_recovery_and_flags_enum) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_v4_types(reg);
    EditorDocument doc(reg, "V4NestedRecovery");
    ASTRAL_REQUIRE(doc.mark_saved().ok());

    // Blocking #3 (undo path): Inner CompoundCommand compensation failure propagates through outer.
    bool a1_rev = false;
    bool a2_app = false;
    doc.commands().begin_transaction("Outer");
    doc.commands().begin_transaction("Inner");
    ASTRAL_REQUIRE(doc.commands()
                       .execute(std::make_unique<V4HookCmd>(nullptr, &a1_rev), doc.world(), reg)
                       .ok());
    ASTRAL_REQUIRE(doc.commands()
                       .execute(std::make_unique<V4HookCmd>(&a2_app, nullptr), doc.world(), reg)
                       .ok());
    ASTRAL_REQUIRE(doc.commit_transaction().ok());
    ASTRAL_REQUIRE(doc.commit_transaction().ok());
    ASTRAL_REQUIRE(doc.mark_saved().ok());
    a1_rev = true;
    a2_app = true;
    ASTRAL_CHECK(!doc.undo().ok());
    ASTRAL_CHECK(doc.commands().needs_recovery());
    ASTRAL_CHECK(doc.is_dirty());
    doc.commands().clear(doc.world());

    // Blocking #3 (explicit rollback_transaction path).
    ASTRAL_REQUIRE(doc.mark_saved().ok());
    bool b1_rev = false;
    bool b2_app = false;
    doc.commands().begin_transaction("OuterRb");
    doc.commands().begin_transaction("InnerRb");
    ASTRAL_REQUIRE(doc.commands()
                       .execute(std::make_unique<V4HookCmd>(nullptr, &b1_rev), doc.world(), reg)
                       .ok());
    ASTRAL_REQUIRE(doc.commands()
                       .execute(std::make_unique<V4HookCmd>(&b2_app, nullptr), doc.world(), reg)
                       .ok());
    ASTRAL_REQUIRE(doc.commit_transaction().ok());
    b1_rev = true;
    b2_app = true;
    ASTRAL_CHECK(!doc.rollback_transaction().ok());
    ASTRAL_CHECK(doc.commands().needs_recovery());
    ASTRAL_CHECK(doc.is_dirty());
    doc.commands().clear(doc.world());

    // Blocking #4: Combined flag enum (1|2 = 3) survives trusted delete/undo while strict binary
    // export rejects undeclared enum value 3.
    const auto fe = doc.spawn_entity("FlagsEnt").value();
    ASTRAL_REQUIRE(doc.world().add<V4FlagsComp>(fe, {static_cast<V4Flags>(3)}) != nullptr);
    ASTRAL_CHECK(!serialize_world_binary(doc.world(), reg).ok());
    ASTRAL_REQUIRE(doc.delete_entity(fe).ok());
    ASTRAL_REQUIRE(doc.undo().ok());
    const auto* fc = doc.world().get<V4FlagsComp>(fe);
    ASTRAL_REQUIRE(fc != nullptr);
    ASTRAL_CHECK(static_cast<uint8_t>(fc->bits) == 3U);
}

ASTRAL_TEST(editor_core_v4_world_id_pie_rpc_and_codec_bounds) {
    using namespace astral;
    using namespace astral::editor_core;

    // Blocking #5 & #6: Unique WorldIds across sessions/reloads + re-entrant PiE RPC callback.
    EditorSession sess1;
    EditorSession sess2;
    ASTRAL_CHECK(sess1.active_document()->world().id() != sess2.active_document()->world().id());
    sess1.registry().register_reflected<V4BigRangeComp>();

    agent_control::CommandRegistry rpc;
    sess1.register_rpc_methods(rpc);
    auto& w = sess1.active_document()->world();
    const auto& tr = sess1.registry();
    const auto sp_old = call_v4_rpc(rpc, w, tr, "editor.spawn_entity",
                                    core::JsonValue(core::JsonValue::Object{{"name", "PreLoad"}}));
    ASTRAL_REQUIRE(!sp_old.is_error);
    const core::JsonValue old_desc = *sp_old.result.find("entity");
    const world::WorldId old_wid = sess1.active_document()->world().id();

    const auto empty_doc =
        core::parse_json(R"({"format":"astral_scene","version":1,"entities":[]})").value();
    ASTRAL_REQUIRE(sess1.active_document()->load_from_json(empty_doc).ok());
    auto& w_live = sess1.active_document()->world();
    ASTRAL_CHECK(w_live.id() != old_wid);
    ASTRAL_REQUIRE(sess1.active_document()->spawn_entity("PostLoad").ok());
    ASTRAL_CHECK(call_v4_rpc(rpc, w_live, tr, "editor.delete_entity",
                             core::JsonValue(core::JsonValue::Object{{"entity", old_desc}}))
                     .is_error);
    ASTRAL_CHECK(sess1.active_document()->world().entity_count() == 1U);

    bool cb_ran = false;
    agent_control::RpcResponse cb_resp{};
    sess1.pie().set_step_callback([&](world::World&, double) {
        cb_ran = true;
        cb_resp = call_v4_rpc(rpc, w_live, tr, "editor.get_inspector_dom");
    });
    ASTRAL_REQUIRE(!call_v4_rpc(rpc, w_live, tr, "editor.pie_start").is_error);
    const auto step_resp =
        call_v4_rpc(rpc, w_live, tr, "editor.pie_step",
                    core::JsonValue(core::JsonValue::Object{{"frames", 1}, {"fixed_dt", 0.016}}));
    ASTRAL_CHECK(!step_resp.is_error && cb_ran && !cb_resp.is_error);
    ASTRAL_CHECK(!call_v4_rpc(rpc, w_live, tr, "editor.pie_stop").is_error);

    // Blocking #8 & NOTE #2: mark_saved fails cleanly keeping dirty + exact UInt64 HasRange bounds.
    EditorDocument& doc = *sess1.active_document();
    const auto re = doc.spawn_entity("RangeEnt").value();
    ASTRAL_REQUIRE(doc.add_component(re, "V4BigRangeComp").ok());
    ASTRAL_CHECK(
        doc.set_property(re, "V4BigRangeComp", "big_u", core::JsonValue("9007199254740992")).ok());
    ASTRAL_CHECK(
        !doc.set_property(re, "V4BigRangeComp", "big_u", core::JsonValue("9007199254740993")).ok());
    ASTRAL_REQUIRE(doc.mark_saved().ok());
    ASTRAL_REQUIRE(doc.spawn_entity("EditBeforeFail").ok());
    ASTRAL_CHECK(doc.is_dirty());
    ASTRAL_REQUIRE(doc.world().add<V4UnrefComp>(re, {}) != nullptr);
    ASTRAL_CHECK(!doc.mark_saved().ok());
    ASTRAL_CHECK(doc.is_dirty());

    // NOTE #1: Binary deserialization rejects trailing component bytes and version mismatch.
    world::World bw;
    const auto be = bw.spawn();
    ASTRAL_REQUIRE(bw.add<world::Name>(be, {"Valid"}) != nullptr);
    const auto valid_bin = serialize_world_binary(bw, tr);
    ASTRAL_REQUIRE(valid_bin.ok());
    const size_t off = find_component_payload_offset(valid_bin.value(), "Name");
    ASTRAL_REQUIRE(off + 12U <= valid_bin.value().size());

    std::vector<uint8_t> bad_trailing = valid_bin.value();
    uint32_t plen = 0U;
    std::memcpy(&plen, bad_trailing.data() + off, sizeof(uint32_t));
    write_u32_le(bad_trailing, off, plen + 1U);
    bad_trailing.insert(bad_trailing.begin() + static_cast<ptrdiff_t>(off + 4U + plen), 0x00U);
    world::World bw_dst;
    ASTRAL_CHECK(!deserialize_world_binary(bad_trailing, bw_dst, tr).ok());

    std::vector<uint8_t> bad_ver = valid_bin.value();
    write_u32_le(bad_ver, off + 8U, 2U);
    ASTRAL_CHECK(!deserialize_world_binary(bad_ver, bw_dst, tr).ok());
}
