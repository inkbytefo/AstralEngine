#include "astral/script/script_engine.hpp"
#include "astral/script/type_gen.hpp"
#include "astral/world/components.hpp"

#include "astral_test.hpp"

#include <cmath>
#include <string>
#include <vector>

namespace {

enum class BumperMode : uint8_t {
    Idle = 0,
    Lit = 1,
    Super = 2,
};

struct BumperStats {
    int32_t points = 100;
    float multiplier = 1.0f;
    BumperMode mode = BumperMode::Idle;
    int32_t internal_id = 42;
};

struct RichVisual {
    astral::math::Vec2 uv_offset{};
    astral::math::Vec4 params{};
    astral::math::Quat orient{};
    astral::math::Color tint{};
    astral::core::AssetId mesh_id{};
};

} // namespace

ASTRAL_REFLECT_ENUM(BumperMode, "BumperMode", {"Idle", 0}, {"Lit", 1}, {"Super", 2});
ASTRAL_REFLECT_STRUCT(BumperStats, "BumperStats", ASTRAL_FIELD(BumperStats, points),
                      ASTRAL_FIELD_ATTR(BumperStats, multiplier,
                                        astral::core::FieldAttr::range(0.5, 10.0)),
                      ASTRAL_FIELD(BumperStats, mode),
                      ASTRAL_FIELD_ATTR(BumperStats, internal_id,
                                        astral::core::FieldAttr::read_only()));
ASTRAL_REFLECT_STRUCT(RichVisual, "RichVisual", ASTRAL_FIELD(RichVisual, uv_offset),
                      ASTRAL_FIELD(RichVisual, params), ASTRAL_FIELD(RichVisual, orient),
                      ASTRAL_FIELD(RichVisual, tint), ASTRAL_FIELD(RichVisual, mesh_id));

using namespace astral;
using namespace astral::script;

namespace {

struct MockInput final : public IScriptInput {
    bool down = false;
    bool pressed = false;
    float axis = 0.0f;
    bool is_action_down(std::string_view a) const override { return a == "flip_left" && down; }
    bool is_action_pressed(std::string_view a) const override {
        return a == "flip_left" && pressed;
    }
    float action_axis(std::string_view a) const override { return a == "plunger" ? axis : 0.0f; }
};

struct MockPhysics final : public IScriptPhysics {
    world::Entity last_entity{};
    math::Vec3 last_impulse = math::Vec3::zero();
    math::Vec3 vel = {1.0f, 2.0f, 3.0f};
    float last_hinge_angle = 0.0f;

    bool apply_impulse(world::Entity e, const math::Vec3& imp) override {
        last_entity = e;
        last_impulse = imp;
        return true;
    }
    bool set_linear_velocity(world::Entity e, const math::Vec3& v) override {
        last_entity = e;
        vel = v;
        return true;
    }
    math::Vec3 get_linear_velocity(world::Entity) const override { return vel; }
    bool set_hinge_target_angle(world::Entity e, float angle) override {
        last_entity = e;
        last_hinge_angle = angle;
        return true;
    }
};

struct MockAudio final : public IScriptAudio {
    std::string last_clip;
    math::Vec3 last_pos = math::Vec3::zero();
    bool last_spatial = false;
    bool play_clip(std::string_view name, const math::Vec3& pos, bool spatial, float,
                   float) override {
        last_clip = std::string(name);
        last_pos = pos;
        last_spatial = spatial;
        return true;
    }
};

struct MockLog final : public IScriptLog {
    std::vector<std::string> messages;
    void log(core::LogLevel, std::string_view msg) override { messages.emplace_back(msg); }
};

} // namespace

