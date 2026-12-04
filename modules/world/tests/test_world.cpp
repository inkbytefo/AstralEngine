#include "astral/core/job_system.hpp"
#include "astral/world/commands.hpp"
#include "astral/world/components.hpp"
#include "astral/world/events.hpp"
#include "astral/world/schedule.hpp"
#include "astral/world/world.hpp"

#include "astral_test.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace {

struct Velocity {
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
};

struct ScoreTag {
    int points = 0;
};

struct HitFlash {
    float timer = 0.0f;
};

struct StaticTag {};
struct UnregisteredTag {};

struct BumperHitEvent {
    uint32_t bumper_id = 0U;
    int points = 100;
};

struct HookCounters {
    int adds = 0;
    int removes = 0;
    int despawns = 0;
    bool spawn_on_despawn = false;
    bool recursive_despawn = false;
};

} // namespace

ASTRAL_TEST(world_entities_hooks_reentrancy_and_sparseset_zst) {
    using namespace astral::world;

    World w1;
    World w2;
    ASTRAL_CHECK(w1.id() != w2.id());

    // Query referencing an unregistered component must NOT register it as Table or clobber
    // SparseSet!
    int unreg_hits = 0;
    w1.query<const Velocity>().without<HitFlash>().each(
        [&](Entity, const Velocity&) { ++unreg_hits; });
    ASTRAL_CHECK(unreg_hits == 0);
    ASTRAL_CHECK(w1.find_component_id<HitFlash>() == kInvalidComponentId);

    // Zero-sized SparseSet tag must be removable and cleaned up on despawn.
    ComponentMeta zst_meta;
    zst_meta.name = "ZeroTag";
    zst_meta.size = 0U;
    zst_meta.alignment = 1U;
    zst_meta.policy = StoragePolicy::SparseSet;
    zst_meta.is_trivially_relocatable = true;
    const ComponentId zst_cid = w1.register_dynamic_component(zst_meta);
    ASTRAL_REQUIRE(zst_cid != kInvalidComponentId);

    // Incompatible name re-registration must be rejected.
    ComponentMeta bad_meta = zst_meta;
    bad_meta.size = 16U;
    ASTRAL_CHECK(w1.register_dynamic_component(bad_meta) == kInvalidComponentId);

    HookCounters hc;
    w1.register_component<HitFlash>(StoragePolicy::SparseSet);
    w1.register_component<ScoreTag>(
        StoragePolicy::Table,
        ComponentHooks{
            .on_add =
                [](World& w, Entity, void*, void* ud) {
                    ++static_cast<HookCounters*>(ud)->adds;
                    (void)w;
                },
            .on_remove = [](World&, Entity, void*,
                            void* ud) { ++static_cast<HookCounters*>(ud)->removes; },
            .on_despawn =
                [](World& w, Entity e, void*, void* ud) {
                    auto* c = static_cast<HookCounters*>(ud);
                    ++c->despawns;
                    if (c->recursive_despawn) {
                        (void)w.despawn(e); // Re-entrant self-despawn must be a safe no-op!
                    }
                    if (c->spawn_on_despawn) {
                        (void)w.spawn(); // Re-entrant spawn may reallocate entities_!
                    }
                },
            .user_data = &hc,
        });

    const Entity e1 = w1.spawn();
    const Entity e2 = w1.spawn();
    ASTRAL_CHECK(w1.is_valid_ref(w1.make_ref(e1)));
    ASTRAL_CHECK(!w2.is_valid_ref(w1.make_ref(e1)));

    w1.add<Name>(e1, Name{"pinball"});
    w1.add<ScoreTag>(e1, ScoreTag{50});
    w1.add_raw(e1, zst_cid, nullptr);
    ASTRAL_CHECK(w1.has_raw(e1, zst_cid));
    ASTRAL_CHECK(w1.remove_raw(e1, zst_cid));
    ASTRAL_CHECK(!w1.has_raw(e1, zst_cid));
    w1.add_raw(e1, zst_cid, nullptr);

    // Self-overwrite on non-trivial Name must not UAF.
    w1.add_raw(e1, w1.component_id<Name>(), w1.get_raw(e1, w1.component_id<Name>()));
    ASTRAL_CHECK(w1.get<Name>(e1)->value == "pinball");

    // SparseSet add/remove must not grow archetype count.
    w1.add<Name>(e2, Name{"bumper"});
    const uint32_t arch_before = w1.archetype_count();
    w1.add<HitFlash>(e2, HitFlash{0.5f});
    ASTRAL_CHECK(w1.archetype_count() == arch_before);
    ASTRAL_CHECK(w1.remove<HitFlash>(e2));

    // Re-entrant on_despawn hook (spawn + recursive despawn) + zst cleanup.
    hc.spawn_on_despawn = true;
    hc.recursive_despawn = true;
    ASTRAL_CHECK(w1.despawn(e1));
    ASTRAL_CHECK(!w1.is_alive(e1));
    ASTRAL_CHECK(hc.adds == 1 && hc.despawns == 1);
    int zst_remaining = 0;
    w1.each_raw_const(zst_cid, [&](Entity, const void*) { ++zst_remaining; });
    ASTRAL_CHECK(zst_remaining == 0);

    // Empty archetype compaction recycles slots cleanly across cycles.
    w1.advance_tick();
    const uint32_t reclaimed = w1.compact_empty_archetypes(1U);
    ASTRAL_CHECK(reclaimed >= 1U);
    const size_t vec_cap_before = w1.archetypes().size();
    const Entity e3 = w1.spawn();
    w1.add<ScoreTag>(e3, ScoreTag{10});
    ASTRAL_CHECK(w1.archetypes().size() == vec_cap_before); // Reused reclaimed slot!
    ASTRAL_CHECK(w1.remove<ScoreTag>(e3));
    ASTRAL_CHECK(hc.removes == 1);
}

