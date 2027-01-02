#pragma once

#include <cstdint>
#include <iomanip>
#include <iostream>
#include <string>
#include <stdexcept>
#include <thread>
#include <vector>

#include "raven/value.hpp"
#include "raven/runtime/builtin_kind.hpp"
#include "raven/vm/stack_map.hpp"

namespace raven {

class Chunk;

// Internal stack-cell value: only local/upvalue operations expose its
// contents. A captured slot owns a cell until it leaves scope; closures
// retain the same cell, so no raw pointer into the growing stack is stored.
class BytecodeCell : public Callable {
public:
    explicit BytecodeCell(Value value):value_(std::move(value)){}
    int arity()const override{return 0;}
    Value call(Interpreter&,const std::vector<Value>&)override{
        throw std::runtime_error("Cannot invoke an internal lexical cell.");
    }
    std::string to_string()const override{return "<lexical cell>";}
    Value& value(){return value_;}
    const Value& value()const{return value_;}
    Value* gc_lexical_slot() noexcept override{return &value_;}
    void trace_gc_references(const ValueTracer& visit,const EnvironmentTracer&)const override{visit(value_);}
private:
    Value value_;
};

class BytecodeFunction : public Callable {
public:
    BytecodeFunction(std::string name,int arity,size_t entry_ip,const Chunk* chunk=nullptr,
                     std::vector<std::shared_ptr<BytecodeCell>> captures={})
        : name_(std::move(name)),arity_(arity),entry_ip_(entry_ip),chunk_(chunk),captures_(std::move(captures)),
          owner_(captures_.empty()?std::thread::id{}:std::this_thread::get_id()) {}

    int arity() const override { return arity_; }
    size_t entry_ip() const { return entry_ip_; }
    const std::string& name() const { return name_; }
    const Chunk* chunk() const { return chunk_; }
    void set_chunk(const Chunk* ch) { chunk_ = ch; }
    const auto& captures()const{return captures_;}
    bool may_invoke_on_current_thread()const{return captures_.empty()||owner_==std::this_thread::get_id();}
    void trace_gc_references(const ValueTracer& visit,const EnvironmentTracer&)const override{
        // Trace the identity of the shared cell as well as its value;
        // cell-only reference cycles otherwise have no tracked vertex.
        for(const auto& cell:captures_)if(cell)visit(Value(cell));
    }

    Value call(Interpreter&, const std::vector<Value>&) override;

    std::string to_string() const override {
        return "<vm fn " + name_ + ">";
    }

private:
    std::string name_;
    int arity_;
    size_t entry_ip_;
    const Chunk* chunk_ = nullptr;
    std::vector<std::shared_ptr<BytecodeCell>> captures_;
    std::thread::id owner_;
};

// These numeric IDs are the version 2 wire format. Append new instructions;
// never renumber or reuse a shipped ID without a format-version change.
enum class OpCode : uint8_t {
    Constant = 0,
    ConstantLong = 1,  // 3-byte index (big-endian 24-bit) — supports up to 16M constants
    Nil = 2,
    True = 3,
    False = 4,

    Add = 5,
    Subtract = 6,
    Multiply = 7,
    Divide = 8,
    Modulo = 9,

    Equal = 10,
    NotEqual = 11,
    Greater = 12,
    GreaterEqual = 13,
    Less = 14,
    LessEqual = 15,

    Not = 16,
    Negate = 17,

    Print = 18,
    Println = 19,
    Pop = 20,

    DefineGlobal = 21,
    DefineGlobalLong = 22,
    GetGlobal = 23,
    GetGlobalLong = 24,
    SetGlobal = 25,
    SetGlobalLong = 26,
    GetLocal = 27,
    SetLocal = 28,

    JumpIfFalse = 29,
    JumpIfNotNil = 30,
    Jump = 31,
    Loop = 32,

    BuildArray = 33,
    BuildMap = 34,
    IndexGet = 35,
    IndexSet = 36,
    Length = 37,