ASTRAL_TEST(script_sandbox_and_deterministic_budgets) {
    auto eng_res = ScriptEngine::create(
        {.memory_budget_bytes = 2U * 1024U * 1024U, .instruction_budget_per_call = 5000U});
    ASTRAL_REQUIRE(eng_res.ok());
    ScriptEngine& eng = *eng_res.value();

    // Unsafe globals are stripped and shared globals cannot be mutated.
    auto safe_check = eng.eval(R"(
        return (io == nil) and (debug == nil) and (dofile == nil) and
               (loadfile == nil) and (setfenv == nil) and (collectgarbage == nil) and
               (os == nil or os.execute == nil)
    )");
    ASTRAL_REQUIRE(safe_check.ok());
    ASTRAL_CHECK(std::get<bool>(safe_check.value()) == true);
    ASTRAL_CHECK(!eng.eval("world.spawn = 123; return true").ok());

    // Infinite loop (including pcall-wrapped) terminates deterministically by step budget.
    auto inf = eng.eval("local i = 0; while true do i += 1 end; return i");
    ASTRAL_REQUIRE(!inf.ok());
    ASTRAL_CHECK(inf.error().code == core::ErrorCode::OutOfRange);
    ASTRAL_CHECK(eng.last_call_steps() > 5000U);

    auto pcall_inf = eng.eval("pcall(function() while true do end end); return true");
    ASTRAL_REQUIRE(!pcall_inf.ok());
    ASTRAL_CHECK(pcall_inf.error().code == core::ErrorCode::OutOfRange);

    auto ok_after = eng.eval("return 21 + 21");
    ASTRAL_REQUIRE(ok_after.ok());
    ASTRAL_CHECK(std::get<double>(ok_after.value()) == 42.0);

    // Unique-string allocation bomb hits per-VM memory cap cleanly and recovers after GC.
    auto bomb = eng.eval(R"(
        local t = {}
        for i = 1, 200 do
            t[i] = string.rep("A", 32768) .. tostring(i)
        end
        return #t
    )");
    ASTRAL_REQUIRE(!bomb.ok());
    ASTRAL_CHECK(bomb.error().code == core::ErrorCode::OutOfMemory);
    ASTRAL_CHECK(eng.memory_used_bytes() <= eng.memory_budget_bytes());

    auto recovered = eng.eval("return 'recovered'");
    ASTRAL_REQUIRE(recovered.ok());
    ASTRAL_CHECK(std::get<std::string>(recovered.value()) == "recovered");
}

ASTRAL_TEST(script_ecs_reflection_dynamic_components_and_events) {
    core::TypeRegistry reg;
    world::register_core_components(reg);
    reg.register_reflected<BumperMode>();
    reg.register_reflected<BumperStats>();
    reg.register_reflected<RichVisual>();

    world::World w;
    w.register_component<BumperStats>();
    w.register_component<RichVisual>();
    const world::Entity e = w.spawn();
    w.add<BumperStats>(e, BumperStats{100, 1.5f, BumperMode::Idle, 99});

    auto eng_res = ScriptEngine::create();
    ASTRAL_REQUIRE(eng_res.ok());
    ScriptEngine& eng = *eng_res.value();
    eng.bind_context(&w, &reg);

    ASTRAL_REQUIRE(eng.load_module("bumper_mod", R"(
        local M = {}
        function M.on_init()
            world.define_component("ComboState", { hits = 0, label = "none" })
        end
        function M.on_update(dt)
            for _, ent in ipairs(world.entities_with("BumperStats")) do
                local st = world.get(ent, "BumperStats")
                world.set(ent, "BumperStats", {
                    points = st.points + 50, multiplier = 2.5, mode = "Lit",
                })
                if not world.has(ent, "ComboState") then
                    world.add(ent, "ComboState", { hits = 1, label = "hot" })
                else
                    local cs = world.get(ent, "ComboState")
                    world.set(ent, "ComboState", { hits = cs.hits + 1 })
                end
                world.emit_event("BumperHit", ent, { bonus = 250 })
            end
        end
        return M
    )")
                       .ok());
    ASTRAL_REQUIRE(eng.call_update(0.016f).ok());

    const auto* stats = w.get<BumperStats>(e);
    ASTRAL_REQUIRE(stats != nullptr);
    ASTRAL_CHECK(stats->points == 150);
    ASTRAL_CHECK(std::abs(stats->multiplier - 2.5f) < 1.0e-5f);
    ASTRAL_CHECK(stats->mode == BumperMode::Lit);
    ASTRAL_CHECK(stats->internal_id == 99);

    // Vec2, Vec4, Quat, Color, AssetId, remove, is_alive, and despawn.
    auto rich_res = eng.eval(R"(
        local ent = world.spawn()
        assert(world.is_alive(ent))
        assert(world.add(ent, "RichVisual", {
            uv_offset = { x = 0.25, y = 0.5 },
            params = { x = 1, y = 2, z = 3, w = 4 },
            orient = { x = 0, y = 0, z = 0, w = 1 },
            tint = { r = 0.8, g = 0.2, b = 0.1, a = 1.0 },
            mesh_id = "01234567-89ab-cdef-0123-456789abcdef:7",
        }))
        local got = world.get(ent, "RichVisual")
        assert(got.uv_offset.x == 0.25 and got.params.w == 4 and got.tint.r > 0.7)
        assert(world.remove(ent, "RichVisual") and not world.has(ent, "RichVisual"))
        assert(world.despawn(ent) and not world.is_alive(ent))
        return got.mesh_id
    )");
    ASTRAL_REQUIRE(rich_res.ok());
    ASTRAL_CHECK(std::get<std::string>(rich_res.value()) ==
                 "01234567-89ab-cdef-0123-456789abcdef:7");

    // ReadOnly / out-of-range fail atomically; C++ reads emitted ScriptEvent.
    ASTRAL_CHECK(!eng.eval("local ent = world.entities_with('BumperStats')[1]; return "
                           "world.set(ent, 'BumperStats', { points = 999, internal_id = 7 })")
                      .ok());
    ASTRAL_CHECK(!eng.eval("local ent = world.entities_with('BumperStats')[1]; return "
                           "world.set(ent, 'BumperStats', { points = 999, multiplier = 50.0 })")
                      .ok());
    ASTRAL_CHECK(w.get<BumperStats>(e)->points == 150);

    const auto* ch = w.events().find_channel<ScriptEvent>();
    ASTRAL_REQUIRE(ch != nullptr);
    ASTRAL_REQUIRE(ch->current().size() == 1U);
    ASTRAL_CHECK(ch->current()[0].name == "BumperHit");
    ASTRAL_CHECK(ch->current()[0].entity == e);
}

