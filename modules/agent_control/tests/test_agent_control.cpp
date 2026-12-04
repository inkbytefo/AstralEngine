#include "astral/agent_control/protocol.hpp"
#include "astral/agent_control/registry.hpp"
#include "astral/agent_control/server.hpp"
#include "astral/agent_control/status.hpp"
#include "astral/core/reflect.hpp"
#include "astral/world/components.hpp"
#include "astral/world/world.hpp"

#include "astral_test.hpp"

#include <atomic>
#include <chrono>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

struct TestBumper {
    int32_t score = 100;
    float impulse = 12.5f;
    int32_t readonly_id = 7;
};

struct ZeroSizedTag {};

enum class BumperMode : int32_t { Passive = 0, Active = 1 };

ASTRAL_REFLECT_STRUCT(TestBumper, "TestBumper", ASTRAL_FIELD(TestBumper, score),
                      ASTRAL_FIELD_ATTR(TestBumper, impulse,
                                        astral::core::FieldAttr::range(0.0, 100.0)),
                      ASTRAL_FIELD_ATTR(TestBumper, readonly_id,
                                        astral::core::FieldAttr::read_only()));

ASTRAL_REFLECT_ENUM(BumperMode, "BumperMode", astral::core::EnumEntry{"Passive", 0},
                    astral::core::EnumEntry{"Active", 1});

