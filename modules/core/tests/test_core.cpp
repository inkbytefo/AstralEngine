#include "astral/core/allocator.hpp"
#include "astral/core/asset_id.hpp"
#include "astral/core/clock.hpp"
#include "astral/core/handle.hpp"
#include "astral/core/job_system.hpp"
#include "astral/core/log.hpp"
#include "astral/core/math.hpp"
#include "astral/core/math_geom.hpp"
#include "astral/core/profiler.hpp"
#include "astral/core/reflect.hpp"
#include "astral/core/result.hpp"
#include "astral/core/visitor.hpp"

#include "astral_test.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace {

enum class SampleMode : int8_t {
    Reverse = -1,
    Idle = 0,
    Boost = 2,
};

struct NestedParams {
    float stiffness = 50.0f;
    uint32_t bounces = 3U;
};

struct SampleComponent {
    bool enabled = true;
    int32_t score = 0;
    uint64_t big_id = 0;
    float speed = 1.0f;
    std::string label;
    astral::math::Vec3 velocity{};
    astral::math::Transform xform{};
    astral::core::AssetId mesh_id{};
    SampleMode mode = SampleMode::Idle;
    NestedParams params{};
};

} // namespace

ASTRAL_REFLECT_ENUM(SampleMode, "SampleMode", astral::core::EnumEntry{"Reverse", -1},
                    astral::core::EnumEntry{"Idle", 0}, astral::core::EnumEntry{"Boost", 2});

ASTRAL_REFLECT_STRUCT(NestedParams, "NestedParams",
                      ASTRAL_FIELD_ATTR(NestedParams, stiffness,
                                        astral::core::FieldAttr::range(0.0, 500.0)),
                      ASTRAL_FIELD(NestedParams, bounces));

ASTRAL_REFLECT_STRUCT(SampleComponent, "SampleComponent", ASTRAL_FIELD(SampleComponent, enabled),
                      ASTRAL_FIELD(SampleComponent, score), ASTRAL_FIELD(SampleComponent, big_id),
                      ASTRAL_FIELD_ATTR(SampleComponent, speed,
                                        astral::core::FieldAttr::range(0.0, 100.0)),
                      ASTRAL_FIELD(SampleComponent, label), ASTRAL_FIELD(SampleComponent, velocity),
                      ASTRAL_FIELD(SampleComponent, xform),
                      ASTRAL_FIELD_ATTR(SampleComponent, mesh_id,
                                        astral::core::FieldAttr::asset_ref()),
                      ASTRAL_FIELD(SampleComponent, mode), ASTRAL_FIELD(SampleComponent, params));

ASTRAL_TEST(core_result_and_log) {
    using namespace astral::core;
    Result<int> good(42);
    ASTRAL_CHECK(good.ok());
    ASTRAL_CHECK(good.value() == 42);

    Result<int> bad(Error::make(ErrorCode::NotFound, "missing"));
    ASTRAL_CHECK(!bad.ok());
    ASTRAL_CHECK(bad.error().code == ErrorCode::NotFound);
    ASTRAL_CHECK(bad.value_or(7) == 7);

    struct CaptureSink final : ILogSink {
        std::vector<std::string> lines;
        void write(LogLevel lvl, std::string_view cat, std::string_view msg) override {
            lines.push_back(std::string(log_level_name(lvl)) + ":" + std::string(cat) + ":" +
                            std::string(msg));
        }
    };
    CaptureSink sink;
    Logger logger(LogLevel::Warn);
    logger.add_sink(&sink);
    logger.info("core", "filtered");
    logger.warn("core", "kept");
    logger.set_min_level(LogLevel::Info);
    logger.info("core", "now_visible");
    ASTRAL_CHECK(sink.lines.size() == 2U);
    ASTRAL_CHECK(sink.lines[0] == "WARN:core:kept");
    ASTRAL_CHECK(sink.lines[1] == "INFO:core:now_visible");
}

