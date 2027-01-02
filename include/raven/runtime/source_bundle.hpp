#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace raven::modules {

// Bounded, endian-stable standalone source bundle. Module 0 is the entry
// script. Imports map literal names in each source to numbered modules.
inline constexpr std::size_t max_bundle_bytes=64u*1024u*1024u;
inline constexpr std::uint32_t max_modules=4096;
inline constexpr std::uint32_t max_imports=65536;
inline constexpr std::uint32_t max_import_name=4096;
inline constexpr std::uint32_t no_module=~std::uint32_t{0};

struct SourceModule {
    std::string source;
    std::map<std::string,std::uint32_t> imports;
};
struct SourceBundle {std::vector<SourceModule> modules;};

// Shared ordinary interpreter/build resolver; preserves existing search
// order while returning canonical paths for module identity.
std::filesystem::path resolve_import(std::string_view name,
    const std::filesystem::path& source_dir={},const std::filesystem::path& root_dir={});
SourceBundle collect_source_bundle(const std::filesystem::path& entry,std::string source);
SourceBundle collect_source_bundle(const std::filesystem::path& entry);
// Local diagnostic provenance, not serialized or embedded in the bundle.
// The output is assigned only after the entire import graph validates.
SourceBundle collect_source_bundle(const std::filesystem::path& entry,std::vector<std::filesystem::path>& resolved_paths);
std::string encode_source_bundle(const SourceBundle&);
SourceBundle decode_source_bundle(std::string_view bytes);
// Portable, explicitly interpreted .rvb artifact, separate from bytecode.
// Bounded format and version marker; rejects truncated or trailing data.
void save_portable_bundle(const std::filesystem::path&, const SourceBundle&);
SourceBundle load_portable_bundle(const std::filesystem::path&);

} // namespace raven::modules
