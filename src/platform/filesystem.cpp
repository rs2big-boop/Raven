#include "raven/platform/filesystem.hpp"
#include <filesystem>
#include <cstdlib>
#include <random>

#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>
#else
#include <unistd.h> // mkdtemp is declared here on Darwin
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

namespace raven::platform {

namespace fs = std::filesystem;

bool fs_exists(const std::string& path) {
    std::error_code ec;
    return fs::exists(path, ec);
}

bool fs_is_directory(const std::string& path) {
    std::error_code ec;
    return fs::is_directory(path, ec);
}

bool fs_create_dir(const std::string& path) {
    std::error_code ec;
    return fs::create_directories(path, ec);
}

bool fs_remove(const std::string& path) {
    std::error_code ec;
    return fs::remove_all(path, ec) > 0;
}

std::vector<std::string> fs_list_dir(const std::string& path) {
    std::vector<std::string> entries;
    std::error_code ec;
    if (!fs::exists(path, ec)) return entries;
    for (const auto& entry : fs::directory_iterator(path, ec)) {
        entries.push_back(entry.path().filename().string());
    }
    return entries;
}

uint64_t fs_file_size(const std::string& path) {
    std::error_code ec;
    return fs::file_size(path, ec);
}

std::string fs_executable_path() {
#if defined(_WIN32) || defined(_WIN64)
    char buffer[MAX_PATH] = {};
    DWORD len = GetModuleFileNameA(nullptr, buffer, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return std::string(buffer);
    }
    return {};
#elif defined(__APPLE__)
    // macOS has no /proc/self/exe. dyld reports the required buffer size.
    std::vector<char> buffer(1024);
    uint32_t size = static_cast<uint32_t>(buffer.size());
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
        buffer.resize(size);
        if (_NSGetExecutablePath(buffer.data(), &size) != 0) return {};
    }
    std::error_code ec;
    const auto resolved = fs::canonical(fs::path(buffer.data()), ec);
    return ec ? std::string(buffer.data()) : resolved.string();
#else
    std::error_code ec;
    fs::path exe = "/proc/self/exe";
    if (fs::exists(exe, ec)) {
        fs::path resolved = fs::canonical(exe, ec);
        if (!ec) {
            return resolved.string();
        }
    }
    return {};
#endif
}

std::string fs_executable_dir() {
    std::string exe = fs_executable_path();
    if (exe.empty()) {
        return {};
    }
    return fs::path(exe).parent_path().string();
}

TemporaryDirectory::TemporaryDirectory() {
    std::error_code ec;
    const auto base = fs::temp_directory_path(ec);
    if (ec) return;
#if defined(_WIN32) || defined(_WIN64)
    std::random_device random;
    for (int attempt = 0; attempt < 32; ++attempt) {
        auto candidate = base / ("raven-" + std::to_string(random()) +
                                 "-" + std::to_string(random()));
        if (fs::create_directory(candidate, ec)) {
            path_ = std::move(candidate);
            return;
        }
        if (ec) return;
    }
#else
    auto pattern = (base / "raven-XXXXXX").string();
    if (char* result = mkdtemp(pattern.data())) {
        path_ = result;
    }
#endif
}

TemporaryDirectory::~TemporaryDirectory() {
    if (!path_.empty()) {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
}

} // namespace raven::platform
