#pragma once
#include <array>
#include <cstddef>
#include <optional>
#include <string_view>

namespace raven {
// Stable operand IDs in bytecode v2 CallCore. Append only; the arity of
// an existing ID is part of its wire format and must not change.
enum class CoreBuiltin : std::size_t {
    Len=0,Push=1,Pop=2,ArrReverse=3,Keys=4,Values=5,MapHasKey=6,Type=7,Str=8,Num=9,Count=10
};
inline constexpr std::size_t core_builtin_count=static_cast<std::size_t>(CoreBuiltin::Count);
inline constexpr std::array<std::string_view,core_builtin_count> core_builtin_names{
    "len","push","pop","arr_reverse","keys","values","map_has_key","type","str","num"};
inline constexpr std::array<std::size_t,core_builtin_count> core_builtin_arities{1,2,1,1,1,1,2,1,1,1};
inline constexpr std::optional<CoreBuiltin> core_builtin_kind(std::string_view name){
    for(std::size_t i=0;i<core_builtin_count;++i)if(core_builtin_names[i]==name)return static_cast<CoreBuiltin>(i);
    return std::nullopt;
}
} // namespace raven
