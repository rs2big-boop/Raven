#include "raven/bytecode_serializer.hpp"
#include "raven/bytecode_verifier.hpp"

#include <array>
#include <algorithm>
#include <limits>
#include <cstring>
#include <fstream>

namespace raven {

namespace {
// Read incrementally; a truncated file with a forged length must not
// allocate gigabytes before proving those bytes exist.
template <typename Container>
bool read_bytes(std::istream& in, Container& dest, uint32_t count) {
    std::array<char, 8192> buffer{};
    while (count != 0) {
        auto amount = std::min<size_t>(count, buffer.size());
        if (!in.read(buffer.data(), static_cast<std::streamsize>(amount))) return false;
        dest.insert(dest.end(), buffer.data(), buffer.data() + amount);
        count -= static_cast<uint32_t>(amount);
    }
    return true;
}
// v1.2.0 used opcode 18 for newline Print. The development table inserted
// Println at 19, shifting that release's opcodes 19..49 by one. Rewriting only
// opcode bytes preserves operand values, jump offsets and function entries.
bool translate_release120(Chunk& chunk) {
    static_assert(static_cast<uint8_t>(OpCode::Print) == 18);
    static_assert(static_cast<uint8_t>(OpCode::Println) == 19);
    static_assert(static_cast<uint8_t>(OpCode::Return) == 50);
    for (size_t offset = 0; offset < chunk.code.size();) {
        const uint8_t old_op = chunk.code[offset];
        if (old_op > 49) return false;
        const uint8_t raw = old_op >= 18 ? old_op + 1 : old_op;
        size_t width = 1;
        switch (static_cast<OpCode>(raw)) {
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
                width = 2;
                break;
            case OpCode::JumpIfFalse:
            case OpCode::JumpIfNotNil:
            case OpCode::Jump:
            case OpCode::Loop:
                width = 3;
                break;
            case OpCode::ConstantLong:
            case OpCode::DefineGlobalLong:
            case OpCode::GetGlobalLong:
            case OpCode::SetGlobalLong:
                width = 4;
                break;
            default:
                break;
        }
        if (width > chunk.code.size() - offset) return false;
        chunk.code[offset] = raw;
        offset += width;
    }
    return true;
}
} // namespace

enum class SerializedType : uint8_t {
    Nil = 0,
    Bool = 1,
    Number = 2,
    String = 3,
    BytecodeFunction = 4
};

template <typename T>
static void write_raw(std::ostream& out, const T& value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(T));
}

template <typename T>
static bool read_raw(std::istream& in, T& value) {
    in.read(reinterpret_cast<char*>(&value), sizeof(T));
    return in.good();
}

bool BytecodeSerializer::serialize(const Chunk& chunk, std::ostream& out) {
    // 1. Magic & Version
    write_raw(out, MAGIC);
    write_raw(out, VERSION);

    // 2. Constant pool
    uint32_t const_count = static_cast<uint32_t>(chunk.constants.size());
    write_raw(out, const_count);

    for (const auto& val : chunk.constants) {
        if (val.is_nil()) {
            write_raw(out, SerializedType::Nil);
        } else if (val.is_bool()) {
            write_raw(out, SerializedType::Bool);
            uint8_t b = val.as_bool() ? 1 : 0;
            write_raw(out, b);
        } else if (val.is_number()) {
            write_raw(out, SerializedType::Number);
            double num = val.as_number();
            write_raw(out, num);
        } else if (val.is_string()) {
            write_raw(out, SerializedType::String);
            const std::string& str = val.as_string();
            uint32_t len = static_cast<uint32_t>(str.size());
            write_raw(out, len);
            out.write(str.data(), len);
        } else if (val.is_callable()) {
            auto* fn = dynamic_cast<BytecodeFunction*>(val.as_callable().get());
            if (fn) {
                write_raw(out, SerializedType::BytecodeFunction);
                uint32_t len = static_cast<uint32_t>(fn->name().size());
                write_raw(out, len);
                out.write(fn->name().data(), len);
                int32_t arity = fn->arity();
                write_raw(out, arity);
                uint64_t entry_ip = static_cast<uint64_t>(fn->entry_ip());
                write_raw(out, entry_ip);
            } else {
                write_raw(out, SerializedType::Nil);
            }
        } else {
            // Unserializable complex type -> emit nil
            write_raw(out, SerializedType::Nil);
        }
    }

    // 3. Bytecode instructions
    uint32_t code_size = static_cast<uint32_t>(chunk.code.size());
    write_raw(out, code_size);
    if (code_size > 0) {
        out.write(reinterpret_cast<const char*>(chunk.code.data()), code_size);
    }

    // 4. Source line numbers
    uint32_t lines_size = static_cast<uint32_t>(chunk.lines.size());
    write_raw(out, lines_size);
    for (int line : chunk.lines) {
        int32_t l = line;
        write_raw(out, l);
    }

    return out.good();
}

