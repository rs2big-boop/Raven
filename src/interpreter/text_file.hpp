#pragma once
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

namespace raven::text {
// A size hint is never a promise. Preserve bytes from growing and virtual files.
inline std::optional<std::string> read_all(std::ifstream& input, const std::string& path) {
    std::string result;
    std::error_code error;
    const auto bytes = std::filesystem::file_size(path, error);
    if (!error && bytes && bytes <= 64u * 1024u * 1024u) {
        result.resize(static_cast<size_t>(bytes));
        input.read(result.data(), static_cast<std::streamsize>(bytes));
        result.resize(static_cast<size_t>(input.gcount()));
    }
    if (input && input.peek() != std::char_traits<char>::eof()) {
        char buffer[64 * 1024];
        while (input.read(buffer, sizeof buffer) || input.gcount())
            result.append(buffer, static_cast<size_t>(input.gcount()));
    }
    if (input.bad() || !input.eof()) return std::nullopt;
    return result;
}
}