ASTRAL_TEST(core_clock_and_profiler_safety) {
    using namespace astral::core;
    VirtualClock vclock(1000ULL);
    Profiler prof(vclock);

    // Scope started while disabled must NOT record bogus uptime duration if re-enabled mid-scope.
    prof.set_enabled(false);
    {
        ProfileScope skipped(&prof, "skipped", "sim");
        vclock.advance_ns(5000ULL);
        prof.set_enabled(true);
    }
    ASTRAL_CHECK(prof.snapshot().empty());

    // Special chars + empty category + long name must export valid parseable JSON.
    const std::string long_name(300U, 'x');
    {
        ProfileScope scope(&prof, "C:\\path\\\"quoted\"\nscope", {});
        vclock.advance_ns(2500ULL);
    }
    {
        ProfileScope scope(&prof, long_name, "cat");
        vclock.advance_ns(1000ULL);
    }
    const auto events = prof.snapshot();
    ASTRAL_REQUIRE(events.size() == 2U);
    ASTRAL_CHECK(events[0].duration_ns == 2500ULL);

    const std::string trace = prof.export_chrome_trace_json();
    const auto parsed = parse_json(trace);
    ASTRAL_REQUIRE(parsed.ok());
    const auto* arr = parsed.value().find("traceEvents");
    ASTRAL_REQUIRE(arr != nullptr && arr->as_array() != nullptr);
    ASTRAL_CHECK(arr->as_array()->size() == 2U);
}

ASTRAL_TEST(core_asset_id_and_uuid) {
    using namespace astral::core;
    const AssetId a = AssetId::from_path("assets/pinball/ball.glb", 2U);
    const AssetId b = AssetId::from_path("assets/pinball/ball.glb", 2U);
    const AssetId c = AssetId::from_path("assets/pinball/flipper.glb", 2U);
    ASTRAL_CHECK(a.is_valid());
    ASTRAL_CHECK(a == b);
    ASTRAL_CHECK(a != c);

    const std::string text = a.guid.to_string();
    const auto parsed = Uuid128::parse(text);
    ASTRAL_REQUIRE(parsed.ok());
    ASTRAL_CHECK(parsed.value() == a.guid);
    ASTRAL_CHECK(!Uuid128::parse("not-a-uuid").ok());
}

ASTRAL_TEST(core_allocators_alignment_overflow_and_pool) {
    using namespace astral::core;
    SystemAllocator sys;
    TagAllocator root_tag("Root", sys);
    TagAllocator render_tag("Render", root_tag, &root_tag);

    void* p = render_tag.allocate(256U, 64U);
    ASTRAL_REQUIRE(p != nullptr);
    ASTRAL_CHECK((reinterpret_cast<uintptr_t>(p) % 64U) == 0U);
    ASTRAL_CHECK(render_tag.stats().live_bytes == 256U);
    ASTRAL_CHECK(root_tag.stats().live_bytes == 256U);
    render_tag.deallocate(p, 256U, 64U);
    ASTRAL_CHECK(render_tag.stats().live_bytes == 0U);
    ASTRAL_CHECK(root_tag.stats().live_bytes == 0U);

    // Non-power-of-two alignment is normalized safely by SystemAllocator.
    void* odd = sys.allocate(48U, 24U);
    ASTRAL_REQUIRE(odd != nullptr);
    ASTRAL_CHECK((reinterpret_cast<uintptr_t>(odd) % 32U) == 0U);
    sys.deallocate(odd, 48U, 24U);

    // LinearArena with alignment > 64 (e.g. 256-byte Vulkan UBO alignment) & overflow guard.
    LinearArena arena(render_tag, 4096U);
    void* small = arena.allocate(16U, 16U);
    ASTRAL_REQUIRE(small != nullptr);
    void* ubo = arena.allocate(256U, 256U);
    ASTRAL_REQUIRE(ubo != nullptr);
    ASTRAL_CHECK((reinterpret_cast<uintptr_t>(ubo) % 256U) == 0U);
    ASTRAL_CHECK(arena.allocate(std::numeric_limits<size_t>::max() - 8U, 16U) == nullptr);

    void* big = arena.allocate(6000U, 512U);
    ASTRAL_REQUIRE(big != nullptr);
    ASTRAL_CHECK((reinterpret_cast<uintptr_t>(big) % 512U) == 0U);
    const size_t cap = arena.capacity_bytes();
    arena.reset();
    ASTRAL_CHECK(arena.used_bytes() == 0U);
    ASTRAL_CHECK(arena.capacity_bytes() == cap);

    // PoolAllocator test
    PoolAllocator pool(render_tag, 32U, 32U, 8U);
    std::vector<void*> ptrs;
    for (int i = 0; i < 20; ++i) {
        void* slot = pool.allocate();
        ASTRAL_REQUIRE(slot != nullptr);
        ASTRAL_CHECK((reinterpret_cast<uintptr_t>(slot) % 32U) == 0U);
        ptrs.push_back(slot);
    }
    ASTRAL_CHECK(pool.live_count() == 20U);
    for (void* slot : ptrs) {
        pool.deallocate(slot);
    }
    ASTRAL_CHECK(pool.live_count() == 0U);
}

