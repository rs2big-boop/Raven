#pragma once

#include <string>
#include <vector>

namespace raven::platform {

// Executes a program directly, passing each argument without a shell.
// Returns the child's exit code, or 1 if it could not be launched.
int run_process(const std::string& executable, const std::vector<std::string>& arguments);

} // namespace raven::platform