    // Array / Collection / Conversion builtins
    ArrayPush = 38,
    ArrayPop = 39,
    ArrayReverse = 40,
    MapKeys = 41,
    MapValues = 42,
    MapHasKey = 43,
    TypeOf = 44,
    ToString = 45,
    ToNumber = 46,
    Slice = 47,

    CheckType = 48,
    Call = 49,
    Return = 50,
    CheckTypeLong = 51, // appended to preserve existing opcode numbers
    BuildArrayLong = 52,
    BuildMapLong = 53,
    Dup = 54,
    Swap = 55,
    IterationSnapshot = 56,
    MakeMoved = 57,
    AssertDeclaredType = 58,
    IndexGetOptional = 59,
    PropertyGet = 60,
    PropertyGetOptional = 61,
    PropertySet = 62,
    SliceChecked = 63,
    CallCore = 64, // guarded canonical builtin hint; operand is stable CoreBuiltin ID
    MakeClosure = 65, // 24-bit function constant, 24-bit binary capture-descriptor constant
    GetUpvalue = 66,
    SetUpvalue = 67,
    RebindLocal = 68, // replace the slot, rather than update a captured cell
    ArrayAppend = 69,
    ArraySpread = 70,
    MapInsert = 71,
    MapSpread = 72,
    DestructureArrayGet = 73,
    DestructureMapGet = 74,
    CheckTypeValue = 75 // dynamic RHS; appended to preserve existing bytecode
};

class Chunk {
public:
    void write(uint8_t byte, int line) {
        code.push_back(byte);
        lines.push_back(line);
    }

    void write_op(OpCode op, int line) {
        write(static_cast<uint8_t>(op), line);
    }

    int add_constant(Value value) {
        constants.push_back(std::move(value));
        return static_cast<int>(constants.size() - 1);
    }

    void disassemble(std::ostream& os, const std::string& name) const {
        os << "== " << name << " (Bytecode Disassembly) ==\n";
        for (int offset = 0; offset < static_cast<int>(code.size());) {
            offset = disassemble_instruction(os, offset);
        }
        os << "===============================================\n";
    }