ASTRAL_TEST(script_strict_validation_metamethods_and_staged_add) {
    core::TypeRegistry reg;
    world::register_core_components(reg);
    reg.register_reflected<BumperMode>();
    reg.register_reflected<BumperStats>();

    world::World w;
    w.register_component<world::LocalTransform>();
    const world::ComponentId cid = w.register_component<BumperStats>();
    const world::Entity e = w.spawn();
    w.add<BumperStats>(e, BumperStats{100, 1.5f, BumperMode::Idle, 42});
    w.advance_tick();
    const world::Tick tick_before = w.changed_tick_raw(e, cid);

    auto eng_res = ScriptEngine::create();
    ASTRAL_REQUIRE(eng_res.ok());
    ScriptEngine& eng = *eng_res.value();
    eng.bind_context(&w, &reg);

    // Throwing __index on module table must not run via lua_rawgetfield.
    ASTRAL_REQUIRE(eng.load_module("meta_mod", R"(
        local mt = { __index = function() error("should not invoke __index") end }
        return setmetatable({}, mt)
    )")
                       .ok());
    ASTRAL_CHECK(eng.call_update(0.016f).ok());

    // Failed world.add with invalid initializer must never add component or fire hooks.
    ASTRAL_CHECK(!eng.eval(R"(
        local ent = world.entities_with("BumperStats")[1]
        return world.add(ent, "LocalTransform", { value = { positon = vec3(1, 2, 3) } })
    )")
                      .ok());
    ASTRAL_CHECK(!w.has<world::LocalTransform>(e));

    // Add valid LocalTransform, then verify math typos, extra fields, and metatables fail cleanly.
    ASTRAL_REQUIRE(eng.eval(R"(
        local ent = world.entities_with("BumperStats")[1]
        return world.add(ent, "LocalTransform", { value = { position = vec3(1, 2, 3) } })
    )")
                       .ok());
    ASTRAL_CHECK(!eng.eval("return world.set(world.entities_with('BumperStats')[1], 'BumperStats', "
                           "{ points = '123' })")
                      .ok());
    ASTRAL_CHECK(!eng.eval("return world.set(world.entities_with('BumperStats')[1], 'BumperStats', "
                           "{ [1] = 10 })")
                      .ok());
    ASTRAL_CHECK(!eng.eval("return world.set(world.entities_with('BumperStats')[1], 'BumperStats', "
                           "{ mode = 1e30 })")
                      .ok());
    ASTRAL_CHECK(!eng.eval(R"(
        local t = setmetatable({}, { __index = function() error("boom") end })
        return world.set(world.entities_with("BumperStats")[1], "BumperStats", t)
    )")
                      .ok());
    ASTRAL_CHECK(!eng.eval(R"(
        return world.set(world.entities_with("LocalTransform")[1], "LocalTransform",
                         { value = { position = { x = 1, y = 2, z = 3, w = 4 } } })
    )")
                      .ok());
    ASTRAL_CHECK(w.changed_tick_raw(e, cid) == tick_before);
    ASTRAL_CHECK(w.get<BumperStats>(e)->points == 100);
}