ASTRAL_TEST(world_queries_tick_wraparound_and_parallel_each) {
    using namespace astral::world;
    using namespace astral::core;

    World world;
    world.set_tick_for_testing(0xFFFFFFFEU);
    world.register_component<HitFlash>(StoragePolicy::SparseSet);

    std::vector<Entity> ents;
    for (int i = 0; i < 100; ++i) {
        const Entity e = world.spawn();
        world.add<LocalTransform>(
            e, LocalTransform{astral::math::Transform{{static_cast<float>(i), 0.0f, 0.0f}}});
        world.add<Velocity>(e, Velocity{1.0f, 0.0f, 0.0f});
        if (i % 2 == 0) {
            world.add<HitFlash>(e, HitFlash{1.0f});
        }
        if (i == 0) {
            world.add<StaticTag>(e);
        }
        ents.push_back(e);
    }

    // 32-bit Tick wraparound test: 0xFFFFFFFEU -> 0xFFFFFFFFU -> 1U must still detect changes!
    world.advance_tick(); // 0xFFFFFFFFU
    const Tick before_wrap = world.current_tick();
    world.advance_tick(); // Wraps to 1U and clamps any ancient ticks cleanly.
    ASTRAL_CHECK(world.current_tick() == 1U);

    world.get_mut<Velocity>(ents[5])->vx = 99.0f;
    int changed_hits = 0;
    world.query<const Velocity>()
        .changed<Velocity>(before_wrap)
        .each([&](Entity e, const Velocity& v) {
            ASTRAL_CHECK(e == ents[5]);
            ASTRAL_CHECK_NEAR(v.vx, 99.0f, 1.0e-5f);
            ++changed_hits;
        });
    ASTRAL_CHECK(changed_hits == 1);

    // Hybrid query + without<StaticTag> + unregistered without<UnregisteredTag>
    int hybrid_count = 0;
    world.query<const Velocity, const HitFlash>()
        .without<StaticTag>()
        .without<UnregisteredTag>()
        .each([&](Entity, const Velocity&, const HitFlash&) { ++hybrid_count; });
    ASTRAL_CHECK(hybrid_count == 49);

    JobSystem jobs(JobSystemDesc{4U, 0U, 0U});
    std::atomic<int> moved_count{0};
    world.query<LocalTransform, const Velocity>().without<StaticTag>().parallel_each(
        jobs, 16U, [&](Entity, LocalTransform& t, const Velocity& v) {
            t.value.position.x += v.vx;
            moved_count.fetch_add(1, std::memory_order_relaxed);
        });
    ASTRAL_CHECK(moved_count.load() == 99);
    ASTRAL_CHECK_NEAR(world.get<LocalTransform>(ents[5])->value.position.x, 104.0f, 1.0e-5f);
}