ASTRAL_TEST(core_handle_pool_tickets_and_safety) {
    using namespace astral::core;
    struct DummyTag {};
    HandlePool<int, DummyTag, 4U> pool;

    std::vector<Handle<DummyTag>> handles;
    for (int i = 0; i < 40; ++i) {
        handles.push_back(pool.emplace(i * 10));
    }
    const int* stable_ptr = pool.get(handles[0]);
    for (int i = 40; i < 80; ++i) {
        handles.push_back(pool.emplace(i * 10));
    }
    ASTRAL_CHECK(pool.get(handles[0]) == stable_ptr);

    // Pack/unpack round-trip
    const uint64_t packed = handles[7].pack();
    ASTRAL_CHECK(Handle<DummyTag>::unpack(packed) == handles[7]);

    // Destroy & recycle
    const Handle<DummyTag> old_h = handles[5];
    ASTRAL_CHECK(pool.destroy(old_h));
    ASTRAL_CHECK(!pool.is_alive(old_h));
    const Handle<DummyTag> reused = pool.emplace(999);
    ASTRAL_CHECK(reused.index == old_h.index);
    ASTRAL_CHECK(reused.generation != old_h.generation);

    // Ticket take_reserve / put_back + invalid ticket rejection in Release builds
    auto extracted = pool.take_reserve(handles[12]);
    ASTRAL_REQUIRE(extracted.has_value());
    const Handle<DummyTag> restored = pool.put_back(extracted->first, 555);
    ASTRAL_CHECK(restored == handles[12]);
    ASTRAL_CHECK(*pool.get(handles[12]) == 555);
    // Reusing an already-restored ticket must fail cleanly without corrupting live_count.
    ASTRAL_CHECK(!pool.put_back(extracted->first, 777).is_valid());
    ASTRAL_CHECK(!pool.put_back(Ticket<DummyTag>{}, 777).is_valid());

    // forget_ticket releases slot and bumps generation
    auto extracted2 = pool.take_reserve(handles[13]);
    ASTRAL_REQUIRE(extracted2.has_value());
    pool.forget_ticket(extracted2->first);
    ASTRAL_CHECK(!pool.put_back(extracted2->first, 1).is_valid());

    uint32_t visited = 0;
    pool.for_each([&visited](Handle<DummyTag>, int&) { ++visited; });
    ASTRAL_CHECK(visited == pool.size());
}