ASTRAL_TEST(script_atomic_hot_reload_preserves_ecs_state) {
    world::World w;
    auto eng_res = ScriptEngine::create();
    ASTRAL_REQUIRE(eng_res.ok());
    ScriptEngine& eng = *eng_res.value();
    eng.bind_context(&w, nullptr);

    ASTRAL_REQUIRE(eng.load_module("counter_mod", R"(
        local M = {}
        function M.on_init() world.define_component("Counter", { value = 0 }) end
        function M.on_update(dt)
            for _, e in ipairs(world.entities_with("Counter")) do
                local c = world.get(e, "Counter")
                world.set(e, "Counter", { value = c.value + 1 })
            end
        end
        return M
    )")
                       .ok());

    ASTRAL_REQUIRE(eng.eval("local e = world.spawn(); world.add(e, 'Counter', { value = 10 }); "
                            "return true")
                       .ok());
    ASTRAL_REQUIRE(eng.call_update(0.016f).ok());

    ASTRAL_CHECK(!eng.load_module("counter_mod", "local M = { function broken((").ok());
    ASTRAL_REQUIRE(eng.call_update(0.016f).ok());
    ASTRAL_CHECK(!eng.load_module("counter_mod",
                                  "local M = {}; function M.on_init() error('x') end; return M")
                      .ok());
    ASTRAL_REQUIRE(eng.call_update(0.016f).ok());

    ASTRAL_REQUIRE(eng.load_module("counter_mod", R"(
        local M = {}
        function M.on_update(dt)
            for _, e in ipairs(world.entities_with("Counter")) do
                local c = world.get(e, "Counter")
                world.set(e, "Counter", { value = c.value + 10 })
            end
        end
        return M
    )")
                       .ok());
    ASTRAL_REQUIRE(eng.call_update(0.016f).ok());

    auto val = eng.eval("return world.get(world.entities_with('Counter')[1], 'Counter').value");
    ASTRAL_REQUIRE(val.ok());
    ASTRAL_CHECK(std::get<double>(val.value()) == 23.0);
}

ASTRAL_TEST(script_feature_batch_rollback_order_and_lifecycle) {
    world::World w;
    auto eng_res = ScriptEngine::create();
    ASTRAL_REQUIRE(eng_res.ok());
    ScriptEngine& eng = *eng_res.value();
    eng.bind_context(&w, nullptr);

    FeatureManifest f1{};
    f1.name = "f1";
    std::vector<std::pair<std::string, std::string>> f1_v1 = {
        {"f1_helper", "return { k = 1 }"},
        {"f1_main", "local h = require('f1_helper'); local M = {}; "
                    "function M.on_fixed_update(dt) world.define_component('F1', { v = h.k }) "
                    "end; return M"},
    };
    ASTRAL_REQUIRE(eng.load_feature(f1, f1_v1).ok());

    FeatureManifest f2{};
    f2.name = "f2";
    ASTRAL_REQUIRE(
        eng.load_feature(f2,
                         std::vector<std::pair<std::string, std::string>>{{"f2_a", "return {}"}})
            .ok());

    // Batch failure, reordered stale require(), and direct load_module cross-feature hijack fail.
    std::vector<std::pair<std::string, std::string>> f1_reordered = {
        {"f1_main", "local h = require('f1_helper'); return { k = h.k }"},
        {"f1_helper", "return { k = 2 }"},
    };
    ASTRAL_CHECK(!eng.load_feature(f1, f1_reordered).ok());
    const std::vector<std::string> expected_v1 = {"f1_helper", "f1_main", "f2_a"};
    ASTRAL_CHECK(eng.loaded_modules() == expected_v1);
    ASTRAL_CHECK(!eng.load_module("f1_helper", "return {}").ok());
    ASTRAL_CHECK(!eng.load_module("f1_helper", "return {}", "f2").ok());

    // Reloading f1 without f1_helper cleanly prunes f1_helper and preserves slot order.
    std::vector<std::pair<std::string, std::string>> f1_trimmed = {
        {"f1_main", "local M = {}; function M.on_fixed_update(dt) world.define_component('F1', { "
                    "v = 2 }) end; return M"},
    };
    ASTRAL_REQUIRE(eng.load_feature(f1, f1_trimmed).ok());
    const std::vector<std::string> expected_trimmed = {"f1_main", "f2_a"};
    ASTRAL_CHECK(eng.loaded_modules() == expected_trimmed);
    ASTRAL_CHECK(!eng.has_module("f1_helper"));

    ASTRAL_REQUIRE(eng.call_fixed_update(1.0f / 120.0f).ok());
    ASTRAL_CHECK(eng.unload_module("f2_a"));
    eng.collect_garbage();

    ScriptEngine moved;
    moved = std::move(eng);
    ASTRAL_CHECK(moved.is_initialized());
    ASTRAL_CHECK(!eng.is_initialized());
    ASTRAL_CHECK(moved.has_module("f1_main"));
}

