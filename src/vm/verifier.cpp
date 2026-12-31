// Keep the historical helper backed by the canonical verifier.
#include "raven/bytecode_verifier.hpp"

namespace raven::vm {

struct VerificationResult {
    bool ok = true;
    std::string error_message;
};

VerificationResult verify_chunk_safety(const Chunk& chunk) {
    const auto result = BytecodeVerifier::verify(chunk);
    return {result.is_valid, result.error_message};
}

} // namespace raven::vm
