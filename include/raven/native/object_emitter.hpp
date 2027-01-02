#pragma once
#include "raven/ast.hpp"

namespace raven::native {
bool emit_object(const std::vector<std::shared_ptr<Stmt>>& statements, const std::string& output);
}