ASTRAL_TEST(script_feature_isolation_services_and_type_gen) {
    core::TypeRegistry reg;
    world::register_core_components(reg);
    reg.register_reflected<BumperMode>();
    reg.register_reflected<BumperStats>();

    world::World w;
    MockInput mock_in{};
    mock_in.down = true;
    mock_in.axis = 0.75f;
    MockPhysics mock_phys{};
    MockAudio mock_audio{};
    MockLog mock_log{};

    auto eng_res = ScriptEngine::create();
    ASTRAL_REQUIRE(eng_res.ok());
    ScriptEngine& eng = *eng_res.value();
    eng.bind_context(&w, &reg, {&mock_in, &mock_phys, &mock_audio, &mock_log});

    FeatureManifest bumpers_m{};
    bumpers_m.name = "bumpers";
    bumpers_m.emitted_events = {"BumperHit"};
    std::vector<std::pair<std::string, std::string>> bumpers_src = {
        {"bumpers_helper", "return { bonus = 500 }"},
        {"bumpers_main", R"(
            local helper = require("bumpers_helper")
            local M = {}
            function M.on_update(dt)
                if input.is_down("flip_left") then
                    audio.play("bumper_ping", vec3(1, 2, 3), true, -3.0, 1.1)
                    log.info("bumper fired")
                    world.emit_event("BumperHit", nil, { points = helper.bonus })
                end
            end
            return M
        )"},
    };
    ASTRAL_REQUIRE(eng.load_feature(bumpers_m, bumpers_src).ok());

    FeatureManifest scoring_m{};
    scoring_m.name = "scoring";
    scoring_m.owned_components = {"ScoreBoard"};
    scoring_m.consumed_events = {"BumperHit"};
    ASTRAL_CHECK(!eng.load_feature(scoring_m,
                                   std::vector<std::pair<std::string, std::string>>{
                                       {"scoring_main", "return require('bumpers_helper')"}})
                      .ok());

    std::vector<std::pair<std::string, std::string>> valid_scoring = {
        {"scoring_main", R"(
            local M = {}
            function M.on_init() world.define_component("ScoreBoard", { total = 0 }) end
            function M.on_update(dt)
                for _, ev in ipairs(world.read_events("BumperHit")) do
                    for _, e in ipairs(world.entities_with("ScoreBoard")) do
                        local sb = world.get(e, "ScoreBoard")
                        world.set(e, "ScoreBoard", { total = sb.total + ev.payload.points })
                        physics.apply_impulse(e, vec3(0, 5, 0))
                    end
                end
            end
            return M
        )"},
    };
    ASTRAL_REQUIRE(eng.load_feature(scoring_m, valid_scoring).ok());

    // Feature with empty owned_components cannot hijack ScoreBoard owned by scoring.
    FeatureManifest thief_m{};
    thief_m.name = "thief";
    ASTRAL_CHECK(
        !eng.load_feature(thief_m,
                          std::vector<std::pair<std::string, std::string>>{
                              {"thief_mod", "local M = {}; function M.on_init() "
                                            "world.define_component('ScoreBoard', { x = 1 }) "
                                            "end; return M"}})
             .ok());

    ASTRAL_REQUIRE(eng.eval("local e = world.spawn(); world.add(e, 'ScoreBoard', { total = 0 }); "
                            "return true")
                       .ok());
    ASTRAL_REQUIRE(eng.call_update(0.016f).ok());
    ASTRAL_CHECK(mock_audio.last_clip == "bumper_ping");
    ASTRAL_CHECK(mock_audio.last_spatial == true);
    ASTRAL_CHECK(mock_phys.last_impulse.y == 5.0f);
    ASTRAL_CHECK(!mock_log.messages.empty());

    auto score_val =
        eng.eval("return world.get(world.entities_with('ScoreBoard')[1], 'ScoreBoard').total");
    ASTRAL_REQUIRE(score_val.ok());
    ASTRAL_CHECK(std::get<double>(score_val.value()) == 500.0);

    const std::string dts1 = emit_type_definitions(reg);
    ASTRAL_CHECK(dts1 == emit_type_definitions(reg));
    ASTRAL_CHECK(dts1.find("--!strict") == 0U);
    ASTRAL_CHECK(dts1.find("export type BumperMode = \"Idle\" | \"Lit\" | \"Super\" | number") !=
                 std::string::npos);
    ASTRAL_CHECK(dts1.find("internal_id: number, -- read-only") != std::string::npos);
    ASTRAL_CHECK(dts1.find("declare world: WorldApi") != std::string::npos);
}

ASTRAL_TEST_MAIN()
