#include <fstream>
#include <sstream>
#include <string>
#include <utility>

static std::string replace_all(const std::string& s, const std::string& from,
                               const std::string& to) {
    std::string out;
    out.reserve(s.size());
    size_t start = 0;
    for (auto pos = s.find(from); pos != std::string::npos; pos = s.find(from, start)) {
        out.append(s, start, pos - start);
        out += to;
        start = pos + from.size();
    }
    out.append(s, start);
    return out;
}

int main() {
    std::ifstream input("events.log", std::ios::binary);
    if (!input) return 1;
    std::ostringstream data;
    data << input.rdbuf();
    auto raw = std::move(data).str();
    for (auto& c : raw) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    auto lines = replace_all(raw, "\r\n", "\n");
    std::ofstream out("normalized.log", std::ios::binary);
    out << replace_all(lines, "service=api-gateway", "service=edge");
    out.close();
    return out ? 0 : 1;
}
