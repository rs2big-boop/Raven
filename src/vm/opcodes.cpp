// opcodes.cpp — Opcode definitions and utilities for the Corvus VM
#include "raven/bytecode.hpp"
#include <string>

namespace raven::vm {

std::string opcode_name(OpCode op) {
    switch (op) {
        case OpCode::Constant:      return "CONSTANT";
        case OpCode::Nil:           return "NIL";
        case OpCode::True:          return "TRUE";
        case OpCode::False:         return "FALSE";
        case OpCode::Add:           return "ADD";
        case OpCode::Subtract:      return "SUBTRACT";
        case OpCode::Multiply:      return "MULTIPLY";
        case OpCode::Divide:        return "DIVIDE";
        case OpCode::Modulo:        return "MODULO";
        case OpCode::Equal:         return "EQUAL";
        case OpCode::NotEqual:      return "NOT_EQUAL";
        case OpCode::Greater:       return "GREATER";
        case OpCode::GreaterEqual:  return "GREATER_EQUAL";
        case OpCode::Less:          return "LESS";
        case OpCode::LessEqual:     return "LESS_EQUAL";
        case OpCode::Not:           return "NOT";
        case OpCode::Negate:        return "NEGATE";
        case OpCode::Print:         return "PRINT";
        case OpCode::Println:       return "PRINTLN";
        case OpCode::Dup:           return "DUP";
        case OpCode::Swap:          return "SWAP";
        case OpCode::IterationSnapshot: return "ITERATION_SNAPSHOT";
        case OpCode::MakeMoved:     return "MAKE_MOVED";
        case OpCode::AssertDeclaredType: return "ASSERT_DECLARED_TYPE";
        case OpCode::Pop:           return "POP";
        case OpCode::DefineGlobal:  return "DEFINE_GLOBAL";
        case OpCode::GetGlobal:     return "GET_GLOBAL";
        case OpCode::SetGlobal:     return "SET_GLOBAL";
        case OpCode::GetLocal:      return "GET_LOCAL";
        case OpCode::SetLocal:      return "SET_LOCAL";
        case OpCode::JumpIfFalse:   return "JUMP_IF_FALSE";
        case OpCode::JumpIfNotNil:  return "JUMP_IF_NOT_NIL";
        case OpCode::Jump:          return "JUMP";
        case OpCode::Loop:          return "LOOP";
        case OpCode::BuildArray:    return "BUILD_ARRAY";
        case OpCode::BuildMap:      return "BUILD_MAP";
        case OpCode::BuildArrayLong: return "BUILD_ARRAY_LONG";
        case OpCode::BuildMapLong: return "BUILD_MAP_LONG";
        case OpCode::IndexGet:      return "INDEX_GET";
        case OpCode::IndexGetOptional: return "INDEX_GET_OPTIONAL";
        case OpCode::PropertyGet: return "PROPERTY_GET";
        case OpCode::PropertyGetOptional: return "PROPERTY_GET_OPTIONAL";
        case OpCode::PropertySet: return "PROPERTY_SET";
        case OpCode::SliceChecked: return "SLICE_CHECKED";
        case OpCode::IndexSet:      return "INDEX_SET";
        case OpCode::Length:        return "LENGTH";
        case OpCode::CheckType:     return "CHECK_TYPE";
        case OpCode::CheckTypeLong: return "CHECK_TYPE_LONG";
        case OpCode::CheckTypeValue: return "CHECK_TYPE_VALUE";
        case OpCode::Call:          return "CALL";
        case OpCode::CallCore:      return "CALL_CORE";
        case OpCode::MakeClosure:   return "MAKE_CLOSURE";
        case OpCode::GetUpvalue:    return "GET_UPVALUE";
        case OpCode::SetUpvalue:    return "SET_UPVALUE";
        case OpCode::RebindLocal:   return "REBIND_LOCAL";
        case OpCode::ArrayAppend:   return "ARRAY_APPEND";
        case OpCode::ArraySpread:   return "ARRAY_SPREAD";
        case OpCode::MapInsert:     return "MAP_INSERT";
        case OpCode::MapSpread:     return "MAP_SPREAD";
        case OpCode::DestructureArrayGet: return "DESTRUCTURE_ARRAY_GET";
        case OpCode::DestructureMapGet: return "DESTRUCTURE_MAP_GET";
        case OpCode::Return:        return "RETURN";
        default:                    return "UNKNOWN";
    }
}

int opcode_operand_count(OpCode op) {
    switch (op) {
        case OpCode::Constant:
        case OpCode::DefineGlobal:
        case OpCode::GetGlobal:
        case OpCode::SetGlobal:
        case OpCode::GetLocal:
        case OpCode::SetLocal:
        case OpCode::BuildArray:
        case OpCode::BuildMap:
        case OpCode::CheckType:
        case OpCode::Call:
        case OpCode::CallCore:
        case OpCode::SliceChecked:
        case OpCode::GetUpvalue:
        case OpCode::SetUpvalue:
        case OpCode::RebindLocal:
            return 1;

        case OpCode::MakeClosure:
            return 6;
        case OpCode::ConstantLong:
        case OpCode::DefineGlobalLong:
        case OpCode::GetGlobalLong:
        case OpCode::SetGlobalLong:
        case OpCode::CheckTypeLong:
        case OpCode::BuildArrayLong:
        case OpCode::BuildMapLong:
            return 3;

        case OpCode::JumpIfFalse:
        case OpCode::JumpIfNotNil:
        case OpCode::Jump:
        case OpCode::Loop:
            return 2;

        default:
            return 0;
    }
}

} // namespace raven::vm
