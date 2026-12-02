#pragma once

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace astral::test {

struct TestCase {
    std::string_view name;
    void (*fn)();
};

struct TestContext {
    std::atomic<int> checks{0};
    std::atomic<int> failures{0};
    std::mutex io_mutex;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

inline TestContext& current_context() {
    static TestContext ctx;
    return ctx;
}

struct TestRegistrar {
    TestRegistrar(std::string_view name, void (*fn)()) { registry().push_back(TestCase{name, fn}); }
};

struct RequireFailed : std::exception {
    const char* what() const noexcept override { return "ASTRAL_REQUIRE failed"; }
};

inline void record_check(bool ok, const char* expr, const char* file, int line, bool fatal) {
    auto& ctx = current_context();
    ctx.checks.fetch_add(1, std::memory_order_relaxed);
    if (!ok) {
        ctx.failures.fetch_add(1, std::memory_order_relaxed);
        {
            std::scoped_lock lock(ctx.io_mutex);
            std::cerr << "  [FAIL] " << file << ":" << line << ": " << expr << "\n";
        }
        if (fatal) {
            throw RequireFailed{};
        }
    }
}

inline int run_all(int argc, char** argv) {
    std::string_view filter;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--filter") {
            filter = argv[i + 1];
        }
    }

    int total_tests = 0;
    int failed_tests = 0;
    for (const auto& tc : registry()) {
        if (!filter.empty() && tc.name.find(filter) == std::string_view::npos) {
            continue;
        }
        ++total_tests;
        auto& ctx = current_context();
        const int before = ctx.failures.load(std::memory_order_relaxed);
        try {
            tc.fn();
        } catch (const RequireFailed&) {
            // Failure already recorded.
        } catch (const std::exception& ex) {
            ctx.failures.fetch_add(1, std::memory_order_relaxed);
            std::scoped_lock lock(ctx.io_mutex);
            std::cerr << "  [EXCEPTION] " << tc.name << ": " << ex.what() << "\n";
        } catch (...) {
            ctx.failures.fetch_add(1, std::memory_order_relaxed);
            std::scoped_lock lock(ctx.io_mutex);
            std::cerr << "  [EXCEPTION] " << tc.name << ": unknown exception\n";
        }
        if (ctx.failures.load(std::memory_order_relaxed) > before) {
            ++failed_tests;
            std::cerr << "[FAIL] " << tc.name << "\n";
        } else {
            std::cout << "[PASS] " << tc.name << "\n";
        }
    }

    if (!filter.empty() && total_tests == 0) {
        std::cerr << "[ERROR] Filter '" << filter << "' matched 0 tests.\n";
        return 1;
    }

    std::cout << "Summary: " << (total_tests - failed_tests) << "/" << total_tests
              << " tests passed (" << current_context().checks.load(std::memory_order_relaxed)
              << " checks).\n";
    return failed_tests == 0 ? 0 : 1;
}

} // namespace astral::test

#define ASTRAL_TEST_CONCAT_IMPL(a, b) a##b
#define ASTRAL_TEST_CONCAT(a, b) ASTRAL_TEST_CONCAT_IMPL(a, b)

#define ASTRAL_TEST(test_name)                                                                     \
    static void ASTRAL_TEST_CONCAT(astral_test_fn_, __LINE__)();                                   \
    static const ::astral::test::TestRegistrar ASTRAL_TEST_CONCAT(astral_test_reg_, __LINE__)(     \
        #test_name, &ASTRAL_TEST_CONCAT(astral_test_fn_, __LINE__));                               \
    static void ASTRAL_TEST_CONCAT(astral_test_fn_, __LINE__)()

#define ASTRAL_CHECK(expr)                                                                         \
    ::astral::test::record_check(static_cast<bool>(expr), #expr, __FILE__, __LINE__, false)
#define ASTRAL_REQUIRE(expr)                                                                       \
    ::astral::test::record_check(static_cast<bool>(expr), #expr, __FILE__, __LINE__, true)
#define ASTRAL_CHECK_NEAR(a, b, eps)                                                               \
    ::astral::test::record_check(std::fabs(static_cast<double>(a) - static_cast<double>(b)) <=     \
                                     static_cast<double>(eps),                                     \
                                 #a " ~= " #b, __FILE__, __LINE__, false)

#define ASTRAL_TEST_MAIN()                                                                         \
    int main(int argc, char** argv) {                                                              \
        return ::astral::test::run_all(argc, argv);                                                \
    }