ASTRAL_TEST(core_math_projections_and_geometry) {
    using namespace astral::math;
    const Quat rot = Quat::from_axis_angle(Vec3::unit_y(), kHalfPi);
    const Vec3 rotated = rot.rotate(Vec3::unit_x());
    ASTRAL_CHECK_NEAR(rotated.x, 0.0f, 1.0e-5f);
    ASTRAL_CHECK_NEAR(rotated.z, -1.0f, 1.0e-5f);

    // Antipodal slerp takes shortest arc cleanly
    const Quat qa = Quat::identity();
    const Quat qb{0.0f, 0.0f, 0.0f, -1.0f};
    const Quat mid = Quat::slerp(qa, qb, 0.5f);
    ASTRAL_CHECK_NEAR(std::fabs(mid.w), 1.0f, 1.0e-5f);

    const Mat4 trs = Mat4::trs({3.0f, -2.0f, 5.0f}, rot, {2.0f, 1.5f, 0.5f});
    const Mat4 prod = trs * trs.inverse();
    for (size_t c = 0; c < 4U; ++c) {
        const float col[4] = {prod.cols[c].x, prod.cols[c].y, prod.cols[c].z, prod.cols[c].w};
        for (size_t r = 0; r < 4U; ++r) {
            ASTRAL_CHECK_NEAR(col[r], (c == r ? 1.0f : 0.0f), 1.0e-4f);
        }
    }

    // Reverse-Z infinite, finite, and orthographic projections
    const Mat4 proj_inf = Mat4::perspective_reverse_z_inf_rh(radians(60.0f), 16.0f / 9.0f, 0.1f);
    const Vec4 near_c = proj_inf * Vec4{0.0f, 0.0f, -0.1f, 1.0f};
    ASTRAL_CHECK_NEAR(near_c.z / near_c.w, 1.0f, 1.0e-5f);

    const Mat4 proj_fin = Mat4::perspective_reverse_z_rh(radians(60.0f), 1.0f, 0.1f, 100.0f);
    const Vec4 fn = proj_fin * Vec4{0.0f, 0.0f, -0.1f, 1.0f};
    const Vec4 ff = proj_fin * Vec4{0.0f, 0.0f, -100.0f, 1.0f};
    ASTRAL_CHECK_NEAR(fn.z / fn.w, 1.0f, 1.0e-5f);
    ASTRAL_CHECK_NEAR(ff.z / ff.w, 0.0f, 1.0e-5f);

    const Mat4 ortho = Mat4::ortho_reverse_z_rh(-10.0f, 10.0f, -10.0f, 10.0f, 1.0f, 51.0f);
    ASTRAL_CHECK_NEAR((ortho * Vec4{0.0f, 0.0f, -1.0f, 1.0f}).z, 1.0f, 1.0e-5f);
    ASTRAL_CHECK_NEAR((ortho * Vec4{0.0f, 0.0f, -51.0f, 1.0f}).z, 0.0f, 1.0e-5f);

    const Mat4 view = Mat4::look_at_rh({0.0f, 0.0f, 5.0f}, {0.0f, 0.0f, 0.0f}, Vec3::unit_y());
    const Frustum frust = Frustum::from_view_proj(proj_inf * view, true);
    // planes[2] = Bottom (normal points +Y), planes[3] = Top (normal points -Y)
    ASTRAL_CHECK(frust.planes[2].normal.y > 0.0f);
    ASTRAL_CHECK(frust.planes[3].normal.y < 0.0f);
    ASTRAL_CHECK(frust.intersects_aabb(AABB{{-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}}));
    ASTRAL_CHECK(!frust.intersects_sphere(Sphere{{0.0f, 0.0f, 10.0f}, 0.5f}));

    const Transform parent{{1.0f, 0.0f, 0.0f}, rot, {2.0f, 2.0f, 2.0f}};
    const Transform child{{1.0f, 0.0f, 0.0f}, Quat::identity(), Vec3::one()};
    const Transform world = parent.combine(child);
    ASTRAL_CHECK_NEAR(world.position.x, 1.0f, 1.0e-5f);
    ASTRAL_CHECK_NEAR(world.position.z, -2.0f, 1.0e-5f);

    const Ray ray{{0.0f, 0.0f, 5.0f}, {0.0f, 0.0f, -1.0f}};
    ASTRAL_CHECK_NEAR(ray.intersect_sphere(Sphere{Vec3::zero(), 1.0f}).value_or(-1.0f), 4.0f,
                      1.0e-5f);
}

