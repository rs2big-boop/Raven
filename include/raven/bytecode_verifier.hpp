#pragma once

#include <string>
#include <vector>
#include <utility>
#include "raven/bytecode.hpp"

namespace raven {

struct VerificationResult {
    bool is_valid = true;
    std::string error_message;
};

class BytecodeVerifier {
public:
    static VerificationResult verify(const Chunk& chunk,bool allow_guarded_call=true) {
        const auto& code = chunk.code;
        const auto& constants = chunk.constants;
        if (chunk.lines.size() != code.size()) {
            return {false, "Source line table does not match code size"};
        }
        // Validate branch and function targets only after decoding all instruction boundaries.
        std::vector<bool> boundaries(code.size() + 1, false);
        std::vector<std::pair<size_t, size_t>> targets;
        size_t offset = 0;

        while (offset < code.size()) {
            boundaries[offset] = true;
            uint8_t raw_op = code[offset];
            if (raw_op > static_cast<uint8_t>(allow_guarded_call?OpCode::CheckTypeValue:OpCode::SliceChecked)) {
                return {false, "Invalid opcode byte " + std::to_string(static_cast<int>(raw_op)) + " at offset " + std::to_string(offset)};
            }

            OpCode op = static_cast<OpCode>(raw_op);
            switch (op) {
                case OpCode::Constant:
                case OpCode::DefineGlobal:
                case OpCode::GetGlobal:
                case OpCode::SetGlobal:
                case OpCode::CheckType: {
                    if (offset + 1 >= code.size()) {
                        return {false, "Truncated constant operand at offset " + std::to_string(offset)};
                    }
                    uint8_t const_idx = code[offset + 1];
                    if (const_idx >= constants.size()) {
                        return {false, "Constant index " + std::to_string(const_idx) + " out of bounds (pool size: " + std::to_string(constants.size()) + ") at offset " + std::to_string(offset)};
                    }
                    if (op != OpCode::Constant && !constants[const_idx].is_string()) {
                        return {false, "Expected string constant at offset " + std::to_string(offset)};
                    }
                    offset += 2;
                    break;
                }
                case OpCode::ConstantLong:
                case OpCode::DefineGlobalLong:
                case OpCode::GetGlobalLong:
                case OpCode::SetGlobalLong:
                case OpCode::CheckTypeLong: {
                    if (offset + 3 >= code.size()) {
                        return {false, "Truncated long constant operand at offset " + std::to_string(offset)};
                    }
                    uint32_t const_idx = (static_cast<uint32_t>(code[offset + 1]) << 16)
                                       | (static_cast<uint32_t>(code[offset + 2]) << 8)
                                       |  static_cast<uint32_t>(code[offset + 3]);
                    if (const_idx >= constants.size()) {
                        return {false, "Long constant index " + std::to_string(const_idx) + " out of bounds (pool size: " + std::to_string(constants.size()) + ") at offset " + std::to_string(offset)};
                    }
                    if (op != OpCode::ConstantLong && !constants[const_idx].is_string()) {
                        return {false, "Expected string constant at offset " + std::to_string(offset)};
                    }
                    offset += 4;
                    break;
                }
                case OpCode::BuildArrayLong:
                case OpCode::BuildMapLong: {
                    if (offset + 3 >= code.size()) {
                        return {false, "Truncated long collection operand at offset " + std::to_string(offset)};
                    }
                    offset += 4;
                    break;
                }
                case OpCode::MakeClosure: {
                    if(code.size()-offset<7)return {false,"Truncated closure operands"};
                    const auto index24=[&](size_t start){
                        return (uint32_t(code[start])<<16)|(uint32_t(code[start+1])<<8)|code[start+2];
                    };
                    const auto fn=index24(offset+1),captures=index24(offset+4);
                    if(fn>=constants.size()||!constants[fn].is_callable()||
                       !dynamic_cast<BytecodeFunction*>(constants[fn].as_callable().get())||
                       captures>=constants.size()||!constants[captures].is_string())
                        return {false,"Invalid closure constant operands"};
                    const auto& descriptors=constants[captures].as_string();
                    if(descriptors.size()>510||descriptors.size()%2)
                        return {false,"Invalid closure capture descriptor length"};
                    for(size_t i=0;i<descriptors.size();i+=2)
                        if(static_cast<unsigned char>(descriptors[i])>1)return {false,"Invalid closure capture source"};
                    offset+=7;break;
                }
                case OpCode::CallCore:
                    if(offset+1>=code.size()||code[offset+1]>=core_builtin_count)
                        return {false,"Invalid guarded builtin operand at offset "+std::to_string(offset)};
                    offset+=2;
                    break;
                case OpCode::SliceChecked:
                    if (offset + 1 >= code.size() || code[offset + 1] > 3) {
                        return {false, "Invalid slice bounds flags"};
                    }
                    offset += 2;
                    break;
                case OpCode::GetLocal:
                case OpCode::SetLocal:
                case OpCode::GetUpvalue:
                case OpCode::SetUpvalue:
                case OpCode::RebindLocal:
                case OpCode::BuildArray:
                case OpCode::BuildMap:
                case OpCode::Call: {
                    if (offset + 1 >= code.size()) {
                        return {false, "Truncated operand at offset " + std::to_string(offset)};
                    }
                    offset += 2;
                    break;
                }
                case OpCode::Jump:
                case OpCode::JumpIfFalse:
                case OpCode::JumpIfNotNil: {
                    if (offset + 2 >= code.size()) {
                        return {false, "Truncated jump offset at offset " + std::to_string(offset)};
                    }
                    uint16_t jump = (static_cast<uint16_t>(code[offset + 1]) << 8) | code[offset + 2];
                    size_t target = offset + 3 + jump;
                    if (target > code.size()) {
                        return {false, "Jump target " + std::to_string(target) + " exceeds code bounds at offset " + std::to_string(offset)};
                    }
                    targets.emplace_back(offset, target);
                    offset += 3;
                    break;
                }
                case OpCode::Loop: {
                    if (offset + 2 >= code.size()) {
                        return {false, "Truncated loop offset at offset " + std::to_string(offset)};
                    }
                    uint16_t jump = (static_cast<uint16_t>(code[offset + 1]) << 8) | code[offset + 2];
                    if (offset + 3 < jump) {
                        return {false, "Loop underflow target at offset " + std::to_string(offset)};
                    }
                    targets.emplace_back(offset, offset + 3 - jump);
                    offset += 3;
                    break;
                }
                default: {
                    offset += 1;
                    break;
                }
            }
        }

        boundaries[code.size()] = true;
        for (const auto& [source, target] : targets) {
            if (!boundaries[target]) {
                return {false, "Branch at offset " + std::to_string(source) +
                    " targets the middle of an instruction"};
            }
        }
        for (const auto& constant : constants) {
            if (!constant.is_callable()) continue;
            auto* fn = dynamic_cast<BytecodeFunction*>(constant.as_callable().get());
            if (!fn) continue;
            if (fn->entry_ip() >= code.size() || !boundaries[fn->entry_ip()]) {
                return {false, "Invalid function entry for " + fn->name()};
            }
            if (fn->arity() < 0 || fn->arity() > 255) {
                return {false, "Invalid function arity for " + fn->name()};
            }
        }
        return {true, ""};
    }
};

} // namespace raven