ASTRAL_TEST(world_hierarchy_group_nodes_hooks_and_cascade) {
    using namespace astral::world;
    using namespace astral::math;

    World world;
    const Entity root = world.spawn();
    const Entity group = world.spawn(); // Intermediate folder node with NO WorldTransform!
    const Entity leaf = world.spawn();

    world.add<LocalTransform>(root, LocalTransform{Transform{{10.0f, 0.0f, 0.0f}}});
    world.add<WorldTransform>(root);
    world.add<LocalTransform>(group, LocalTransform{Transform{{0.0f, 5.0f, 0.0f}}});
    world.add<LocalTransform>(leaf, LocalTransform{Transform{{0.0f, 0.0f, 2.0f}}});
    world.add<WorldTransform>(leaf);

    ASTRAL_CHECK(world.set_parent(group, root));
    ASTRAL_CHECK(world.set_parent(leaf, group));
    ASTRAL_CHECK(!world.set_parent(root, root));
    ASTRAL_CHECK(!world.set_parent(root, leaf));

    world.propagate_transforms();
    const Vec3 leaf_world = world.get<WorldTransform>(leaf)->matrix.transform_point(Vec3::zero());
    ASTRAL_CHECK_NEAR(leaf_world.x, 10.0f, 1.0e-5f);
    ASTRAL_CHECK_NEAR(leaf_world.y, 5.0f, 1.0e-5f);
    ASTRAL_CHECK_NEAR(leaf_world.z, 2.0f, 1.0e-5f);

    // Direct remove<ChildOf> must maintain parent's Children list via hook!
    ASTRAL_CHECK(world.remove<ChildOf>(leaf));
    ASTRAL_CHECK(world.get<Children>(group)->list.empty());
    ASTRAL_CHECK(world.despawn(root));
    ASTRAL_CHECK(!world.is_alive(root));
    ASTRAL_CHECK(!world.is_alive(group));
    ASTRAL_CHECK(world.is_alive(leaf)); // Detached leaf survived parent despawn!

    // Overwriting ChildOf via direct add<ChildOf> must maintain Children lists & reject cycles.
    const Entity p1 = world.spawn();
    const Entity p2 = world.spawn();
    const Entity child_b = world.spawn();
    const Entity child_c = world.spawn();
    ASTRAL_CHECK(world.set_parent(child_b, p1));
    ASTRAL_CHECK(world.set_parent(child_c, child_b));
    // Valid overwrite reparents child_b from p1 -> p2 and updates child_c depth.
    world.add<ChildOf>(child_b, ChildOf{p2});
    ASTRAL_CHECK(world.get<Children>(p1)->list.empty());
    ASTRAL_CHECK(world.get<Children>(p2)->list.size() == 1U);
    ASTRAL_CHECK(world.get<HierarchyDepth>(child_c)->depth == 2U);
    // Cycle-creating overwrite (child_b -> child_c) must be rejected cleanly!
    world.add<ChildOf>(child_b, ChildOf{child_c});
    ASTRAL_CHECK(!world.has<ChildOf>(child_b));
    ASTRAL_CHECK(world.get<Children>(p2)->list.empty());

    // Stray HierarchyDepth{0} on a legitimately parented entity must never OOB in
    // propagate_transforms().
    ASTRAL_CHECK(world.set_parent(leaf, p1));
    world.add<HierarchyDepth>(leaf, HierarchyDepth{0U});
    world.propagate_transforms();
}