namespace {

#ifdef _WIN32
using TestSocket = SOCKET;
constexpr TestSocket kInvalidTestSock = INVALID_SOCKET;
void close_test_sock(TestSocket s) noexcept {
    if (s != INVALID_SOCKET) {
        closesocket(s);
    }
}
#else
using TestSocket = int;
constexpr TestSocket kInvalidTestSock = -1;
void close_test_sock(TestSocket s) noexcept {
    if (s >= 0) {
        ::close(s);
    }
}
#endif

struct ScopedWsa {
    ScopedWsa() {
#ifdef _WIN32
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    }
    ~ScopedWsa() {
#ifdef _WIN32
        WSACleanup();
#endif
    }
};

[[nodiscard]] TestSocket connect_loopback(uint16_t port) {
    const TestSocket sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == kInvalidTestSock) {
        return kInvalidTestSock;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    if (::connect(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        close_test_sock(sock);
        return kInvalidTestSock;
    }
    return sock;
}

[[nodiscard]] std::string tcp_exchange(uint16_t port, std::string_view payload) {
    ScopedWsa wsa;
    const TestSocket sock = connect_loopback(port);
    if (sock == kInvalidTestSock) {
        return {};
    }
    std::string reply;
#ifdef _WIN32
    ::send(sock, payload.data(), static_cast<int>(payload.size()), 0);
    ::shutdown(sock, SD_SEND);
    char buf[4096];
    int n = 0;
    while ((n = ::recv(sock, buf, sizeof(buf), 0)) > 0) {
        reply.append(buf, static_cast<size_t>(n));
    }
#else
    (void)::send(sock, payload.data(), payload.size(), 0);
    ::shutdown(sock, SHUT_WR);
    char buf[4096];
    ssize_t n = 0;
    while ((n = ::recv(sock, buf, sizeof(buf), 0)) > 0) {
        reply.append(buf, static_cast<size_t>(n));
    }
#endif
    close_test_sock(sock);
    return reply;
}

} // namespace

ASTRAL_TEST(agent_protocol_errors_id_preservation_and_notifications) {
    using namespace astral::agent_control;

    auto bad_json = parse_rpc_request("{not valid json");
    ASTRAL_CHECK(!bad_json);
    ASTRAL_CHECK(bad_json.error().code == RpcErrorCode::kParseError);

    // Valid 'id' must be preserved on -32602 Invalid Params and -32600 Invalid Request (B7).
    AgentServer server;
    const RpcResponse bad_params = server.handle_raw_request(
        R"({"jsonrpc":"2.0","id":42,"method":"world.spawn","params":"not_an_object"})");
    ASTRAL_CHECK(bad_params.is_error);
    ASTRAL_CHECK(bad_params.error.code == RpcErrorCode::kInvalidParams);
    ASTRAL_CHECK(bad_params.id.as_int() == 42);

    // Notifications must NEVER produce responses, even for ping or queue timeout (B7).
    AgentServerConfig short_cfg;
    short_cfg.request_timeout_ms = 20U;
    ASTRAL_REQUIRE(server.start(short_cfg).ok());
    const RpcResponse notif_ping =
        server.handle_raw_request(R"({"jsonrpc":"2.0","method":"ping"})");
    ASTRAL_CHECK(notif_ping.is_notification_ack);
    const RpcResponse notif_timeout =
        server.handle_raw_request(R"({"jsonrpc":"2.0","method":"world.spawn","params":{}})");
    ASTRAL_CHECK(notif_timeout.is_notification_ack);
    server.stop();

    CommandRegistry reg;
    register_builtin_engine_methods(reg);
    reg.register_method(
        MethodSpec{.name = "test.throw", .description = "throws", .main_thread = false},
        [](const astral::core::JsonValue&,
           const RpcContext&) -> astral::core::Result<astral::core::JsonValue, RpcError> {
            throw std::runtime_error("boom");
        });
    const RpcContext ctx{nullptr, nullptr, nullptr, &reg};
    auto req = parse_rpc_request(R"({"jsonrpc":"2.0","id":7,"method":"test.throw"})");
    ASTRAL_REQUIRE(req.ok());
    const RpcResponse resp = reg.dispatch(req.value(), ctx);
    ASTRAL_CHECK(resp.is_error);
    ASTRAL_CHECK(resp.error.code == RpcErrorCode::kInternalError);
    ASTRAL_CHECK(resp.error.message == "boom");
}

ASTRAL_TEST(agent_script_world_reflection_zst_validation_and_bounds) {
    using namespace astral::agent_control;
    using namespace astral::world;
    using namespace astral::core;

    World world;
    TypeRegistry types;
    register_core_components(types);
    types.register_reflected<TestBumper>();
    types.register_reflected<BumperMode>();

    // Register a zero-sized dynamic tag component (B8).
    TypeDescriptor zst_desc;
    zst_desc.id = fnv1a_64("ZeroSizedTag");
    zst_desc.name = "ZeroSizedTag";
    zst_desc.size = 0U;
    zst_desc.alignment = 1U;
    zst_desc.is_trivially_relocatable = true;
    types.register_type(zst_desc);

    // Register a mismatched-layout component in World vs TypeRegistry (B10).
    ComponentMeta mismatch_meta;
    mismatch_meta.name = "MismatchComp";
    mismatch_meta.size = 4U;
    mismatch_meta.alignment = 4U;
    mismatch_meta.is_trivially_relocatable = true;
    (void)world.register_dynamic_component(mismatch_meta);
    TypeDescriptor mismatch_desc;
    mismatch_desc.id = fnv1a_64("MismatchComp");
    mismatch_desc.name = "MismatchComp";
    mismatch_desc.size = 32U;
    mismatch_desc.alignment = 4U;
    mismatch_desc.is_trivially_relocatable = true;
    types.register_type(mismatch_desc);

    AgentServer server;
    EngineStatusSnapshot snap;
    snap.frame_index = 42U;
    snap.active_scene = "cornell_box";
    server.status().publish(snap);

    const std::string script = R"(
        {"jsonrpc":"2.0","id":1,"method":"engine.status"}
        {"jsonrpc":"2.0","id":2,"method":"world.spawn","params":{"name":"bumper_left","components":{"TestBumper":{"score":250,"impulse":20.0},"ZeroSizedTag":{}}}}
        {"jsonrpc":"2.0","id":3,"method":"world.query","params":{"with":["TestBumper"],"include_data":true}}
    )";

    const auto responses = server.execute_script_lines(script, world, types);
    ASTRAL_REQUIRE(responses.size() == 3U);
    ASTRAL_CHECK(!responses[0].is_error);
    ASTRAL_CHECK(responses[0].result.find("frame_index")->as_int() == 42);
    ASTRAL_CHECK(!responses[1].is_error);
    const int64_t entity_id = responses[1].result.find("entity")->as_int();
    ASTRAL_CHECK(world.entity_count() == 1U);

