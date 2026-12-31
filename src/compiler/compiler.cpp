#include "raven/compiler.hpp"
#include <algorithm>
#include <stdexcept>

namespace raven {

Compiler::Compiler(Chunk& chunk) : chunk_(chunk) {}

bool Compiler::compile(const std::vector<std::shared_ptr<Stmt>>& statements) {
    error_message_.clear();
    try {
        for (const auto& stmt : statements) {
            if (stmt) stmt->accept(*this);
        }
        emit_op(OpCode::Return);
        return true;
    } catch (const std::runtime_error& error) {
        error_message_ = error.what();
        chunk_ = Chunk{};
        locals_.clear();
        loop_stack_.clear();
        scope_depth_ = 0;
        return false;
    }
}

[[noreturn]] void Compiler::fail(const std::string& message) const {
    throw std::runtime_error("Bytecode compilation: " + message);
}

void Compiler::add_local(const Token& name) {
    if (locals_.size() >= 256) fail("too many local variables (maximum 256)");
    locals_.push_back(Local{name, scope_depth_});
}

void Compiler::emit_byte(uint8_t byte, int line) {
    chunk_.write(byte, line == 0 ? current_line_ : line);
}

void Compiler::emit_op(OpCode op, int line) {
    chunk_.write_op(op, line == 0 ? current_line_ : line);
}

int Compiler::emit_jump(OpCode op, int line) {
    emit_op(op, line);
    emit_byte(0xff, line);
    emit_byte(0xff, line);
    return static_cast<int>(chunk_.code.size()) - 2;
}

void Compiler::patch_jump(int offset) {
    int jump = static_cast<int>(chunk_.code.size()) - offset - 2;
    if (jump < 0 || jump > 65535) fail("branch exceeds 65535 byte limit");
    chunk_.code[offset] = static_cast<uint8_t>((jump >> 8) & 0xff);
    chunk_.code[offset + 1] = static_cast<uint8_t>(jump & 0xff);
}

void Compiler::emit_loop(int loop_start, int line) {
    uint32_t safepoint_offset = static_cast<uint32_t>(chunk_.code.size());
    emit_op(OpCode::Loop, line);
    int jump = static_cast<int>(chunk_.code.size()) - loop_start + 2;
    if (jump < 0 || jump > 65535) fail("loop exceeds 65535 byte limit");
    emit_byte(static_cast<uint8_t>((jump >> 8) & 0xff), line);
    emit_byte(static_cast<uint8_t>(jump & 0xff), line);

    StackMap sm;
    sm.bytecode_offset = safepoint_offset;
    sm.local_slots_bitmap.resize(locals_.size(), true);
    sm.operand_stack_bitmap.clear();
    chunk_.stack_maps.add_map(std::move(sm));
}

uint32_t Compiler::make_constant(Value value) {
    if (chunk_.constants.size() >= (1u << 24)) fail("constant pool exceeds 24-bit limit");
    int constant = chunk_.add_constant(std::move(value));
    return static_cast<uint32_t>(constant);
}

// emit_constant: encodes the constant-load instruction using the minimal
// byte-width encoding.  Indices 0-255 use the 2-byte Constant opcode;
// indices 256-16,777,215 use the 4-byte ConstantLong opcode (24-bit big-endian).
void Compiler::emit_constant(Value value, int line) {
    uint32_t idx = make_constant(std::move(value));
    if (idx < 256) {
        emit_op(OpCode::Constant, line);
        emit_byte(static_cast<uint8_t>(idx), line);
    } else {
        emit_op(OpCode::ConstantLong, line);
        emit_byte(static_cast<uint8_t>((idx >> 16) & 0xff), line);
        emit_byte(static_cast<uint8_t>((idx >>  8) & 0xff), line);
        emit_byte(static_cast<uint8_t>( idx        & 0xff), line);
    }
}

void Compiler::emit_define_global(uint32_t name_idx, int line) {
    if (name_idx < 256) {
        emit_op(OpCode::DefineGlobal, line);
        emit_byte(static_cast<uint8_t>(name_idx), line);
    } else {
        emit_op(OpCode::DefineGlobalLong, line);
        emit_byte(static_cast<uint8_t>((name_idx >> 16) & 0xff), line);
        emit_byte(static_cast<uint8_t>((name_idx >>  8) & 0xff), line);
        emit_byte(static_cast<uint8_t>( name_idx        & 0xff), line);
    }
}

void Compiler::emit_get_global(uint32_t name_idx, int line) {
    if (name_idx < 256) {
        emit_op(OpCode::GetGlobal, line);
        emit_byte(static_cast<uint8_t>(name_idx), line);
    } else {
        emit_op(OpCode::GetGlobalLong, line);
        emit_byte(static_cast<uint8_t>((name_idx >> 16) & 0xff), line);
        emit_byte(static_cast<uint8_t>((name_idx >>  8) & 0xff), line);
        emit_byte(static_cast<uint8_t>( name_idx        & 0xff), line);
    }
}

void Compiler::emit_set_global(uint32_t name_idx, int line) {
    if (name_idx < 256) {
        emit_op(OpCode::SetGlobal, line);
        emit_byte(static_cast<uint8_t>(name_idx), line);
    } else {
        emit_op(OpCode::SetGlobalLong, line);
        emit_byte(static_cast<uint8_t>((name_idx >> 16) & 0xff), line);
        emit_byte(static_cast<uint8_t>((name_idx >>  8) & 0xff), line);
        emit_byte(static_cast<uint8_t>( name_idx        & 0xff), line);
    }
}

void Compiler::visit(const BinaryExpr& expr) {
    if (expr.op.type == TokenType::QuestionQuestion) {
        expr.left->accept(*this);
        int end_jump = emit_jump(OpCode::JumpIfNotNil);
        emit_op(OpCode::Pop);
        expr.right->accept(*this);
        patch_jump(end_jump);
        return;
    }

    if (expr.op.type == TokenType::Is) {
        expr.left->accept(*this);
        std::string type_name;
        if (auto* var = dynamic_cast<const VariableExpr*>(expr.right.get())) {
            type_name = var->name.lexeme;
        } else {
            type_name = "unknown";
        }
        uint32_t const_idx = make_constant(Value(type_name));
        if (const_idx < 256) {
            emit_op(OpCode::CheckType);
            emit_byte(static_cast<uint8_t>(const_idx));
        } else {
            emit_op(OpCode::CheckTypeLong);
            emit_byte(static_cast<uint8_t>(const_idx >> 16));
            emit_byte(static_cast<uint8_t>(const_idx >> 8));
            emit_byte(static_cast<uint8_t>(const_idx));
        }
        return;
    }

    expr.left->accept(*this);
    expr.right->accept(*this);

    current_line_ = expr.op.line;
    switch (expr.op.type) {
        case TokenType::Plus: emit_op(OpCode::Add); break;
        case TokenType::Minus: emit_op(OpCode::Subtract); break;
        case TokenType::Star: emit_op(OpCode::Multiply); break;
        case TokenType::Slash: emit_op(OpCode::Divide); break;
        case TokenType::Percent: emit_op(OpCode::Modulo); break;
        case TokenType::EqualEqual: emit_op(OpCode::Equal); break;
        case TokenType::BangEqual: emit_op(OpCode::NotEqual); break;
        case TokenType::Greater: emit_op(OpCode::Greater); break;
        case TokenType::GreaterEqual: emit_op(OpCode::GreaterEqual); break;
        case TokenType::Less: emit_op(OpCode::Less); break;
        case TokenType::LessEqual: emit_op(OpCode::LessEqual); break;
        default: fail("unsupported binary operator: " + expr.op.lexeme);
    }
}

void Compiler::visit(const GroupingExpr& expr) {
    expr.expression->accept(*this);
}

void Compiler::visit(const LiteralExpr& expr) {
    if (expr.value.is_nil()) {
        emit_op(OpCode::Nil);
    } else if (expr.value.is_bool()) {
        emit_op(expr.value.as_bool() ? OpCode::True : OpCode::False);
    } else {
        emit_constant(expr.value);
    }
}

void Compiler::visit(const UnaryExpr& expr) {
    if (expr.op.type == TokenType::DotDotDot) fail("spread requires the interpreter");
    if (expr.op.type == TokenType::Move) {
        const auto* var_expr = dynamic_cast<const VariableExpr*>(expr.right.get());
        if (var_expr) {
            int arg = resolve_local(var_expr->name);
            if (arg != -1) {
                emit_op(OpCode::GetLocal, var_expr->name.line);
                emit_byte(static_cast<uint8_t>(arg), var_expr->name.line);
                emit_constant(Value(var_expr->name.lexeme), var_expr->name.line);
                emit_op(OpCode::MakeMoved, var_expr->name.line);
                emit_op(OpCode::SetLocal, var_expr->name.line);
                emit_byte(static_cast<uint8_t>(arg), var_expr->name.line);
                emit_op(OpCode::Pop, var_expr->name.line);
                return;
            } else {
                uint32_t name = make_constant(Value(var_expr->name.lexeme));
                emit_get_global(name, var_expr->name.line);
                emit_constant(Value(var_expr->name.lexeme), var_expr->name.line);
                emit_op(OpCode::MakeMoved, var_expr->name.line);
                emit_set_global(name, var_expr->name.line);
                emit_op(OpCode::Pop, var_expr->name.line);
                return;
            }
        }
        fail("move requires a variable");
    }
    if (expr.op.type != TokenType::Minus && expr.op.type != TokenType::Bang) {
        fail("unary operator requires the interpreter: " + expr.op.lexeme);
    }
    expr.right->accept(*this);
    current_line_ = expr.op.line;
    if (expr.op.type == TokenType::Minus) {
        emit_op(OpCode::Negate);
    } else if (expr.op.type == TokenType::Bang) {
        emit_op(OpCode::Not);
    }
}

int Compiler::resolve_local(const Token& name) {
    for (int i = static_cast<int>(locals_.size()) - 1; i >= 0; --i) {
        if (locals_[i].name.lexeme == name.lexeme) {
            return i;
        }
    }
    return -1;
}

void Compiler::visit(const VariableExpr& expr) {
    int arg = resolve_local(expr.name);
    if (arg != -1) {
        emit_op(OpCode::GetLocal, expr.name.line);
        emit_byte(static_cast<uint8_t>(arg), expr.name.line);
    } else {
        uint32_t name = make_constant(Value(expr.name.lexeme));
        emit_get_global(name, expr.name.line);
    }
}

void Compiler::visit(const AssignExpr& expr) {
    expr.value->accept(*this);
    int arg = resolve_local(expr.name);
    if (arg != -1) {
        emit_op(OpCode::SetLocal, expr.name.line);
        emit_byte(static_cast<uint8_t>(arg), expr.name.line);
    } else {
        uint32_t name = make_constant(Value(expr.name.lexeme));
        emit_set_global(name, expr.name.line);
    }
}

void Compiler::visit(const LogicalExpr& expr) {
    expr.left->accept(*this);
    if (expr.op.type == TokenType::PipePipe) {
        // If left is truthy, skip right
        int else_jump = emit_jump(OpCode::JumpIfFalse);
        int end_jump = emit_jump(OpCode::Jump);
        patch_jump(else_jump);
        emit_op(OpCode::Pop);
        expr.right->accept(*this);
        patch_jump(end_jump);
    } else if (expr.op.type == TokenType::AmpAmp) {
        // If left is falsy, skip right
        int end_jump = emit_jump(OpCode::JumpIfFalse);
        emit_op(OpCode::Pop);
        expr.right->accept(*this);
        patch_jump(end_jump);
    }
}

void Compiler::visit(const CallExpr& expr) {
    if (expr.arguments.size() > 255) fail("too many call arguments (maximum 255)");
    if (auto* var = dynamic_cast<const VariableExpr*>(expr.callee.get())) {
        const std::string& name = var->name.lexeme;
        int arity = static_cast<int>(expr.arguments.size());

        if (name == "len" && arity == 1) {
            expr.arguments[0]->accept(*this);
            emit_op(OpCode::Length, expr.paren.line);
            return;
        }
        if (name == "push" && arity == 2) {
            expr.arguments[0]->accept(*this);
            expr.arguments[1]->accept(*this);
            emit_op(OpCode::ArrayPush, expr.paren.line);
            return;
        }
        if (name == "pop" && arity == 1) {
            expr.arguments[0]->accept(*this);
            emit_op(OpCode::ArrayPop, expr.paren.line);
            return;
        }
        if (name == "arr_reverse" && arity == 1) {
            expr.arguments[0]->accept(*this);
            emit_op(OpCode::ArrayReverse, expr.paren.line);
            return;
        }
        if (name == "keys" && arity == 1) {
            expr.arguments[0]->accept(*this);
            emit_op(OpCode::MapKeys, expr.paren.line);
            return;
        }
        if (name == "values" && arity == 1) {
            expr.arguments[0]->accept(*this);
            emit_op(OpCode::MapValues, expr.paren.line);
            return;
        }
        if (name == "map_has_key" && arity == 2) {
            expr.arguments[0]->accept(*this);
            expr.arguments[1]->accept(*this);
            emit_op(OpCode::MapHasKey, expr.paren.line);
            return;
        }
        if (name == "type" && arity == 1) {
            expr.arguments[0]->accept(*this);
            emit_op(OpCode::TypeOf, expr.paren.line);
            return;
        }
        if (name == "str" && arity == 1) {
            expr.arguments[0]->accept(*this);
            emit_op(OpCode::ToString, expr.paren.line);
            return;
        }
        if (name == "num" && arity == 1) {
            expr.arguments[0]->accept(*this);
            emit_op(OpCode::ToNumber, expr.paren.line);
            return;
        }
    }

    expr.callee->accept(*this);
    for (const auto& arg : expr.arguments) {
        arg->accept(*this);
    }
    uint32_t safepoint_offset = static_cast<uint32_t>(chunk_.code.size());
    emit_op(OpCode::Call, expr.paren.line);
    emit_byte(static_cast<uint8_t>(expr.arguments.size()), expr.paren.line);

    StackMap sm;
    sm.bytecode_offset = safepoint_offset;
    sm.local_slots_bitmap.resize(locals_.size(), true);
    sm.operand_stack_bitmap.resize(expr.arguments.size() + 1, true);
    chunk_.stack_maps.add_map(std::move(sm));
}

void Compiler::visit(const ArrayExpr& expr) {
    if (expr.elements.size() >= (1u << 24)) fail("array literal exceeds 24-bit limit");
    for (const auto& elem : expr.elements) {
        elem->accept(*this);
    }
    // BuildArray allocates a heap object; record a StackMap so the GC can
    // enumerate live roots if a safepoint is taken inside the allocator.
    uint32_t safepoint_offset = static_cast<uint32_t>(chunk_.code.size());
    const auto count = expr.elements.size();
    if (count < 256) {
        emit_op(OpCode::BuildArray);
        emit_byte(static_cast<uint8_t>(count));
    } else {
        emit_op(OpCode::BuildArrayLong);
        emit_byte(static_cast<uint8_t>(count >> 16));
        emit_byte(static_cast<uint8_t>(count >> 8));
        emit_byte(static_cast<uint8_t>(count));
    }

    StackMap sm;
    sm.bytecode_offset = safepoint_offset;
    sm.local_slots_bitmap.resize(locals_.size(), true);
    sm.operand_stack_bitmap.resize(expr.elements.size(), true);
    chunk_.stack_maps.add_map(std::move(sm));
}

void Compiler::visit(const MapExpr& expr) {
    if (expr.entries.size() >= (1u << 24)) fail("map literal exceeds 24-bit limit");
    for (const auto& entry : expr.entries) {
        entry.first->accept(*this);
        if (entry.second) entry.second->accept(*this);
        else emit_op(OpCode::Nil);
    }
    // BuildMap allocates a heap object; record a StackMap for the same reason.
    uint32_t safepoint_offset = static_cast<uint32_t>(chunk_.code.size());
    const auto count = expr.entries.size();
    if (count < 256) {
        emit_op(OpCode::BuildMap);
        emit_byte(static_cast<uint8_t>(count));
    } else {
        emit_op(OpCode::BuildMapLong);
        emit_byte(static_cast<uint8_t>(count >> 16));
        emit_byte(static_cast<uint8_t>(count >> 8));
        emit_byte(static_cast<uint8_t>(count));
    }

    StackMap sm;
    sm.bytecode_offset = safepoint_offset;
    sm.local_slots_bitmap.resize(locals_.size(), true);
    sm.operand_stack_bitmap.resize(expr.entries.size() * 2, true);
    chunk_.stack_maps.add_map(std::move(sm));
}

void Compiler::visit(const IndexExpr& expr) {
    expr.object->accept(*this);
    int skip = -1;
    if (expr.is_optional) {
        // A nil receiver must not evaluate the index or slice expressions.
        const int non_nil = emit_jump(OpCode::JumpIfNotNil);
        skip = emit_jump(OpCode::Jump);
        patch_jump(non_nil);
    }
    if (expr.is_slice) {
        if (expr.slice_start) expr.slice_start->accept(*this);
        else emit_op(OpCode::Nil);
        if (expr.slice_end) expr.slice_end->accept(*this);
        else emit_op(OpCode::Nil);
        emit_op(OpCode::SliceChecked);
        emit_byte((expr.slice_start ? 1 : 0) | (expr.slice_end ? 2 : 0));
    } else {
        expr.index->accept(*this);
        emit_op(expr.is_optional ? OpCode::IndexGetOptional : OpCode::IndexGet);
    }
    if (skip >= 0) patch_jump(skip);
}

void Compiler::visit(const IndexAssignExpr& expr) {
    expr.object->accept(*this);
    expr.index->accept(*this);
    expr.value->accept(*this);
    emit_op(OpCode::IndexSet);
}

void Compiler::visit(const PropertyExpr& expr) {
    expr.object->accept(*this);
    emit_constant(Value(expr.name.lexeme));
    emit_op(expr.is_optional ? OpCode::PropertyGetOptional : OpCode::PropertyGet);
}

void Compiler::visit(const PropertyAssignExpr& expr) {
    expr.object->accept(*this);
    emit_constant(Value(expr.name.lexeme));
    expr.value->accept(*this);
    emit_op(OpCode::PropertySet);
}

void Compiler::visit(const LambdaExpr& expr) {
    if (scope_depth_ != 0) fail("nested lambdas require interpreter closures");
    if (expr.params.size() > 255) fail("too many parameters (maximum 255)");
    if (expr.is_variadic || std::any_of(expr.param_defaults.begin(), expr.param_defaults.end(),
        [](const auto& value) { return static_cast<bool>(value); })) {
        fail("default or variadic parameters require the interpreter");
    }
    int jump_over = emit_jump(OpCode::Jump);
    size_t entry_ip = chunk_.code.size();

    scope_depth_++;
    for (const auto& param : expr.params) {
        add_local(param);
    }

    for (const auto& s : expr.body) {
        if (s) s->accept(*this);
    }

    emit_op(OpCode::Nil);
    emit_op(OpCode::Return);

    while (!locals_.empty() && locals_.back().depth >= scope_depth_) {
        locals_.pop_back();
    }
    scope_depth_--;

    patch_jump(jump_over);

    auto fn_obj = std::make_shared<BytecodeFunction>("<lambda>", static_cast<int>(expr.params.size()), entry_ip, &chunk_);
    emit_constant(Value(fn_obj));
}

void Compiler::visit(const PipelineExpr& expr) {
    // Raven evaluation is left-to-right, even though Call expects the
    // callable underneath its arguments.
    expr.left->accept(*this);
    expr.right->accept(*this);
    emit_op(OpCode::Swap);
    uint32_t safepoint_offset = static_cast<uint32_t>(chunk_.code.size());
    emit_op(OpCode::Call);
    emit_byte(1);

    StackMap sm;
    sm.bytecode_offset = safepoint_offset;
    sm.local_slots_bitmap.resize(locals_.size(), true);
    sm.operand_stack_bitmap.resize(2, true);
    chunk_.stack_maps.add_map(std::move(sm));
}

void Compiler::visit(const MatchExpr& expr) {
    // Retain the target on the operand stack, not in a frame-relative local:
    // a match can be nested inside any expression with live temporaries.
    expr.value->accept(*this);
    std::vector<int> end_jumps;

    for (const auto& arm : expr.arms) {
        if (arm.is_wildcard) {
            emit_op(OpCode::Pop); // target
            arm.body->accept(*this);
            end_jumps.push_back(emit_jump(OpCode::Jump));
            break;
        }

        emit_op(OpCode::Dup);
        arm.pattern->accept(*this);
        emit_op(OpCode::Equal);

        int next_arm_jump = emit_jump(OpCode::JumpIfFalse);
        emit_op(OpCode::Pop); // comparison
        emit_op(OpCode::Pop); // target
        arm.body->accept(*this);
        end_jumps.push_back(emit_jump(OpCode::Jump));

        patch_jump(next_arm_jump);
        emit_op(OpCode::Pop); // false comparison; try the next pattern
    }
    emit_op(OpCode::Pop); // unmatched target
    emit_op(OpCode::Nil);
    for (int j : end_jumps) patch_jump(j);
}

void Compiler::visit(const ExpressionStmt& stmt) {
    stmt.expression->accept(*this);
    emit_op(OpCode::Pop);
}

void Compiler::visit(const PrintStmt& stmt) {
    OpCode op = stmt.newline ? OpCode::Println : OpCode::Print;
    if (stmt.expressions.empty()) {
        if (stmt.expression) {
            stmt.expression->accept(*this);
            emit_op(op);
        } else if (stmt.newline) {
            emit_constant(Value(""));
            emit_op(OpCode::Println);
        }
        return;
    }
    for (size_t i = 0; i < stmt.expressions.size(); ++i) {
        if (i != 0) {
            emit_constant(Value(" "));
            emit_op(OpCode::Print);
        }
        stmt.expressions[i]->accept(*this);
        if (i + 1 == stmt.expressions.size()) {
            emit_op(op);
        } else {
            emit_op(OpCode::Print);
        }
    }
}

void Compiler::visit(const VarDeclStmt& stmt) {
    if (stmt.initializer) {
        stmt.initializer->accept(*this);
    } else {
        emit_op(OpCode::Nil);
    }
    if (!stmt.type_annotation.empty()) {
        emit_constant(Value(stmt.type_annotation), stmt.name.line);
        emit_constant(Value(stmt.name.lexeme), stmt.name.line);
        emit_op(OpCode::AssertDeclaredType, stmt.name.line);
    }
    if (scope_depth_ > 0) {
        add_local(stmt.name);
    } else {
        uint32_t name = make_constant(Value(stmt.name.lexeme));
        emit_define_global(name, stmt.name.line);
    }
}

void Compiler::visit(const DestructureStmt& stmt) {
    (void)stmt;
    fail("destructuring requires the interpreter");
}

void Compiler::visit(const UsingStmt& /*stmt*/) {
    // A scope pop is not resource cleanup. Use the interpreter until Corvus
    // implements guaranteed cleanup on every control-flow and exception edge.
    fail("using resource cleanup requires the interpreter");
}

void Compiler::visit(const BlockStmt& stmt) {
    scope_depth_++;
    for (const auto& s : stmt.statements) {
        if (s) s->accept(*this);
    }
    while (!locals_.empty() && locals_.back().depth >= scope_depth_) {
        emit_op(OpCode::Pop);
        locals_.pop_back();
    }
    scope_depth_--;
}

// A branch that returns on every path cannot reach the following jump.
static bool always_returns(const Stmt& statement) {
    if (dynamic_cast<const ReturnStmt*>(&statement)) return true;
    if (auto* block = dynamic_cast<const BlockStmt*>(&statement)) {
        return !block->statements.empty() && block->statements.back()
            && always_returns(*block->statements.back());
    }
    if (auto* branch = dynamic_cast<const IfStmt*>(&statement)) {
        return branch->else_branch && always_returns(*branch->then_branch)
            && always_returns(*branch->else_branch);
    }
    return false;
}

void Compiler::visit(const IfStmt& stmt) {
    stmt.condition->accept(*this);
    int then_jump = emit_jump(OpCode::JumpIfFalse);
    emit_op(OpCode::Pop);

    stmt.then_branch->accept(*this);
    const int else_jump = always_returns(*stmt.then_branch) ? -1 : emit_jump(OpCode::Jump);

    patch_jump(then_jump);
    emit_op(OpCode::Pop);

    if (stmt.else_branch) {
        stmt.else_branch->accept(*this);
    }
    if (else_jump >= 0) patch_jump(else_jump);
}

void Compiler::visit(const WhileStmt& stmt) {
    int loop_start = static_cast<int>(chunk_.code.size());
    loop_stack_.push_back(LoopContext{loop_start, scope_depth_, {}, false, {}});

    stmt.condition->accept(*this);

    int exit_jump = emit_jump(OpCode::JumpIfFalse);
    emit_op(OpCode::Pop);

    stmt.body->accept(*this);
    emit_loop(loop_start);

    patch_jump(exit_jump);
    emit_op(OpCode::Pop);

    for (int break_jump : loop_stack_.back().break_jumps) {
        patch_jump(break_jump);
    }
    loop_stack_.pop_back();
}

void Compiler::visit(const ForInStmt& stmt) {
    scope_depth_++;

    stmt.iterable->accept(*this);
    emit_op(OpCode::IterationSnapshot);
    std::string iter_name = "$for_iter_" + std::to_string(chunk_.code.size());
    Token iter_token{TokenType::Identifier, iter_name, stmt.variable.line, 0};
    add_local(iter_token);
    uint8_t iter_slot = static_cast<uint8_t>(locals_.size() - 1);

    emit_constant(Value(0.0));
    std::string idx_name = "$for_idx_" + std::to_string(chunk_.code.size());
    Token idx_token{TokenType::Identifier, idx_name, stmt.variable.line, 0};
    add_local(idx_token);
    uint8_t idx_slot = static_cast<uint8_t>(locals_.size() - 1);

    emit_op(OpCode::GetLocal);
    emit_byte(iter_slot);
    emit_op(OpCode::Length);
    std::string len_name = "$for_len_" + std::to_string(chunk_.code.size());
    Token len_token{TokenType::Identifier, len_name, stmt.variable.line, 0};
    add_local(len_token);
    uint8_t len_slot = static_cast<uint8_t>(locals_.size() - 1);

    emit_op(OpCode::Nil);
    add_local(stmt.variable);
    uint8_t var_slot = static_cast<uint8_t>(locals_.size() - 1);

    int loop_start = static_cast<int>(chunk_.code.size());
    loop_stack_.push_back(LoopContext{loop_start, scope_depth_, {}, true, {}});

    emit_op(OpCode::GetLocal);
    emit_byte(idx_slot);
    emit_op(OpCode::GetLocal);
    emit_byte(len_slot);
    emit_op(OpCode::Less);

    int exit_jump = emit_jump(OpCode::JumpIfFalse);
    emit_op(OpCode::Pop);

    emit_op(OpCode::GetLocal);
    emit_byte(iter_slot);
    emit_op(OpCode::GetLocal);
    emit_byte(idx_slot);
    emit_op(OpCode::IndexGet);
    emit_op(OpCode::SetLocal);
    emit_byte(var_slot);
    emit_op(OpCode::Pop);

    stmt.body->accept(*this);

    // Continue must execute the increment before rechecking the condition.
    for (int jump : loop_stack_.back().continue_jumps) patch_jump(jump);
    emit_op(OpCode::GetLocal);
    emit_byte(idx_slot);
    emit_constant(Value(1.0));
    emit_op(OpCode::Add);
    emit_op(OpCode::SetLocal);
    emit_byte(idx_slot);
    emit_op(OpCode::Pop);

    emit_loop(loop_start);

    patch_jump(exit_jump);
    emit_op(OpCode::Pop);

    for (int break_jump : loop_stack_.back().break_jumps) {
        patch_jump(break_jump);
    }
    loop_stack_.pop_back();

    while (!locals_.empty() && locals_.back().depth >= scope_depth_) {
        emit_op(OpCode::Pop);
        locals_.pop_back();
    }
    scope_depth_--;
}
void Compiler::visit(const TryCatchStmt& /*stmt*/) { fail("try/catch require the interpreter"); }
void Compiler::visit(const ThrowStmt& /*stmt*/) { fail("throw require the interpreter"); }
void Compiler::visit(const ImportStmt& /*stmt*/) { fail("imports require the interpreter"); }
void Compiler::visit(const StructStmt& /*stmt*/) { fail("structs require the interpreter"); }
void Compiler::visit(const ClassStmt& /*stmt*/) { fail("classes require the interpreter"); }
void Compiler::visit(const BreakStmt& /*stmt*/) {
    if (loop_stack_.empty()) fail("break outside a loop");
    int pop_count = 0;
    for (auto it = locals_.rbegin(); it != locals_.rend(); ++it) {
        if (it->depth > loop_stack_.back().scope_depth) pop_count++;
        else break;
    }
    for (int i = 0; i < pop_count; ++i) emit_op(OpCode::Pop);
    int jump = emit_jump(OpCode::Jump);
    loop_stack_.back().break_jumps.push_back(jump);
}
void Compiler::visit(const ContinueStmt& /*stmt*/) {
    if (loop_stack_.empty()) fail("continue outside a loop");
    int pop_count = 0;
    for (auto it = locals_.rbegin(); it != locals_.rend(); ++it) {
        if (it->depth > loop_stack_.back().scope_depth) pop_count++;
        else break;
    }
    for (int i = 0; i < pop_count; ++i) emit_op(OpCode::Pop);
    if (loop_stack_.back().forward_continue) {
        loop_stack_.back().continue_jumps.push_back(emit_jump(OpCode::Jump));
    } else {
        emit_loop(loop_stack_.back().start_ip);
    }
}
void Compiler::visit(const FunctionStmt& stmt) {
    if (stmt.is_async) fail("async functions require the interpreter");
    if (scope_depth_ != 0) fail("scoped function declarations require the interpreter");
    if (stmt.params.size() > 255) fail("too many parameters (maximum 255)");
    if (stmt.is_variadic || std::any_of(stmt.param_defaults.begin(), stmt.param_defaults.end(),
        [](const auto& value) { return static_cast<bool>(value); })) {
        fail("default or variadic parameters require the interpreter");
    }
    int jump_over = emit_jump(OpCode::Jump);
    size_t entry_ip = chunk_.code.size();

    scope_depth_++;
    for (const auto& param : stmt.params) {
        add_local(param);
    }

    for (const auto& s : stmt.body) {
        if (s) s->accept(*this);
    }

    emit_op(OpCode::Nil);
    emit_op(OpCode::Return);

    while (!locals_.empty() && locals_.back().depth >= scope_depth_) {
        locals_.pop_back();
    }
    scope_depth_--;

    patch_jump(jump_over);

    auto fn_obj = std::make_shared<BytecodeFunction>(stmt.name.lexeme, static_cast<int>(stmt.params.size()), entry_ip, &chunk_);
    emit_constant(Value(fn_obj));

    uint32_t name_const = make_constant(Value(stmt.name.lexeme));
    emit_define_global(name_const);
}
void Compiler::visit(const ReturnStmt& stmt) {
    if (stmt.value) {
        stmt.value->accept(*this);
    } else {
        emit_op(OpCode::Nil);
    }
    emit_op(OpCode::Return);
}

} // namespace raven
