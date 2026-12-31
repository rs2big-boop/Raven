#pragma once

#include <limits>
#include "raven/bytecode.hpp"
#include "raven/runtime/safepoint_manager.hpp"

namespace raven::vm {

// Recognize a balanced loop of the form
// while (i < bound) { sum = sum + term; i = i + step; }
// The term may be a constant, an invariant, the counter, a remainder,
// or an array indexed by the counter or its remainder.
// Return at the original condition so the VM handles the final branch and Pop.
inline void try_numeric_loop(const Chunk& chunk, size_t start, size_t end,
                             std::vector<Value>& stack, size_t base,
                             std::unordered_map<std::string, Value>& globals) {
    if (start > end || end > chunk.code.size() || base > stack.size()) return;
    const size_t length = end - start;
    if (length != 25 && length != 28 && length != 31) return;
    const auto* code = chunk.code.data() + start;
    const auto op = [&](size_t i) { return static_cast<OpCode>(code[i]); };
    const size_t update = length - 8;
    if (op(5) != OpCode::JumpIfFalse || op(8) != OpCode::Pop ||
        op(update - 4) != OpCode::Add || op(update - 1) != OpCode::Pop ||
        op(update + 7) != OpCode::Pop) return;

    // Compare the resolved locations, not constant indices. Different name
    // constants may denote the same global. Never insert a missing global.
    auto location = [&](size_t pos, bool write = false) -> Value* {
        const auto id = code[pos + 1];
        if (op(pos) == (write ? OpCode::SetLocal : OpCode::GetLocal))
            return id < stack.size() - base ? &stack[base + id] : nullptr;
        if (op(pos) != (write ? OpCode::SetGlobal : OpCode::GetGlobal) ||
            id >= chunk.constants.size() || !chunk.constants[id].is_string()) return nullptr;
        auto it = globals.find(chunk.constants[id].as_string());
        return it == globals.end() ? nullptr : &it->second;
    };
    auto* index = location(0);
    auto* total = location(9);
    if (!index || !total || index == total || !index->is_number() || !total->is_number() ||
        location(update - 3, true) != total || location(update) != index ||
        location(update + 5, true) != index) return;

    auto invariant = [&](size_t pos, double& result) {
        const auto id = code[pos + 1];
        const Value* value = op(pos) == OpCode::Constant && id < chunk.constants.size()
            ? &chunk.constants[id] : location(pos);
        if (!value || value == index || value == total || !value->is_number()) return false;
        result = value->as_number();
        return true;
    };
    double bound, step, term = 0, divisor = 0;
    if (!invariant(2, bound) || !invariant(update + 2, step)) return;
    const bool ascending = op(4) == OpCode::Less && op(update + 4) == OpCode::Add;
    const bool descending = op(4) == OpCode::Greater && op(update + 4) == OpCode::Subtract;
    if ((!ascending && !descending) || !(step > 0)) return;
    const bool indexed = length >= 28 && op(update - 5) == OpCode::IndexGet;
    const size_t source = indexed ? 13 : 11;
    const bool use_counter = location(source) == index;
    const size_t expression = update - 4 - source - (indexed ? 1 : 0);
    if (expression != 2 && expression != 5) return;
    if (indexed && !use_counter) return;
    if (!use_counter && !invariant(source, term)) return;
    if (expression == 5 && (!use_counter || op(source + 4) != OpCode::Modulo ||
                            !invariant(source + 2, divisor) || divisor == 0)) return;

    auto& safepoint = SafepointManager::instance();
    auto run = [=, &safepoint](auto add) {
        double i = index->as_number();
        double sum = total->as_number();
        if (ascending) {
            while (i < bound && add(i, sum)) {
                i += step;
                if (safepoint.is_safepoint_requested()) [[unlikely]] safepoint.poll_safepoint();
            }
        } else {
            while (i > bound && add(i, sum)) {
                i -= step;
                if (safepoint.is_safepoint_requested()) [[unlikely]] safepoint.poll_safepoint();
            }
        }
        *index = Value(i);
        *total = Value(sum);
    };
    // For nonnegative integral progressions, update the remainder using the
    // stride. All inputs and the final overshoot fit exactly in binary64.
    // Keep additions to the accumulator in the original order.
    auto small_integer = [](double value) {
        return !std::signbit(value) && value <= std::numeric_limits<uint32_t>::max()
            && std::trunc(value) == value;
    };
    if (!indexed && expression == 5 && small_integer(index->as_number()) &&
        small_integer(bound) && small_integer(step) && small_integer(divisor)) {
        const auto modulus = static_cast<uint64_t>(divisor);
        const auto stride = static_cast<uint64_t>(step) % modulus;
        const auto increment = ascending ? stride : modulus - stride;
        auto remainder = static_cast<uint64_t>(index->as_number()) % modulus;
        run([=](double, double& sum) mutable {
            sum += static_cast<double>(remainder);
            remainder += increment;
            if (remainder >= modulus) remainder -= modulus;
            return true;
        });
    } else if (indexed) {
        auto* container = location(11);
        if (!container || !container->is_array()) return;
        const auto items = container->as_array();
        run([=](double n, double& sum) {
            const double offset = expression == 5 ? std::fmod(n, divisor) : n;
            // Bail out before changing either slot. The VM handles negative
            // indexing, mixed types and bounds errors at this exact iteration.
            if (!(offset >= 0 && offset < items->size() && offset <= std::numeric_limits<int>::max())) return false;
            const auto& item = (*items)[static_cast<size_t>(offset)];
            if (!item.is_number()) return false;
            sum += item.as_number();
            return true;
        });
    } else if (expression == 5) {
        run([=](double n, double& sum) { sum += std::fmod(n, divisor); return true; });
    } else if (use_counter) {
        run([=](double n, double& sum) { sum += n; return true; });
    } else {
        run([term](double, double& sum) { sum += term; return true; });
    }
}

} // namespace raven::vm