ASTRAL_TEST(core_reflection_json_and_binary_edge_cases) {
    using namespace astral::core;
    TypeRegistry reg;
    reg.register_reflected<SampleMode>();
    reg.register_reflected<NestedParams>();
    const TypeDescriptor& desc = reg.register_reflected<SampleComponent>();

    SampleComponent src;
    src.enabled = false;
    src.score = 12500;
    src.big_id = 0xFEDCBA9876543210ULL;
    src.speed = 42.5f;
    src.label = "bumper_\x01_\"top\"";
    src.velocity = {1.5f, -2.25f, 3.75f};
    src.xform.position = {10.0f, 0.5f, -4.0f};
    src.mesh_id = AssetId::from_path("assets/bumper.glb", 1U);
    src.mode = SampleMode::Reverse; // Signed negative enum value (-1)
    src.params = NestedParams{125.5f, 9U};

    // JSON round-trip (including nested reflected struct, signed enum, control-char escaping)
    JsonWriteVisitor jw;
    ASTRAL_REQUIRE(jw.visit_reflected(desc, &src, &reg));
    const std::string json_text = dump_json(jw.root(), true);
    const auto parsed = parse_json(json_text);
    ASTRAL_REQUIRE(parsed.ok());

    SampleComponent from_json;
    JsonReadVisitor jr(parsed.value());
    ASTRAL_REQUIRE(jr.visit_reflected(desc, &from_json, &reg));
    ASTRAL_CHECK(from_json.big_id == src.big_id);
    ASTRAL_CHECK(from_json.label == src.label);
    ASTRAL_CHECK(from_json.mode == SampleMode::Reverse);
    ASTRAL_CHECK_NEAR(from_json.params.stiffness, 125.5f, 1.0e-5f);
    ASTRAL_CHECK(from_json.params.bounces == 9U);

    // Unicode \uXXXX + surrogate pair + strict RFC 8259 rejections + non-finite float safety
    const auto uni = parse_json("{\"s\":\"\\u0041\\uD83D\\uDE00\"}");
    ASTRAL_REQUIRE(uni.ok());
    ASTRAL_CHECK(uni.value().find("s")->as_string() == "A\xF0\x9F\x98\x80");
    ASTRAL_CHECK(!parse_json("01").ok());
    ASTRAL_CHECK(!parse_json("1.").ok());
    ASTRAL_CHECK(!parse_json("-.5").ok());
    ASTRAL_CHECK(dump_json(JsonValue(std::numeric_limits<double>::quiet_NaN())) == "null");
    ASTRAL_CHECK(JsonValue(std::numeric_limits<double>::infinity()).as_int(99) == 99);

    // Bad u64 strings / negative numbers must return false (never throw!)
    const auto bad_u64 = parse_json("{\"a\":\"not_a_num\",\"b\":\"123abc\",\"c\":-5}");
    ASTRAL_REQUIRE(bad_u64.ok());
    JsonReadVisitor bad_jr(bad_u64.value());
    uint64_t out_u64 = 77;
    ASTRAL_CHECK(!bad_jr.visit_u64("a", out_u64));
    ASTRAL_CHECK(!bad_jr.visit_u64("b", out_u64));
    ASTRAL_CHECK(!bad_jr.visit_u64("c", out_u64));
    ASTRAL_CHECK(out_u64 == 77);

    // Binary round-trip + bad magic / truncated stream rejection
    BinaryWriteVisitor bw;
    ASTRAL_REQUIRE(bw.visit_reflected(desc, &src, &reg));
    SampleComponent from_bin;
    BinaryReadVisitor br(bw.bytes());
    ASTRAL_REQUIRE(br.valid());
    ASTRAL_REQUIRE(br.visit_reflected(desc, &from_bin, &reg));
    ASTRAL_CHECK(from_bin.mode == SampleMode::Reverse);
    ASTRAL_CHECK(from_bin.params.bounces == 9U);

    const std::array<uint8_t, 8> bad_magic{0, 1, 2, 3, 4, 5, 6, 7};
    BinaryReadVisitor bad_br(bad_magic);
    ASTRAL_CHECK(!bad_br.valid());
    int32_t dummy = 0;
    ASTRAL_CHECK(!bad_br.visit_i32("x", dummy));
}

