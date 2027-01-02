#include "raven/platform/filesystem.hpp"
#include "raven/platform/artifact_transaction.hpp"
#include <filesystem>
#include <cstdlib>
#include <random>
#include <fstream>
#include <algorithm>
#include <array>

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

bool fs_write_atomic(const std::string& name,std::string_view bytes) try {
    constexpr std::size_t limit=64u*1024u*1024u;
    if(name.empty()||name.find('\0')!=std::string::npos||bytes.size()>limit)return false;
    const fs::path destination(std::u8string(name.begin(),name.end()));
    std::error_code ec;const auto original=fs::symlink_status(destination,ec);
    if(ec&&original.type()!=fs::file_type::not_found)return false;
    if(original.type()!=fs::file_type::not_found&&!fs::is_regular_file(original))return false;
    ArtifactTransaction stage(destination);if(!stage)return false;
#ifndef _WIN32
    // Keep data in an owner-only stage until commit, and retain existing
    // POSIX mode bits when replacing a regular file.
    fs::permissions(stage.file().parent_path(),fs::perms::owner_all,fs::perm_options::replace,ec);
    if(ec)return false;
#endif
    std::ofstream out(stage.file(),std::ios::binary|std::ios::trunc);
    if(!out)return false;
    if(!bytes.empty())out.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    out.close();if(!out)return false;
#ifndef _WIN32
    const auto mode=fs::is_regular_file(original)?(original.permissions()&(fs::perms::owner_all|fs::perms::group_all|fs::perms::others_all)):(fs::perms::owner_read|fs::perms::owner_write);
    fs::permissions(stage.file(),mode,fs::perm_options::replace,ec);
    if(ec)return false;
#endif
    return stage.commit(true);
} catch(const fs::filesystem_error&) {return false;}

std::optional<std::string> fs_read_bounded(const std::string& name,std::size_t limit) try {
    constexpr std::size_t hard_limit=64u*1024u*1024u;
    if(name.empty()||name.find('\0')!=std::string::npos||limit>hard_limit)return std::nullopt;
    const fs::path path(std::u8string(name.begin(),name.end()));
    std::error_code ec;const auto status=fs::symlink_status(path,ec);
    if(ec||!fs::is_regular_file(status))return std::nullopt;
    const auto hint=fs::file_size(path,ec);
    if(ec||hint>limit)return std::nullopt;
    std::ifstream in(path,std::ios::binary);if(!in)return std::nullopt;
    std::string result;result.reserve(static_cast<std::size_t>(hint));
    std::array<char,65536> chunk{};
    while(result.size()<limit){
        const auto n=std::min(chunk.size(),limit-result.size());
        in.read(chunk.data(),static_cast<std::streamsize>(n));
        const auto read=in.gcount();if(read>0)result.append(chunk.data(),static_cast<std::size_t>(read));
        if(in.bad())return std::nullopt;
        if(in.eof())return result;
        if(in.fail()||read==0)return std::nullopt;
    }
    // Read at most one lookahead byte to reject growth past the limit.
    if(in.peek()!=std::char_traits<char>::eof()||in.bad()||!in.eof())return std::nullopt;
    return result;
} catch(const fs::filesystem_error&) {return std::nullopt;}

std::optional<std::string> fs_read_asset(const std::string& root,
                                         const std::string& relative,
                                         size_t max_bytes) try {
    constexpr size_t hard_limit=16*1024*1024;
    if (root.empty() || root.find('\0')!=std::string::npos ||
        relative.empty() || relative.size()>4096 || max_bytes>hard_limit)
        return std::nullopt;
    // Use one portable relative-name convention independent of the host OS.
    for (unsigned char c:relative)
        if (c<32 || c==127 || c=='\\' || c==':') return std::nullopt;
    std::error_code ec;
    const auto base=fs::canonical(fs::path(std::u8string(root.begin(),root.end())),ec);
    if (ec || !fs::is_directory(base,ec) || ec) return std::nullopt;
    fs::path path=base;
    size_t start=0;
    while (start<relative.size()) {
        const auto end=relative.find('/',start);
        const auto name=relative.substr(start,end==std::string::npos?end:end-start);
        if (name.empty() || name=="." || name==".." || name.back()=='.' || name.back()==' ')
            return std::nullopt;
        path/=fs::path(std::u8string(name.begin(),name.end()));
        const auto status=fs::symlink_status(path,ec);
        if (ec || fs::is_symlink(status)) return std::nullopt;
        if (end==std::string::npos) {
            if (!fs::is_regular_file(status)) return std::nullopt;
            break;
        }
        if (!fs::is_directory(status) || end+1==relative.size()) return std::nullopt;
        start=end+1;
    }
    const auto resolved=fs::canonical(path,ec);
    if (ec) return std::nullopt;
    auto child=resolved.begin();
    for (auto ancestor=base.begin();ancestor!=base.end();++ancestor,++child)
        if (child==resolved.end() || *ancestor!=*child) return std::nullopt;
    if (child==resolved.end()) return std::nullopt;
    const auto bytes=fs::file_size(resolved,ec);
    if (ec || bytes>max_bytes) return std::nullopt;
    std::ifstream input(resolved,std::ios::binary);
    if (!input) return std::nullopt;
    std::string data(static_cast<size_t>(bytes),'\0');
    if (!data.empty()) {
        input.read(data.data(),static_cast<std::streamsize>(data.size()));
        if (input.gcount()!=static_cast<std::streamsize>(data.size())) return std::nullopt;
    }
    if (input.peek()!=std::char_traits<char>::eof() || input.bad()) return std::nullopt;
    return data;
} catch (const fs::filesystem_error&) {
    return std::nullopt;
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