ASTRAL_TEST(world_commands_deferred_events_and_parallel_schedule) {
    using namespace astral::world;
    using namespace astral::core;

    World world;
    ComponentMeta lua_meta;
    lua_meta.name = "LuaBumperState";
    lua_meta.size = sizeof(int32_t);
    lua_meta.alignment = alignof(int32_t);
    const ComponentId lua_cid = world.register_dynamic_component(lua_meta);
    ASTRAL_REQUIRE(lua_cid != kInvalidComponentId);
    ASTRAL_CHECK(world.find_component_id_by_name("") == kInvalidComponentId);

    // CommandBuffer with null copy_fn (memcpy POD path) + deferred emit<BumperHitEvent>
    CommandBuffer cmd(world.allocator());
    const auto p_parent = cmd.spawn();
    const auto p_child = cmd.spawn();
    cmd.add<Name>(p_parent, world.component_id<Name>(), Name{"table"});
    cmd.add<Name>(p_child, world.component_id<Name>(), Name{"bumper"});
    cmd.set_parent(p_child, p_parent);
    const int32_t initial_hits = 7;
    cmd.add_raw(p_child, lua_cid, &initial_hits, sizeof(int32_t), alignof(int32_t), nullptr,
                nullptr);
    cmd.emit(BumperHitEvent{4U, 500});
    cmd.flush(world);
    ASTRAL_CHECK(world.entity_count() == 2U);
    ASTRAL_CHECK(world.events().channel<BumperHitEvent>().total_count() == 1U);

    int32_t observed = 0;
    world.each_raw(lua_cid, [&](Entity, void* ptr) { observed = *static_cast<int32_t*>(ptr); });
    ASTRAL_CHECK(observed == 7);

    // Parallel Schedule wave with concurrent CommandBuffer allocations + unregistered query filter
    Schedule sched;
    const Entity mover = world.spawn();
    world.add<Velocity>(mover, Velocity{2.0f, 0.0f, 0.0f});
    world.add<ScoreTag>(mover, ScoreTag{10});
    const ComponentId name_cid = world.component_id<Name>();

    sched.add_system("sys_vel", SystemAccess{}.write<Velocity>(world),
                     [name_cid](SystemContext& ctx) {
                         ctx.world.query<Velocity>().without<UnregisteredTag>().each(
                             [](Entity, Velocity& v) { v.vx += 3.0f; });
                         auto e = ctx.commands.spawn();
                         ctx.commands.add<Name>(e, name_cid, Name{"from_vel"});
                         ctx.commands.emit(BumperHitEvent{1U, 100});
                     });
    sched.add_system(
        "sys_score", SystemAccess{}.write<ScoreTag>(world), [name_cid](SystemContext& ctx) {
            ctx.world.query<ScoreTag>().each([](Entity, ScoreTag& s) { s.points += 5; });
            auto e = ctx.commands.spawn();
            ctx.commands.add<Name>(e, name_cid, Name{"from_score"});
            ctx.commands.emit(BumperHitEvent{2U, 200});
        });
    sched.add_system("sys_reader", SystemAccess{}.read<Velocity>(world).read<ScoreTag>(world),
                     [mover](SystemContext& ctx) {
                         ASTRAL_CHECK_NEAR(ctx.world.get<Velocity>(mover)->vx, 5.0f, 1.0e-5f);
                         ASTRAL_CHECK(ctx.world.get<ScoreTag>(mover)->points == 15);
                         // Both deferred spawns & events from Wave 0 are already flushed!
                         ASTRAL_CHECK(ctx.world.entity_count() == 5U);
                         ASTRAL_CHECK(ctx.world.events().channel<BumperHitEvent>().total_count() ==
                                      3U);
                     });
    sched.compile();
    ASTRAL_CHECK(sched.wave_count() == 2U);

    JobSystem jobs(JobSystemDesc{2U, 0U, 0U});
    sched.run(world, jobs, 1.0 / 60.0);

    // Schedule outliving a transient World must not UAF on destruction or subsequent runs!
    Schedule persistent_sched;
    persistent_sched.add_system("spawn_one", SystemAccess{}, [](SystemContext& ctx) {
        const auto p = ctx.commands.spawn();
        ctx.commands.add<Name>(p, ctx.world.component_id<Name>(), Name{"temp"});
    });
    {
        World transient_world;
        persistent_sched.run(transient_world, jobs, 1.0 / 60.0);
        ASTRAL_CHECK(transient_world.entity_count() == 1U);
    }
    World second_world;
    persistent_sched.run(second_world, jobs, 1.0 / 60.0);
    ASTRAL_CHECK(second_world.entity_count() == 1U);
}

ASTRAL_TEST(world_slot_reservation_and_exact_spawn) {
    using namespace astral::world;
    World world;
    const Entity parent = world.spawn();
    const Entity child = world.spawn();
    ASTRAL_CHECK(world.set_parent(child, parent));

    ASTRAL_CHECK(world.despawn(parent, true));
    ASTRAL_CHECK(!world.is_alive(parent));
    ASTRAL_CHECK(!world.is_alive(child));
    ASTRAL_CHECK(world.is_slot_reserved(parent));
    ASTRAL_CHECK(world.is_slot_reserved(child));

    // Normal spawn must skip reserved slots.
    const Entity decoy = world.spawn();
    ASTRAL_CHECK(decoy.index != parent.index);
    ASTRAL_CHECK(decoy.index != child.index);

    // Restoring reserved slots brings back exact (index, generation).
    ASTRAL_CHECK(world.restore_reserved(parent));
    ASTRAL_CHECK(world.restore_reserved(child));
    ASTRAL_CHECK(world.is_alive(parent));
    ASTRAL_CHECK(world.is_alive(child));
    ASTRAL_CHECK(!world.is_slot_reserved(parent));
    ASTRAL_CHECK(!world.is_slot_reserved(child));

    // Releasing reserved slot returns it cleanly to freelist for reuse.
    ASTRAL_CHECK(world.despawn(child, true));
    world.release_reserved(child);
    ASTRAL_CHECK(!world.is_slot_reserved(child));
    const Entity reused = world.spawn();
    ASTRAL_CHECK(reused.index == child.index);
    ASTRAL_CHECK(reused.generation == child.generation + 1U);

    // Exact sparse spawn leaves intermediate indices usable via normal spawn.
    const Entity exact{5U, 3U};
    ASTRAL_CHECK(world.spawn_at_exact(exact));
    ASTRAL_CHECK(world.is_alive(exact));
    ASTRAL_CHECK(!world.spawn_at_exact(exact));

    const Entity fill = world.spawn();
    ASTRAL_CHECK(fill.index != exact.index);
    ASTRAL_CHECK(world.is_alive(fill));
}