    int disassemble_instruction(std::ostream& os, int offset) const {
        os << std::setfill('0') << std::setw(4) << offset << " ";

        if (offset > 0 && lines[offset] == lines[offset - 1]) {
            os << "   | ";
        } else {
            os << std::setfill(' ') << std::setw(4) << lines[offset] << " ";
        }

        uint8_t instruction = code[offset];
        auto op = static_cast<OpCode>(instruction);

        switch (op) {
            case OpCode::Constant: {
                uint8_t constant_idx = code[offset + 1];
                os << std::left << std::setw(18) << "OP_CONSTANT" << " "
                   << static_cast<int>(constant_idx) << " ('"
                   << constants[constant_idx].to_string() << "')\n";
                return offset + 2;
            }
            case OpCode::ConstantLong: {
                uint32_t constant_idx = (static_cast<uint32_t>(code[offset + 1]) << 16)
                                      | (static_cast<uint32_t>(code[offset + 2]) << 8)
                                      |  static_cast<uint32_t>(code[offset + 3]);
                os << std::left << std::setw(18) << "OP_CONSTANT_LONG" << " "
                   << constant_idx << " ('"
                   << constants[constant_idx].to_string() << "')\n";
                return offset + 4;
            }
            case OpCode::Nil:
                os << "OP_NIL\n";
                return offset + 1;
            case OpCode::True:
                os << "OP_TRUE\n";
                return offset + 1;
            case OpCode::False:
                os << "OP_FALSE\n";
                return offset + 1;
            case OpCode::Add:
                os << "OP_ADD\n";
                return offset + 1;
            case OpCode::Subtract:
                os << "OP_SUBTRACT\n";
                return offset + 1;
            case OpCode::Multiply:
                os << "OP_MULTIPLY\n";
                return offset + 1;
            case OpCode::Divide:
                os << "OP_DIVIDE\n";
                return offset + 1;
            case OpCode::Modulo:
                os << "OP_MODULO\n";
                return offset + 1;
            case OpCode::Equal:
                os << "OP_EQUAL\n";
                return offset + 1;
            case OpCode::NotEqual:
                os << "OP_NOT_EQUAL\n";
                return offset + 1;
            case OpCode::Greater:
                os << "OP_GREATER\n";
                return offset + 1;
            case OpCode::GreaterEqual:
                os << "OP_GREATER_EQUAL\n";
                return offset + 1;
            case OpCode::Less:
                os << "OP_LESS\n";
                return offset + 1;
            case OpCode::LessEqual:
                os << "OP_LESS_EQUAL\n";
                return offset + 1;
            case OpCode::Not:
                os << "OP_NOT\n";
                return offset + 1;
            case OpCode::Negate:
                os << "OP_NEGATE\n";
                return offset + 1;
            case OpCode::Print:
                os << "OP_PRINT\n";
                return offset + 1;
            case OpCode::Println:
                os << "OP_PRINTLN\n";
                return offset + 1;
            case OpCode::Dup:
                os << "OP_DUP\n"; return offset + 1;
            case OpCode::Swap:
                os << "OP_SWAP\n"; return offset + 1;
            case OpCode::IterationSnapshot:
                os << "OP_ITERATION_SNAPSHOT\n"; return offset + 1;
            case OpCode::MakeMoved:
                os << "OP_MAKE_MOVED\n"; return offset + 1;
            case OpCode::AssertDeclaredType:
                os << "OP_ASSERT_DECLARED_TYPE\n"; return offset + 1;
            case OpCode::Pop:
                os << "OP_POP\n";
                return offset + 1;
            case OpCode::DefineGlobal: {
                uint8_t name_idx = code[offset + 1];
                os << std::left << std::setw(18) << "OP_DEFINE_GLOBAL" << " "
                   << static_cast<int>(name_idx) << " ('"
                   << constants[name_idx].to_string() << "')\n";
                return offset + 2;
            }
            case OpCode::DefineGlobalLong: {
                uint32_t name_idx = (static_cast<uint32_t>(code[offset + 1]) << 16)
                                  | (static_cast<uint32_t>(code[offset + 2]) << 8)
                                  |  static_cast<uint32_t>(code[offset + 3]);
                os << std::left << std::setw(18) << "OP_DEFINE_GLOBAL_LONG" << " "
                   << name_idx << " ('"
                   << constants[name_idx].to_string() << "')\n";
                return offset + 4;
            }
            case OpCode::GetGlobal: {
                uint8_t name_idx = code[offset + 1];
                os << std::left << std::setw(18) << "OP_GET_GLOBAL" << " "
                   << static_cast<int>(name_idx) << " ('"
                   << constants[name_idx].to_string() << "')\n";
                return offset + 2;
            }
            case OpCode::GetGlobalLong: {
                uint32_t name_idx = (static_cast<uint32_t>(code[offset + 1]) << 16)
                                  | (static_cast<uint32_t>(code[offset + 2]) << 8)
                                  |  static_cast<uint32_t>(code[offset + 3]);
                os << std::left << std::setw(18) << "OP_GET_GLOBAL_LONG" << " "
                   << name_idx << " ('"
                   << constants[name_idx].to_string() << "')\n";
                return offset + 4;
            }
            case OpCode::SetGlobal: {
                uint8_t name_idx = code[offset + 1];
                os << std::left << std::setw(18) << "OP_SET_GLOBAL" << " "
                   << static_cast<int>(name_idx) << " ('"
                   << constants[name_idx].to_string() << "')\n";
                return offset + 2;
            }
            case OpCode::SetGlobalLong: {
                uint32_t name_idx = (static_cast<uint32_t>(code[offset + 1]) << 16)
                                  | (static_cast<uint32_t>(code[offset + 2]) << 8)
                                  |  static_cast<uint32_t>(code[offset + 3]);
                os << std::left << std::setw(18) << "OP_SET_GLOBAL_LONG" << " "
                   << name_idx << " ('"
                   << constants[name_idx].to_string() << "')\n";
                return offset + 4;
            }
            case OpCode::GetLocal: {
                uint8_t slot = code[offset + 1];
                os << std::left << std::setw(18) << "OP_GET_LOCAL" << " slot "
                   << static_cast<int>(slot) << "\n";
                return offset + 2;
            }
            case OpCode::SetLocal: {
                uint8_t slot = code[offset + 1];
                os << std::left << std::setw(18) << "OP_SET_LOCAL" << " slot "
                   << static_cast<int>(slot) << "\n";
                return offset + 2;
            }
            case OpCode::JumpIfFalse: {
                uint16_t jump = (static_cast<uint16_t>(code[offset + 1]) << 8) | code[offset + 2];
                os << std::left << std::setw(18) << "OP_JUMP_IF_FALSE" << " -> "
                   << (offset + 3 + jump) << "\n";
                return offset + 3;
            }
            case OpCode::JumpIfNotNil: {
                uint16_t jump = (static_cast<uint16_t>(code[offset + 1]) << 8) | code[offset + 2];
                os << std::left << std::setw(18) << "OP_JUMP_IF_NOT_NIL" << " -> "
                   << (offset + 3 + jump) << "\n";
                return offset + 3;
            }
            case OpCode::Jump: {
                uint16_t jump = (static_cast<uint16_t>(code[offset + 1]) << 8) | code[offset + 2];
                os << std::left << std::setw(18) << "OP_JUMP" << " -> "
                   << (offset + 3 + jump) << "\n";
                return offset + 3;
            }
            case OpCode::Loop: {
                uint16_t jump = (static_cast<uint16_t>(code[offset + 1]) << 8) | code[offset + 2];
                os << std::left << std::setw(18) << "OP_LOOP" << " -> "
                   << (offset + 3 - jump) << "\n";
                return offset + 3;
            }
            case OpCode::BuildArray: {
                uint8_t count = code[offset + 1];
                os << std::left << std::setw(18) << "OP_BUILD_ARRAY" << " "
                   << static_cast<int>(count) << " elements\n";
                return offset + 2;
            }
            case OpCode::BuildMap: {
                uint8_t count = code[offset + 1];
                os << std::left << std::setw(18) << "OP_BUILD_MAP" << " "
                   << static_cast<int>(count) << " pairs\n";
                return offset + 2;
            }
            case OpCode::BuildArrayLong:
            case OpCode::BuildMapLong: {
                uint32_t count = (static_cast<uint32_t>(code[offset + 1]) << 16)
                               | (static_cast<uint32_t>(code[offset + 2]) << 8)
                               | static_cast<uint32_t>(code[offset + 3]);
                os << (op == OpCode::BuildArrayLong ? "OP_BUILD_ARRAY_LONG " : "OP_BUILD_MAP_LONG ")
                   << count << "\n";
                return offset + 4;
            }
            case OpCode::IndexGet:
                os << "OP_INDEX_GET\n";
                return offset + 1;
            case OpCode::IndexGetOptional:
                os << "OP_INDEX_GET_OPTIONAL\n"; return offset + 1;
            case OpCode::PropertyGet:
                os << "OP_PROPERTY_GET\n"; return offset + 1;
            case OpCode::PropertyGetOptional:
                os << "OP_PROPERTY_GET_OPTIONAL\n"; return offset + 1;
            case OpCode::PropertySet:
                os << "OP_PROPERTY_SET\n"; return offset + 1;
            case OpCode::SliceChecked:
                os << "OP_SLICE_CHECKED " << static_cast<int>(code[offset + 1]) << "\n"; return offset + 2;
            case OpCode::IndexSet:
                os << "OP_INDEX_SET\n";
                return offset + 1;
            case OpCode::Length:
                os << "OP_LENGTH\n";
                return offset + 1;
            case OpCode::ArrayPush:
                os << "OP_ARRAY_PUSH\n";
                return offset + 1;
            case OpCode::ArrayPop:
                os << "OP_ARRAY_POP\n";
                return offset + 1;
            case OpCode::ArrayReverse:
                os << "OP_ARRAY_REVERSE\n";
                return offset + 1;
            case OpCode::MapKeys:
                os << "OP_MAP_KEYS\n";
                return offset + 1;
            case OpCode::MapValues:
                os << "OP_MAP_VALUES\n";
                return offset + 1;
            case OpCode::MapHasKey:
                os << "OP_MAP_HAS_KEY\n";
                return offset + 1;
            case OpCode::TypeOf:
                os << "OP_TYPE_OF\n";
                return offset + 1;
            case OpCode::ToString:
                os << "OP_TO_STRING\n";
                return offset + 1;
            case OpCode::ToNumber:
                os << "OP_TO_NUMBER\n";
                return offset + 1;
            case OpCode::Slice:
                os << "OP_SLICE\n";
                return offset + 1;
            case OpCode::CheckType: {
                uint8_t constant = code[offset + 1];
                os << std::left << std::setw(18) << "OP_CHECK_TYPE" << " "
                   << static_cast<int>(constant) << " ('"
                   << constants[constant].to_string() << "')\n";
                return offset + 2;
            }
            case OpCode::CheckTypeLong: {
                uint32_t constant = (static_cast<uint32_t>(code[offset + 1]) << 16)
                                  | (static_cast<uint32_t>(code[offset + 2]) << 8)
                                  | static_cast<uint32_t>(code[offset + 3]);
                os << std::left << std::setw(18) << "OP_CHECK_TYPE_LONG" << " "
                   << constant << " ('" << constants[constant].to_string() << "')\n";
                return offset + 4;
            }
            case OpCode::MakeClosure: {
                if(code.size()-static_cast<std::size_t>(offset)<7){os<<"OP_MAKE_CLOSURE (truncated)\n";return static_cast<int>(code.size());}
                const uint32_t fn=(uint32_t(code[offset+1])<<16)|(uint32_t(code[offset+2])<<8)|code[offset+3];
                const uint32_t captures=(uint32_t(code[offset+4])<<16)|(uint32_t(code[offset+5])<<8)|code[offset+6];
                os<<"OP_MAKE_CLOSURE "<<fn<<" captures "<<captures<<"\n";return offset+7;
            }
            case OpCode::GetUpvalue:
            case OpCode::SetUpvalue:
            case OpCode::RebindLocal: {
                if(code.size()-static_cast<std::size_t>(offset)<2){os<<"OP_LEXICAL_SLOT (truncated)\n";return static_cast<int>(code.size());}
                os<<(op==OpCode::GetUpvalue?"OP_GET_UPVALUE":op==OpCode::SetUpvalue?"OP_SET_UPVALUE":"OP_REBIND_LOCAL")
                  <<" "<<static_cast<int>(code[offset+1])<<"\n";return offset+2;
            }
            case OpCode::ArrayAppend: os<<"OP_ARRAY_APPEND\n";return offset+1;
            case OpCode::ArraySpread: os<<"OP_ARRAY_SPREAD\n";return offset+1;
            case OpCode::MapInsert: os<<"OP_MAP_INSERT\n";return offset+1;
            case OpCode::MapSpread: os<<"OP_MAP_SPREAD\n";return offset+1;
            case OpCode::DestructureArrayGet: os<<"OP_DESTRUCTURE_ARRAY_GET\n";return offset+1;
            case OpCode::DestructureMapGet: os<<"OP_DESTRUCTURE_MAP_GET\n";return offset+1;
            case OpCode::CheckTypeValue: os<<"OP_CHECK_TYPE_VALUE\n";return offset+1;
            case OpCode::CallCore: {
                const auto kind=code[offset+1];
                os << "OP_CALL_CORE " << (kind<core_builtin_count?core_builtin_names[kind]:"invalid") << "\n";
                return offset+2;
            }
            case OpCode::Call: {
                uint8_t arg_count = code[offset + 1];
                os << std::left << std::setw(18) << "OP_CALL" << " "
                   << static_cast<int>(arg_count) << " args\n";
                return offset + 2;
            }
            case OpCode::Return:
                os << "OP_RETURN\n";
                return offset + 1;
        }

        os << "UNKNOWN_OP (" << static_cast<int>(instruction) << ")\n";
        return offset + 1;
    }

    std::vector<uint8_t> code;
    std::vector<Value> constants;
    std::vector<int> lines;
    StackMapTable stack_maps;
};

} // namespace raven
