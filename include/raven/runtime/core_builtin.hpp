#pragma once
#include "raven/runtime/builtin_kind.hpp"
#include "raven/runtime/collection_builtins.hpp"
#include "raven/runtime/number_conversion.hpp"
#include <optional>
#include <span>

namespace raven {
// Only call after checking the resolved callable's canonical identity.
// An absent result means the ordinary callable path must handle the call
// (wrong arity, user-defined map string conversion, or unknown kind).
inline std::optional<Value> invoke_core_builtin(CoreBuiltin kind,std::span<const Value> args){
    const auto index=static_cast<std::size_t>(kind);
    if(index>=core_builtin_count||args.size()!=core_builtin_arities[index])return std::nullopt;
    switch(kind){
        case CoreBuiltin::Len:return builtin::length(args[0]);
        case CoreBuiltin::Push:return builtin::array_push(args[0],args[1]);
        case CoreBuiltin::Pop:return builtin::array_pop(args[0]);
        case CoreBuiltin::ArrReverse:return builtin::array_reverse(args[0]);
        case CoreBuiltin::Keys:return builtin::map_keys(args[0]);
        case CoreBuiltin::Values:return builtin::map_values(args[0]);
        case CoreBuiltin::MapHasKey:return builtin::map_contains(args[0],args[1]);
        case CoreBuiltin::Type:return Value(args[0].type_name());
        case CoreBuiltin::Str:
            if(args[0].is_map())return std::nullopt;
            return Value(args[0].to_string());
        case CoreBuiltin::Num:return convert_number(args[0]);
        case CoreBuiltin::Count:break;
    }
    return std::nullopt;
}
} // namespace raven