ASTRAL_TEST(core_job_system_workers_fallbacks_and_stress) {
    using namespace astral::core;

    // 1. Single-threaded deterministic mode
    {
        JobSystem inline_jobs(JobSystemDesc{0U, 0U, 0U});
        int sum = 0;
        inline_jobs.parallel_for(100U, 10U, [&](uint32_t b, uint32_t e, uint32_t) {
            for (uint32_t i = b; i < e; ++i) {
                sum += static_cast<int>(i);
            }
        });
        ASTRAL_CHECK(sum == 4950);
    }

    // 2. Fallback when compute > 0 but async == 0 and io == 0 (must never deadlock!)
    {
        JobSystem fallback_jobs(JobSystemDesc{2U, 0U, 0U});
        JobCounter ctr;
        std::atomic<int> hits{0};
        fallback_jobs.dispatch([&hits]() { hits.fetch_add(1); }, &ctr, JobPool::AsyncCompute);
        fallback_jobs.dispatch([&hits]() { hits.fetch_add(10); }, &ctr, JobPool::Io);
        fallback_jobs.wait(ctr);
        ASTRAL_CHECK(hits.load() == 11);
    }

    // 3. Multi-threaded work-stealing + per-worker non-colliding index + >4096 deque wrap stress
    JobSystem jobs(JobSystemDesc{4U, 1U, 1U});
    constexpr uint32_t kSlots = 5U; // 0..3 workers + slot 4 for main cooperative caller
    std::array<std::atomic<int>, kSlots> active_per_slot{};
    std::atomic<int> collisions{0};
    std::atomic<uint64_t> total{0};

    constexpr uint32_t kCount = 100'000U;
    jobs.parallel_for(kCount, 16U, [&](uint32_t begin, uint32_t end, uint32_t worker_idx) {
        if (worker_idx >= kSlots) {
            collisions.fetch_add(1);
            return;
        }
        if (active_per_slot[worker_idx].fetch_add(1, std::memory_order_acq_rel) != 0) {
            collisions.fetch_add(1);
        }
        uint64_t local = 0;
        for (uint32_t i = begin; i < end; ++i) {
            local += i;
        }
        total.fetch_add(local, std::memory_order_relaxed);
        active_per_slot[worker_idx].fetch_sub(1, std::memory_order_acq_rel);
    });
    const uint64_t expected = (static_cast<uint64_t>(kCount) * (kCount - 1U)) / 2U;
    ASTRAL_CHECK(total.load() == expected);
    ASTRAL_CHECK(collisions.load() == 0);

    // Nested cooperative wait stress
    JobCounter outer;
    std::atomic<int> nested_done{0};
    for (int i = 0; i < 16; ++i) {
        jobs.dispatch(
            [&jobs, &nested_done]() {
                JobCounter inner;
                for (int j = 0; j < 8; ++j) {
                    jobs.dispatch([&nested_done]() { nested_done.fetch_add(1); }, &inner,
                                  JobPool::Compute);
                }
                jobs.wait(inner);
            },
            &outer, JobPool::Compute);
    }
    jobs.wait(outer);
    ASTRAL_CHECK(nested_done.load() == 128);
}

ASTRAL_TEST_MAIN()
