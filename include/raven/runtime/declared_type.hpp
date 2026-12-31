#pragma once
#include <string>
#include "raven/value.hpp"

namespace raven {

// Type annotations constrain the declaration's initialization, not subsequent
// assignments. Nil (uninitialized/optional) and user-defined names retain the
// tree-walker semantics.
inline bool declared_type_accepts(const std::string& expected, const Value& value) {
    if (value.is_nil()) return true;
    if (expected == "Number") return value.is_number();
    if (expected == "String") return value.is_string();
    if (expected == "Bool") return value.is_bool();
    if (expected == "Array") return value.is_array();
    if (expected == "Map") return value.is_map();
    if (expected == "Function") return value.is_callable();
    return true;
}

} // namespace raven