bool BytecodeSerializer::deserialize(std::istream& in, Chunk& chunk,
                                     LegacyBytecodeDialect legacy, std::string* error) {
    if (error) *error = "Malformed or truncated bytecode.";
    // Commit only after the entire payload is parsed successfully.
    Chunk decoded;

    // 1. Magic & Version
    uint32_t magic = 0;
    if (!read_raw(in, magic) || magic != MAGIC) {
        return false;
    }

    uint32_t version = 0;
    if (!read_raw(in, version)) return false;
    if (version == 1 && legacy == LegacyBytecodeDialect::Reject) {
        if (error) *error = "Ambiguous bytecode version 1. Recompile from .rvn source, or select "
                            "--legacy-v1=release-1.2.0 or --legacy-v1=development in rvm "
                            "only if you know which compiler produced the file.";
        return false;
    }
    if (version != 1 && version != VERSION) {
        if (error) *error = "Unsupported bytecode version " + std::to_string(version) +
                            " (expected version " + std::to_string(VERSION) + ").";
        return false;
    }
    if (version == VERSION && legacy != LegacyBytecodeDialect::Reject) {
        if (error) *error = "--legacy-v1 is only valid for bytecode version 1.";
        return false;
    }

    // 2. Constant pool
    uint32_t const_count = 0;
    if (!read_raw(in, const_count) || const_count > (1u << 24)) return false;

    for (uint32_t i = 0; i < const_count; ++i) {
        SerializedType type;
        if (!read_raw(in, type)) return false;

        switch (type) {
            case SerializedType::Nil:
                decoded.constants.push_back(Value());
                break;
            case SerializedType::Bool: {
                uint8_t b = 0;
                if (!read_raw(in, b) || b > 1) return false;
                decoded.constants.push_back(Value(b != 0));
                break;
            }
            case SerializedType::Number: {
                double num = 0.0;
                if (!read_raw(in, num)) return false;
                decoded.constants.push_back(Value(num));
                break;
            }
            case SerializedType::String: {
                uint32_t len = 0;
                if (!read_raw(in, len)) return false;
                std::string str;
                if (!read_bytes(in, str, len)) return false;
                decoded.constants.push_back(Value(std::move(str)));
                break;
            }
            case SerializedType::BytecodeFunction: {
                uint32_t len = 0;
                if (!read_raw(in, len)) return false;
                std::string fn_name;
                if (!read_bytes(in, fn_name, len)) return false;
                int32_t arity = 0;
                if (!read_raw(in, arity) || arity < 0 || arity > 255) return false;
                uint64_t entry_ip = 0;
                if (!read_raw(in, entry_ip) || entry_ip > std::numeric_limits<size_t>::max()) return false;
                auto fn = std::make_shared<BytecodeFunction>(std::move(fn_name), arity, static_cast<size_t>(entry_ip));
                decoded.constants.push_back(Value(fn));
                break;
            }
            default:
                return false;
        }
    }

    // 3. Bytecode instructions
    uint32_t code_size = 0;
    if (!read_raw(in, code_size)) return false;
    if (!read_bytes(in, decoded.code, code_size)) return false;

    // 4. Source lines
    uint32_t lines_size = 0;
    if (!read_raw(in, lines_size) || lines_size != code_size) return false;
    for (uint32_t i = 0; i < lines_size; ++i) {
        int32_t line = 0;
        if (!read_raw(in, line)) return false;
        decoded.lines.push_back(line);
    }

    if (version == 1) {
        if (legacy == LegacyBytecodeDialect::Release120 && !translate_release120(decoded)) {
            if (error) *error = "Invalid Raven v1.2.0 opcode or operand.";
            return false;
        }
        const auto verification = BytecodeVerifier::verify(decoded);
        if (!verification.is_valid) {
            if (error) *error = "Invalid legacy bytecode: " + verification.error_message;
            return false;
        }
    }

    chunk = std::move(decoded);
    if (error) error->clear();
    return true;
}

bool BytecodeSerializer::save_to_file(const std::string& path, const Chunk& chunk) {
    std::ofstream file(path, std::ios::binary);
    if (!file.is_open()) return false;
    return serialize(chunk, file);
}

bool BytecodeSerializer::load_from_file(const std::string& path, Chunk& chunk,
                                       LegacyBytecodeDialect legacy, std::string* error) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        if (error) *error = "Cannot open bytecode file.";
        return false;
    }
    return deserialize(file, chunk, legacy, error);
}

} // namespace raven
