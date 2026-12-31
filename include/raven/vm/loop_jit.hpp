#pragma once
#include "raven/bytecode.hpp"
#include <memory>

namespace raven {

// One bounded compilation budget per invocation. No executable code or
// addresses are serialized into a Chunk or shared between VMs.
class LoopJit {
public:
    LoopJit();
    ~LoopJit();
    void backedge(const Chunk& chunk, size_t start, size_t end,
                  std::vector<Value>& stack, size_t base);
    bool compiled() const;
private:
    struct Trace;
    std::unique_ptr<Trace> trace_;
    size_t candidate_ = 0;
    unsigned hits_ = 0;
    bool attempted_ = false;
};
}
