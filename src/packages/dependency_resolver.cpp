#include "raven/packages/dependency_resolver.hpp"
#include <algorithm>

namespace raven::packages {

void DependencyResolver::add_package(const Dependency& dep) {
    auto normalized = dep;
    auto& names = normalized.dependencies;
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    registry_[dep.name] = std::move(normalized);
}

void DependencyResolver::clear() { registry_.clear(); }

bool DependencyResolver::resolve(std::vector<std::string>& install_order, std::string& error_message) {
    install_order.clear();
    error_message.clear();

    // Deterministic postorder, independent of registry hash/insertion order.
    // An explicit stack also handles long dependency chains without using
    // the native call stack. Unregistered names retain the existing leaf
    // semantics; this is graph ordering, not a version-constraint solver.
    std::vector<const std::string*> roots;
    roots.reserve(registry_.size());
    for (const auto& [name, _] : registry_) roots.push_back(&name);
    std::sort(roots.begin(), roots.end(), [](auto a, auto b) { return *a < *b; });
    enum class State { visiting, done };
    std::unordered_map<std::string, State> state;
    state.reserve(registry_.size());
    struct Frame { const std::string* name; const Dependency* dep; std::size_t next=0; };
    std::vector<Frame> stack;
    std::vector<std::string> order;
    order.reserve(registry_.size());
    auto push = [&](const std::string& name) {
        const auto it = registry_.find(name);
        stack.push_back({&name, it == registry_.end() ? nullptr : &it->second});
        state.emplace(name, State::visiting);
    };
    for (const auto* root : roots) {
        if (state.count(*root)) continue;
        push(*root);
        while (!stack.empty()) {
            auto& frame = stack.back();
            if (frame.dep && frame.next < frame.dep->dependencies.size()) {
                const auto& child = frame.dep->dependencies[frame.next++];
                const auto found = state.find(child);
                if (found == state.end()) push(child);
                else if (found->second == State::visiting) {
                    error_message = "Circular dependency detected involving: " + child;
                    return false;
                }
                continue;
            }
            state.at(*frame.name) = State::done;
            order.push_back(*frame.name);
            stack.pop_back();
        }
    }
    install_order.swap(order);
    return true;
}

} // namespace raven::packages
