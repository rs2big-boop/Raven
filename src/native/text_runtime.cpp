// Runtime for ravenc --emit-object. Each call consumes its text handle and
// returns ownership to the next stage. No exceptions cross the C ABI.
#include "../interpreter/text_file.hpp"
#include "../interpreter/text_ops.hpp"
#include <cstring>
#include <memory>
#include <string_view>

namespace {
using Text = std::string;
template<class F>
Text* transform(Text* input, F operation) noexcept {
    std::unique_ptr<Text> value(input);
    if (!value) return nullptr;
    try {
        operation(*value);
        return value.release();
    } catch (...) { return nullptr; }
}
}

extern "C" Text* raven_read(const char* path) noexcept {
    try {
        std::ifstream file(path, std::ios::binary);
        if (!file) return nullptr;
        auto data = raven::text::read_all(file, path);
        return data ? new Text(std::move(*data)) : nullptr;
    } catch (...) { return nullptr; }
}

extern "C" Text* raven_copy(const Text* input) noexcept {
    try { return input ? new Text(*input) : nullptr; }
    catch (...) { return nullptr; }
}

extern "C" Text* raven_lower(Text* input) noexcept {
    return transform(input, [](Text& s) { s = raven::text::convert_case<false>(std::move(s)); });
}

extern "C" Text* raven_upper(Text* input) noexcept {
    return transform(input, [](Text& s) { s = raven::text::convert_case<true>(std::move(s)); });
}

extern "C" Text* raven_replace(Text* input, const char* needle, const char* replacement) noexcept {
    return transform(input, [&](Text& s) {
        const std::string_view from(needle), to(replacement);
        if (from.empty() || from == to) return;
        if (to.size() > from.size()) {
            s = raven::text::replace_all(s, needle, replacement);
            return;
        }
        // The write cursor never overtakes the unread input.
        size_t read = 0, write = 0;
        for (;;) {
            const size_t next = s.find(from, read);
            const size_t count = (next == Text::npos ? s.size() : next) - read;
            if (write != read) std::memmove(s.data() + write, s.data() + read, count);
            write += count;
            if (next == Text::npos) break;
            std::memcpy(s.data() + write, to.data(), to.size());
            write += to.size();
            read = next + from.size();
        }
        s.resize(write);
    });
}

extern "C" int raven_write(const char* path, Text* input) noexcept {
    std::unique_ptr<Text> value(input);
    if (!value) return 1;
    try {
        std::ofstream out(path, std::ios::binary);
        out << *value;
        out.close();
        return out ? 0 : 1;
    } catch (...) { return 1; }
}
