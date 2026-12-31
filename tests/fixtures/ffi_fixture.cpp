#include <cstdint>
#include <cstring>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

#if defined(_WIN32)
#define RAVEN_TEST_EXPORT __declspec(dllexport)
#else
#define RAVEN_TEST_EXPORT __attribute__((visibility("default")))
#endif

extern "C" {
RAVEN_TEST_EXPORT std::int64_t raven_test_strlen(const char* value) {
    return static_cast<std::int64_t>(std::strlen(value));
}

RAVEN_TEST_EXPORT std::int64_t raven_test_constant() {
    return 42;
}

RAVEN_TEST_EXPORT double raven_test_multiply(double a, double b) {
    return a * b;
}

RAVEN_TEST_EXPORT std::int64_t raven_test_block(const char* directory) {
    const std::filesystem::path dir(directory);
    {
        std::ofstream started(dir / "started");
        if (!started) return -1;
        started << "ready";
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        if (std::filesystem::exists(dir / "release")) return 42;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return -2;
}
}