    // Partial update preserves untouched fields; ZST get returns {}; bad mutations rejected
    // (B8/B9/B10/N3).
    const std::string checks =
        std::string(
            R"({"jsonrpc":"2.0","id":4,"method":"world.set_component","params":{"entity":)") +
        std::to_string(entity_id) + R"(,"component":"TestBumper","value":{"score":999}}})" + "\n" +
        R"({"jsonrpc":"2.0","id":5,"method":"world.get_component","params":{"entity":)" +
        std::to_string(entity_id) + R"(,"component":"TestBumper"}})" + "\n" +
        R"({"jsonrpc":"2.0","id":6,"method":"world.get_component","params":{"entity":)" +
        std::to_string(entity_id) + R"(,"component":"ZeroSizedTag"}})" + "\n" +
        R"({"jsonrpc":"2.0","id":7,"method":"world.set_component","params":{"entity":)" +
        std::to_string(entity_id) + R"(,"component":"TestBumper","value":{"readonly_id":5}}})" +
        "\n" + R"({"jsonrpc":"2.0","id":8,"method":"world.set_component","params":{"entity":)" +
        std::to_string(entity_id) + R"(,"component":"TestBumper","value":{"score":"bad"}}})" +
        "\n" + R"({"jsonrpc":"2.0","id":9,"method":"world.set_component","params":{"entity":)" +
        std::to_string(entity_id) + R"(,"component":"BumperMode","value":{}}})" + "\n" +
        R"({"jsonrpc":"2.0","id":10,"method":"world.set_component","params":{"entity":)" +
        std::to_string(entity_id) + R"(,"component":"MismatchComp","value":{}}})" + "\n" +
        R"({"jsonrpc":"2.0","id":11,"method":"world.despawn","params":{"entity":{"index":4294967296,"generation":1}}})" +
        "\n" + R"({"jsonrpc":"2.0","id":12,"method":"world.query","params":{"with":"TestBumper"}})";

    const auto r = server.execute_script_lines(checks, world, types);
    ASTRAL_REQUIRE(r.size() == 9U);
    ASTRAL_CHECK(!r[0].is_error);
    ASTRAL_CHECK(!r[1].is_error && r[1].result.find("score")->as_int() == 999);
    ASTRAL_CHECK_NEAR(r[1].result.find("impulse")->as_double(), 20.0, 1.0e-4);
    ASTRAL_CHECK(!r[2].is_error && r[2].result.is_object()); // ZeroSizedTag get -> {}
    ASTRAL_CHECK(r[3].is_error && r[3].error.code == RpcErrorCode::kInvalidParams); // ReadOnly
    ASTRAL_CHECK(r[4].is_error && r[4].error.code == RpcErrorCode::kInvalidParams); // Type mismatch
    ASTRAL_CHECK(r[5].is_error && r[5].error.code == RpcErrorCode::kInvalidParams); // Enum rejected
    ASTRAL_CHECK(r[6].is_error &&
                 r[6].error.code == RpcErrorCode::kInternalError); // Layout mismatch
    ASTRAL_CHECK(r[7].is_error && r[7].error.code == RpcErrorCode::kInvalidParams); // > UINT32_MAX!
    ASTRAL_CHECK(world.entity_count() == 1U); // Entity 0 was NOT despawned by truncated index!
    ASTRAL_CHECK(r[8].is_error && r[8].error.code == RpcErrorCode::kInvalidParams); // Bad 'with'
}

ASTRAL_TEST(agent_mcp_stdio_framing_header_order_caps_and_resources) {
    using namespace astral::agent_control;

    AgentServer server;
    EngineStatusSnapshot snap;
    snap.frame_index = 99U;
    snap.is_headless = true;
    server.status().publish(snap);

    AgentServerConfig cap_cfg;
    cap_cfg.max_body_bytes = 256U;
    ASTRAL_REQUIRE(server.start(cap_cfg).ok());

    const std::string call_body =
        R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"engine.status","arguments":null}})";
    const std::string oversized(400U, 'a');

    std::ostringstream input;
    input << R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})" << "\n";
    input << R"({"jsonrpc":"2.0","method":"notifications/initialized"})" << "\n";
    input << R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})" << "\n";
    // Content-Type BEFORE Content-Length (B6) + null arguments (N4)!
    input << "Content-Type: application/vscode-jsonrpc; charset=utf-8\r\n"
          << "Content-Length: " << call_body.size() << "\r\n\r\n"
          << call_body;
    input << R"({"jsonrpc":"2.0","id":4,"method":"resources/list"})" << "\n";
    input
        << R"({"jsonrpc":"2.0","id":5,"method":"resources/read","params":{"uri":"astral://engine/status"}})"
        << "\n";
    input << oversized << "\n";

    std::istringstream in(input.str());
    std::ostringstream out;
    server.serve_stream_blocking(in, out);
    server.stop();

    const std::string wire = out.str();
    ASTRAL_CHECK(wire.find(R"("protocolVersion":"2024-11-05")") != std::string::npos);
    ASTRAL_CHECK(wire.find(R"("world.spawn")") != std::string::npos);
    ASTRAL_CHECK(wire.find(R"("required":["entity","component"])") != std::string::npos);
    ASTRAL_CHECK(wire.find("Content-Length:") != std::string::npos);
    ASTRAL_CHECK(wire.find(R"("frame_index":99)") != std::string::npos);
    ASTRAL_CHECK(wire.find("astral://engine/status") != std::string::npos);
    ASTRAL_CHECK(wire.find("maximum payload size") != std::string::npos);
}

