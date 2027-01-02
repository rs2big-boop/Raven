#pragma once
#include <string>
#include <string_view>
#include <vector>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <cstddef>

namespace raven::platform {

bool fs_exists(const std::string& path);
bool fs_is_directory(const std::string& path);
bool fs_create_dir(const std::string& path);
bool fs_remove(const std::string& path);
std::vector<std::string> fs_list_dir(const std::string& path);
uint64_t fs_file_size(const std::string& path);
// Bounded read of a regular file; nil on oversize/read error.
std::optional<std::string> fs_read_bounded(const std::string& path,std::size_t limit);
// Same-directory staged replacement; not a power-loss durability guarantee.
bool fs_write_atomic(const std::string& path,std::string_view bytes);
// Bounded binary asset read from an application-owned directory. Rejects
// non-regular files and symlink components. Not a sandbox against concurrent
// untrusted local changes to the directory tree.
std::optional<std::string> fs_read_asset(const std::string& root,
                                         const std::string& relative,
                                         size_t max_bytes);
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