ASTRAL_TEST(world_reserved_generation_and_sibling_order) {
    using namespace astral::world;
    World world;

    // Blocking #3: generation-checked slot reservations and spawn_at_exact stale guard.
    const Entity a = world.spawn();
    ASTRAL_CHECK(world.despawn(a));
    ASTRAL_CHECK(!world.spawn_at_exact(a));

    const Entity b = world.spawn();
    ASTRAL_CHECK(b.index == a.index && b.generation != a.generation);
    ASTRAL_CHECK(world.despawn(b, true));
    ASTRAL_CHECK(!world.is_slot_reserved(a));
    ASTRAL_CHECK(world.is_slot_reserved(b));
    ASTRAL_CHECK(!world.restore_reserved(a));
    world.release_reserved(a);
    ASTRAL_CHECK(world.is_slot_reserved(b));
    ASTRAL_CHECK(world.restore_reserved(b));
    ASTRAL_CHECK(world.is_alive(b));

    // Blocking #5: set_parent_at preserves exact sibling ordering.
    const Entity p = world.spawn();
    const Entity c0 = world.spawn();
    const Entity c1 = world.spawn();
    const Entity c2 = world.spawn();
    ASTRAL_CHECK(world.set_parent(c0, p));
    ASTRAL_CHECK(world.set_parent(c1, p));
    ASTRAL_CHECK(world.set_parent(c2, p));
    ASTRAL_CHECK(world.clear_parent(c1));
    ASTRAL_CHECK(world.set_parent_at(c1, p, 1U));
    const auto* ch = world.get<Children>(p);
    ASTRAL_REQUIRE(ch != nullptr && ch->list.size() == 3U);
    ASTRAL_CHECK(ch->list[0] == c0 && ch->list[1] == c1 && ch->list[2] == c2);
}

namespace {
struct EdgeFakeTypedComp {
    int32_t a = 1;
    int32_t b = 2;
};
} // namespace

ASTRAL_REFLECT_STRUCT(EdgeFakeTypedComp, "EdgeFakeTypedComp", ASTRAL_FIELD(EdgeFakeTypedComp, a),
                      ASTRAL_FIELD(EdgeFakeTypedComp, b));

ASTRAL_TEST(world_v2_layout_guard_hook_reserve_and_preflight) {
    using namespace astral::world;
    World world;

    // Blocking #1: incompatible 1-byte dynamic registration sharing reflected type_id must fail
    // typed lookup rather than performing an out-of-bounds read.
    ComponentMeta bad_meta{};
    bad_meta.type_id = astral::core::TypeTraits<EdgeFakeTypedComp>::kId;
    bad_meta.name = "WrongSizeDynamic";
    bad_meta.size = 1U;
    bad_meta.alignment = 1U;
    bad_meta.is_trivially_relocatable = true;
    const ComponentId bad_cid = world.register_dynamic_component(std::move(bad_meta));
    ASTRAL_REQUIRE(bad_cid != kInvalidComponentId);
    const Entity victim = world.spawn();
    (void)world.add_raw(victim, bad_cid, nullptr);
    ASTRAL_CHECK(world.get<EdgeFakeTypedComp>(victim) == nullptr);

    // Blocking #2 & #9: re-entrant despawn from sibling hook honors outer subtree reservation,
    // and normal despawn prevents future can_spawn_at_exact on retired slots.
    struct HookTag {
        Entity sibling{};
    };
    struct HookCtx {
        int calls = 0;
    } hctx;
    world.set_hooks<HookTag>(ComponentHooks{
        .on_despawn =
            [](World& w, Entity, void* data, void* user) {
                ++static_cast<HookCtx*>(user)->calls;
                const Entity sib = static_cast<const HookTag*>(data)->sibling;
                if (sib.is_valid() && w.is_alive(sib)) {
                    (void)w.despawn(sib, false);
                }
            },
        .user_data = &hctx,
    });
    const Entity parent = world.spawn();
    const Entity c0 = world.spawn();
    const Entity c1 = world.spawn();
    ASTRAL_CHECK(world.set_parent(c0, parent));
    ASTRAL_CHECK(world.set_parent(c1, parent));
    (void)world.add<HookTag>(c0, HookTag{c1});
    ASTRAL_CHECK(world.despawn(parent, true));
    ASTRAL_CHECK(hctx.calls == 1);
    ASTRAL_CHECK(world.is_slot_reserved(parent));
    ASTRAL_CHECK(world.is_slot_reserved(c0));
    ASTRAL_CHECK(world.is_slot_reserved(c1));
    ASTRAL_CHECK(world.restore_reserved(c1));

    ASTRAL_CHECK(world.despawn(victim));
    ASTRAL_CHECK(!world.can_spawn_at_exact(victim));
    ASTRAL_CHECK(world.can_spawn_at_exact(Entity{50U, 1U}));
}