ASTRAL_TEST(agent_tcp_marshaling_idle_timeout_limits_and_restart) {
    using namespace astral::agent_control;
    using namespace astral::world;
    using namespace astral::core;

    World world;
    TypeRegistry types;
    register_core_components(types);

    AgentServer server;
    EngineStatusSnapshot snap;
    snap.frame_index = 7U;
    server.status().publish(snap);

    AgentServerConfig cfg;
    cfg.enable_tcp = true;
    cfg.tcp_port = 0U;
    cfg.max_clients = 2U;
    cfg.max_body_bytes = 512U;
    cfg.request_timeout_ms = 120U;
    cfg.client_idle_timeout_ms = 400U;
    ASTRAL_REQUIRE(server.start(cfg).ok());
    const uint16_t port = server.bound_tcp_port();
    ASTRAL_REQUIRE(port != 0U);

    // 1. Health & off-thread status.
    ASTRAL_CHECK(
        tcp_exchange(port, "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n").find("200 OK") !=
        std::string::npos);

    // 2. Oversized HTTP Content-Length -> 413, and oversized raw TCP line -> -32600 (B6).
    ASTRAL_CHECK(
        tcp_exchange(port, "POST / HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 9999\r\n\r\n{}")
            .find("413 Payload Too Large") != std::string::npos);
    const std::string big_line = std::string("{\"pad\":\"") + std::string(700U, 'x') + "\"}\n";
    ASTRAL_CHECK(tcp_exchange(port, big_line).find("-32600") != std::string::npos);

    // 3. Slowloris idle client is evicted after client_idle_timeout_ms (B3).
    {
        ScopedWsa wsa;
        const TestSocket idle1 = connect_loopback(port);
        const TestSocket idle2 = connect_loopback(port);
        ASTRAL_REQUIRE(idle1 != kInvalidTestSock && idle2 != kInvalidTestSock);
        // Wait for server to accept both, then verify a 3rd client sees 503.
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        const std::string busy = tcp_exchange(port, "GET /health HTTP/1.1\r\n\r\n");
        ASTRAL_CHECK(busy.find("503 Service Unavailable") != std::string::npos);
        // Wait past idle timeout -> server evicts idle1 & idle2 cleanly!
        std::this_thread::sleep_for(std::chrono::milliseconds(550));
        ASTRAL_CHECK(tcp_exchange(port, "GET /health HTTP/1.1\r\n\r\n").find("200 OK") !=
                     std::string::npos);
        close_test_sock(idle1);
        close_test_sock(idle2);
    }

    // 4. Main-thread marshaling + restart safety (B2).
    std::atomic<bool> pumping{true};
    std::thread main_loop([&]() {
        while (pumping.load(std::memory_order_acquire)) {
            server.pump_main_thread(world, types);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });

    const std::string spawn_body =
        R"({"jsonrpc":"2.0","id":12,"method":"world.spawn","params":{"name":"ball"}})";
    const std::string spawn_http = "POST / HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: " +
                                   std::to_string(spawn_body.size()) + "\r\n\r\n" + spawn_body;
    ASTRAL_CHECK(tcp_exchange(port, spawn_http).find(R"("index":0)") != std::string::npos);

    // Restart server while main_loop is actively calling pump_main_thread() — must never UAF (B2)!
    server.stop();
    ASTRAL_REQUIRE(server.start(cfg).ok());
    const uint16_t port2 = server.bound_tcp_port();
    ASTRAL_CHECK(tcp_exchange(port2, R"({"jsonrpc":"2.0","id":13,"method":"engine.ping"})"
                                     "\n")
                     .find(R"("pong":true)") != std::string::npos);

    pumping.store(false, std::memory_order_release);
    main_loop.join();
    server.stop();
    ASTRAL_CHECK(!server.is_running());
    ASTRAL_CHECK(world.entity_count() == 1U);

    // 5. enable_stdio = true must stop promptly without deadlocking on stdin (B1).
    AgentServerConfig stdio_cfg;
    stdio_cfg.enable_stdio = true;
    ASTRAL_REQUIRE(server.start(stdio_cfg).ok());
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    server.stop();
    ASTRAL_CHECK(!server.is_running());
}

ASTRAL_TEST(agent_control_v3_try_dispatch_off_thread) {
    using namespace astral;
    using namespace astral::agent_control;

    CommandRegistry reg;
    int off_calls = 0;
    int main_calls = 0;
    reg.register_method(
        MethodSpec{"test.off", "off thread", core::JsonValue::Object{}, false},
        [&](const core::JsonValue&, const RpcContext&) -> core::Result<core::JsonValue, RpcError> {
            ++off_calls;
            return core::JsonValue(core::JsonValue::Object{{"ok", true}});
        });
    reg.register_method(
        MethodSpec{"test.main", "main thread", core::JsonValue::Object{}, true},
        [&](const core::JsonValue&, const RpcContext&) -> core::Result<core::JsonValue, RpcError> {
            ++main_calls;
            return core::JsonValue(core::JsonValue::Object{{"ok", true}});
        });

    world::World w;
    core::TypeRegistry types;
    const RpcContext ctx{&w, &types, nullptr, &reg};
    RpcResponse resp{};

    RpcRequest req_main{core::JsonValue(1), "test.main", core::JsonValue::Object{}, true};
    ASTRAL_CHECK(!reg.try_dispatch_off_thread(req_main, ctx, resp));
    RpcRequest mcp_main{
        core::JsonValue(2), "tools/call",
        core::JsonValue(core::JsonValue::Object{{"name", "test.main"}, {"arguments", {}}}), true};
    ASTRAL_CHECK(!reg.try_dispatch_off_thread(mcp_main, ctx, resp));
    ASTRAL_CHECK(main_calls == 0);

    RpcRequest req_off{core::JsonValue(3), "test.off", core::JsonValue::Object{}, true};
    ASTRAL_CHECK(reg.try_dispatch_off_thread(req_off, ctx, resp));
    ASTRAL_CHECK(!resp.is_error);
    RpcRequest mcp_off{
        core::JsonValue(4), "tools/call",
        core::JsonValue(core::JsonValue::Object{{"name", "test.off"}, {"arguments", {}}}), true};
    ASTRAL_CHECK(reg.try_dispatch_off_thread(mcp_off, ctx, resp));
    ASTRAL_CHECK(!resp.is_error);
    ASTRAL_CHECK(off_calls == 2);

    RpcRequest req_missing{core::JsonValue(5), "test.missing", core::JsonValue::Object{}, true};
    ASTRAL_CHECK(reg.try_dispatch_off_thread(req_missing, ctx, resp));
    ASTRAL_CHECK(resp.is_error);
    ASTRAL_CHECK(resp.error.code == RpcErrorCode::kMethodNotFound);

    // NOTE #3: Off-thread tools/call notification preserves handler side effects.
    RpcRequest notify_off{
        core::JsonValue(nullptr), "tools/call",
        core::JsonValue(core::JsonValue::Object{{"name", "test.off"}, {"arguments", {}}}), false};
    ASTRAL_CHECK(reg.try_dispatch_off_thread(notify_off, ctx, resp));
    ASTRAL_CHECK(resp.is_notification_ack);
    ASTRAL_CHECK(off_calls == 3);

    // Blocking #7: resources/read returns kNotReady on missing backing method without re-lookup
    // race, yields false when registered main_thread=true, and succeeds when main_thread=false.
    RpcRequest res_read{
        core::JsonValue(6), "resources/read",
        core::JsonValue(core::JsonValue::Object{{"uri", "astral://world/entities"}}), true};
    ASTRAL_CHECK(reg.try_dispatch_off_thread(res_read, ctx, resp));
    ASTRAL_CHECK(resp.is_error && resp.error.code == RpcErrorCode::kNotReady);

    reg.register_method(
        MethodSpec{"world.list_entities", "entities", core::JsonValue::Object{}, true},
        [](const core::JsonValue&, const RpcContext&) -> core::Result<core::JsonValue, RpcError> {
            return core::JsonValue(core::JsonValue::Object{{"entities", core::JsonValue::Array{}}});
        });
    ASTRAL_CHECK(!reg.try_dispatch_off_thread(res_read, ctx, resp));

    reg.register_method(
        MethodSpec{"world.list_entities", "entities", core::JsonValue::Object{}, false},
        [](const core::JsonValue&, const RpcContext&) -> core::Result<core::JsonValue, RpcError> {
            return core::JsonValue(core::JsonValue::Object{{"entities", core::JsonValue::Array{}}});
        });
    ASTRAL_CHECK(reg.try_dispatch_off_thread(res_read, ctx, resp));
    ASTRAL_CHECK(!resp.is_error);
    ASTRAL_CHECK(resp.result.find("contents") != nullptr);
}

ASTRAL_TEST_MAIN()
