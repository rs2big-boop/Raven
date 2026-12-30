#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include <filesystem>

namespace raven::platform {

bool fs_exists(const std::string& path);
bool fs_is_directory(const std::string& path);
bool fs_create_dir(const std::string& path);
bool fs_remove(const std::string& path);
std::vector<std::string> fs_list_dir(const std::string& path);
uint64_t fs_file_size(const std::string& path);
std::string fs_executable_path();
std::string fs_executable_dir();

// Owns an exclusively created temporary directory and removes it on scope exit.
// An empty path means the directory could not be created.
class TemporaryDirectory {
public:
    TemporaryDirectory();
    ~TemporaryDirectory();
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

} // namespace raven::platform
