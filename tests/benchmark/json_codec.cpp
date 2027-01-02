#include "raven/runtime/json_codec.hpp"

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <random>
#include <vector>

// Fixed input, exact round-trip checks, and a byte checksum allow results to
// be compared across builds. Timing includes encode, decode and validation.
int main() {
    std::mt19937_64 rng(587911);
    std::vector<double> values;
    for (int i = 0; i < 200000; ++i) {
        const auto value = std::bit_cast<double>(rng());
        if (std::isfinite(value)) values.push_back(value);
    }
    const auto start = std::chrono::steady_clock::now();
    std::uint64_t hash = 14695981039346656037ull, bytes = 0;
    for (const double value : values) {
        const auto encoded = raven::json::encode(raven::Value(value));
        const auto decoded = raven::json::decode(encoded).as_number();
        if (std::bit_cast<std::uint64_t>(value) != std::bit_cast<std::uint64_t>(decoded)) {
            std::cerr << "JSON numeric round-trip mismatch\n";
            return 1;
        }
        for (unsigned char c : encoded) {
            hash ^= c;
            hash *= 1099511628211ull;
        }
        bytes += encoded.size();
    }
    const auto elapsed = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    std::cout << values.size() << " values, " << bytes << " bytes, FNV-1a "
              << hash << ", " << elapsed << " ms\n";
}