ASTRAL_TEST(world_v3_despawn_sparse_purge_and_reparent_guard) {
    using namespace astral::world;

    struct SparseA {
        int a = 1;
    };
    struct SparseB {
        int b = 2;
    };
    World world;
    (void)world.register_component<SparseA>(StoragePolicy::SparseSet);
    (void)world.register_component<SparseB>(StoragePolicy::SparseSet);

    const Entity other = world.spawn();
    struct HookCtx {
        bool add_succeeded = true;
        bool reparent_succeeded = true;
        Entity other{};
    } hctx;
    hctx.other = other;
    world.set_hooks<SparseA>(ComponentHooks{
        .on_despawn =
            [](World& w, Entity e, void*, void* user) {
                auto* ctx = static_cast<HookCtx*>(user);
                ctx->add_succeeded = (w.add<SparseB>(e, SparseB{9}) != nullptr);
                ctx->reparent_succeeded = w.set_parent(ctx->other, e);
            },
        .user_data = &hctx,
    });

    const Entity ent = world.spawn();
    ASTRAL_REQUIRE(world.add<SparseA>(ent, SparseA{5}) != nullptr);
    ASTRAL_CHECK(world.despawn(ent, true));
    ASTRAL_CHECK(!hctx.add_succeeded);
    ASTRAL_CHECK(!hctx.reparent_succeeded);
    ASTRAL_CHECK(!world.has<ChildOf>(other));
    ASTRAL_CHECK(world.restore_reserved(ent));
    ASTRAL_CHECK(!world.has<SparseA>(ent));
    ASTRAL_CHECK(!world.has<SparseB>(ent));
}

ASTRAL_TEST(world_v5_despawn_subtree_and_raw_child_of_guard) {
    using namespace astral::world;

    struct ChildHookTag {
        int v = 0;
    };
    World world;
    const Entity parent = world.spawn();
    const Entity child = world.spawn();
    const Entity outsider1 = world.spawn();
    const Entity outsider2 = world.spawn();
    ASTRAL_REQUIRE(world.set_parent(child, parent));

    struct HookCtx {
        Entity parent{};
        Entity outsider1{};
        Entity outsider2{};
        bool set_parent_ok = true;
    } ctx{parent, outsider1, outsider2, true};

    world.set_hooks<ChildHookTag>(ComponentHooks{
        .on_despawn =
            [](World& w, Entity e, void*, void* user) {
                auto* c = static_cast<HookCtx*>(user);
                c->set_parent_ok = w.set_parent(c->outsider1, c->parent);
                (void)w.add<ChildOf>(c->outsider2, ChildOf{e});
            },
        .user_data = &ctx,
    });
    ASTRAL_REQUIRE(world.add<ChildHookTag>(child, ChildHookTag{1}) != nullptr);
    ASTRAL_CHECK(world.despawn(parent, false));
    ASTRAL_CHECK(!ctx.set_parent_ok);
    ASTRAL_CHECK(world.is_alive(outsider1) && !world.has<ChildOf>(outsider1));
    ASTRAL_CHECK(world.is_alive(outsider2) && !world.has<ChildOf>(outsider2));
    ASTRAL_CHECK(!world.is_alive(parent) && !world.is_alive(child));
}

ASTRAL_TEST_MAIN()
