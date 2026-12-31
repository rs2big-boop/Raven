#pragma once

#include <string>
#include <vector>

namespace raven::platform {

// Executes a program directly, passing each argument without a shell.
// Returns the child's exit code, or 1 if it could not be launched.
// If stdout_path is non-empty, capture the child's standard output in that file.
int run_process(const std::string& executable, const std::vector<std::string>& arguments,
                const std::string& stdout_path = {});

} // namespace raven::platform
