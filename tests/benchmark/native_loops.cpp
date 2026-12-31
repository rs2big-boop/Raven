// Build with -O3 and without fast-math. Keep the counter and totals binary64.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>

template<class F>
void measure(const char* name, double iterations, double expected, F kernel) {
    using Clock = std::chrono::steady_clock;
    std::array<double, 7> samples{};
    volatile double input = iterations;
    for (int trial = -1; trial < 7; ++trial) {
        const auto start = Clock::now();
        volatile double result = kernel(input);
        const auto elapsed = Clock::now() - start;
        if (result != expected) throw std::runtime_error(name);
        if (trial >= 0) samples[trial] = std::chrono::duration<double, std::milli>(elapsed).count();
    }
    std::sort(samples.begin(), samples.end());
    std::cout << name << " median ms: " << samples[3] << '\n';
}

int main() {
    measure("numeric", 1000000, 2000000, [](double n) {
        double sum = 0;
        while (n > 0) { sum += 2; n -= 1; }
        return sum;
    });
    measure("local-pair", 200000, 600000, [](double n) {
        double sum = 0, delta = 3;
        while (n > 0) { sum += delta; n -= 1; }
        return sum;
    });
    measure("locals", 200000, 900000, [](double n) {
        double sum = 0;
        while (n > 0) { sum += std::fmod(n, 10.0); n -= 1; }
        return sum;
    });
}
