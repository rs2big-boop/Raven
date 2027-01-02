#include "raven/native/native_compiler.hpp"
#include "raven/native/native_runtime.hpp"
#include "raven/runtime/builtin_kind.hpp"
#include "raven/runtime/source_bundle.hpp"
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/optimizer.hpp"
#include "raven/platform/filesystem.hpp"
#include "raven/platform/artifact_transaction.hpp"
#include "raven/platform/process.hpp"
#include "raven_native_crypto_dependencies.hpp"

#include <cstdlib>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <iostream>
#include <sstream>
#include <unordered_set>

#if !defined(_WIN32) && !defined(_WIN64)
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;

namespace raven::native {

namespace {

static std::string escape_cpp_string(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                const auto byte=static_cast<unsigned char>(c);
                if(byte<32||byte>=127){
                    // Exactly three octal digits: unlike C++ hex escapes,
                    // the next Raven character cannot extend the escape.
                    out+='\\';
                    out+=static_cast<char>('0'+(byte>>6));
                    out+=static_cast<char>('0'+((byte>>3)&7));
                    out+=static_cast<char>('0'+(byte&7));
                }else out+=c;
                break;
        }
    }
    out += "\"";
    return out;
}

// Preserve the full byte length even when a Raven string contains NUL.
static std::string cpp_owned_string(const std::string& value){
    return "std::string("+escape_cpp_string(value)+", "+std::to_string(value.size())+")";
}

static std::string var_ident(const std::string& name) {
    return "rvn_var_" + name;
}

static std::string fn_ident(const std::string& name) {
    return "rvn_fn_" + name;
}

static std::string val_ident(const std::string& name) {
    return "rvn_val_" + name;
}
static std::string guard_ident(const std::string& name){return "rvn_guard_"+name;}
static std::string defined_ident(const std::string& name){return "rvn_defined_"+name;}
static std::string global_ident(const std::string& name,const std::unordered_set<std::string>& functions){
    return functions.count(name)?val_ident(name):var_ident(name);
}
static std::pair<int,int> native_arity(const std::vector<Token>& params,const std::vector<std::shared_ptr<Expr>>& defaults,bool variadic){
    const std::size_t regular=variadic&& !params.empty()?params.size()-1:params.size();
    int minimum=0;for(std::size_t i=0;i<regular;++i)if(i>=defaults.size()||!defaults[i])++minimum;
    return {minimum,variadic?-1:static_cast<int>(params.size())};
}


// These expressions cannot mutate a binding, trigger a GC safepoint or
// observe relative evaluation order. A variable read may still throw, so two
// potentially failing reads must retain explicit left-to-right sequencing.
static bool scalar_literal(const Expr& expr){
    if(auto* grouped=dynamic_cast<const GroupingExpr*>(&expr))return scalar_literal(*grouped->expression);
    if(auto* literal=dynamic_cast<const LiteralExpr*>(&expr))
        return literal->value.is_nil()||literal->value.is_bool()||literal->value.is_number();
    return false;
}
static bool stable_read(const Expr& expr){
    if(auto* grouped=dynamic_cast<const GroupingExpr*>(&expr))return stable_read(*grouped->expression);
    return scalar_literal(expr)||dynamic_cast<const VariableExpr*>(&expr);
}

static const std::unordered_set<std::string> BUILTINS = {
    "print", "len", "push", "pop", "keys", "values", "type", "str", "num",
    "map", "filter", "reduce", "map_has_key", "clock", "time",
    "env", "get_env", "set_env"
};

// Delegate these standard functions to the interpreter's shared implementations
// (including binary I/O and type checking), not duplicated native semantics.
// Global Value bindings allow local variables and parameters to shadow them.
static const std::vector<std::string> SHARED_BUILTINS = {
    "array", "list", "dict",
    "len", "push", "pop", "arr_reverse", "sort_arr", "arr_capacity", "arr_reverse_range", "arr_rotate_range", "arr_search_bounds", "arr_swap", "arr_swap_remove", "arr_splice", "arr_fill_range", "arr_copy_into", "arr_filled", "arr_resize", "arr_reserve", "arr_extend", "arr_unique", "arr_sorted_by", "arr_chunk", "arr_zip", "arr_flatten_one", "keys", "values", "map_has_key", "map_merge", "map_delete", "count_if", "type",
    "map", "filter", "reduce", "time", "now", "clock",
    "chan_create", "chan_send", "chan_recv", "chan_recv_timeout", "chan_close", "chan_len", "chan_release", "env", "get_env", "set_env", "format_env", "parse_env", "native_parse_env", "gc_collect", "gc_stats",
    "read_file", "read_file_bounded", "read_asset", "write_file", "write_file_atomic", "append_file", "file_exists",
    "to_lower", "to_upper", "trim", "replace", "str_count", "text_count_occurrences", "text_index_from", "has_prefix", "has_suffix", "text_pad_pattern", "text_split_words", "text_title_space_bytes", "text_split_lines", "arr_contains", "unique", "flatten", "sum", "arr_min", "arr_max", "str_repeat", "text_repeat", "str_reverse", "text_reverse", "pad_left", "pad_right", "string_to_bytes", "string_from_bytes", "bytes_append_text", "bytes_append_byte", "split", "join", "contains", "index_of", "to_json", "parse_json", "to_csv", "parse_csv", "slice", "regex_match", "regex_replace",
    "range", "sleep", "rand", "rand_int", "char", "char_code", "utf8_is_valid", "utf8_length", "utf8_codepoint", "utf8_from_codepoint", "utf8_codepoints", "utf8_from_codepoints", "utf8_reverse", "utf8_is_alpha", "utf8_is_digit", "utf8_is_space", "utf8_is_upper", "utf8_is_lower", "utf8_to_upper", "utf8_to_lower", "utf8_nfc", "utf8_nfd", "utf8_nfkc", "utf8_nfkd", "utf8_casefold", "utf8_grapheme_count", "utf8_grapheme_slice", "utf8_graphemes", "utf8_grapheme_reverse", "crc32_ieee", "adler32_bytes", "gzip_available", "gzip_compress_bytes", "gzip_decompress_bytes", "panic", "assert",
    "base64_encode", "base64_decode", "hex_encode", "hex_decode",
    "audio_available", "audio_open", "audio_close", "audio_load_wav", "audio_pcm", "audio_unload",
    "audio_play", "audio_stop", "audio_playing", "audio_render", "audio_pump", "audio_stats",
    // Fixed-arity headless graphics and geometry operations use the same
    // runtime validation, ownership and renderer as AST/VM execution.
    // Native window/event functions are listed separately below.
    "gfx_canvas", "gfx_canvas_size", "gfx_canvas_resize", "gfx_canvas_resources", "gfx_close", "gfx_clear", "gfx_pixel", "gfx_get_pixel", "gfx_clear_rgba", "gfx_pixel_rgba", "gfx_get_pixel_rgba",
    "gfx_rect", "gfx_rect_batch", "gfx_rounded_rect_rgba", "gfx_ellipse_rgba", "gfx_ellipse_aa_rgba", "gfx_rounded_rect_aa_rgba", "gfx_gradient_rect", "gfx_gradient_radial", "gfx_fill_polygon", "gfx_fill_polygon_aa", "gfx_ellipse_outline_aa_rgba", "gfx_rounded_outline_aa_rgba", "gfx_line", "gfx_text", "gfx_text_size", "gfx_save_ppm", "gfx_save_png", "gfx_png_available", "gfx_load_png",
    "gfx_load_ppm", "gfx_blit", "gfx_copy_region", "gfx_blit_sprites", "gfx_blit_sprites_smooth", "gfx_blit_sprite_layers", "gfx_tilemap_create", "gfx_tilemap_update", "gfx_tilemap_at", "gfx_tilemap_query", "gfx_tilemap_draw", "gfx_tilemap_draw_world", "gfx_tilemap_stats", "gfx_tilemap_resources", "gfx_tilemap_close", "gfx_animation_create", "gfx_animation_sample", "gfx_animation_draw_batch", "gfx_animation_resources", "gfx_animation_close", "gfx_blit_rotated_sprites", "gfx_camera", "gfx_camera2", "gfx_camera2_get", "gfx_camera2_pan", "gfx_camera2_adjust_at", "gfx_blit_world_sprites", "gfx_project2", "gfx_unproject2", "gfx_project2_batch", "gfx_unproject2_batch", "gfx_camera_ortho", "gfx_set_backface_culling", "gfx_backface_culling", "gfx_set_texture_filter", "gfx_texture_filter", "gfx_triangle_profile_enable", "gfx_triangle_profile_reset", "gfx_triangle_profile", "gfx_project3", "gfx_unproject3", "gfx_project3_batch", "gfx_unproject3_batch", "gfx_camera_ray3", "gfx_depth_at", "gfx_surface_point3", "gfx_surface_point3_batch",
    "gfx_line3", "gfx_triangle3", "gfx_triangle_tex", "gfx_light3",
    "gfx_rotate3", "gfx_rotate4", "gfx_transform3", "gfx_transform4",
    "gfx_project4", "gfx_project4_batch", "gfx_project4_screen_batch", "gfx_unproject4_screen_batch", "gfx_unproject4", "gfx_tesseract_slice4", "gfx_line4", "gfx_triangle4", "gfx_mesh3", "gfx_mesh4",
    "gfx_load_obj", "gfx_mesh_tex3", "gfx_mesh3_create", "gfx_mesh3_box", "gfx_mesh3_sphere", "gfx_mesh4_tesseract", "gfx_mesh3_frustum", "gfx_mesh3_torus", "gfx_mesh3_heightfield", "gfx_mesh4_duoprism", "gfx_mesh4_simplex", "gfx_mesh4_cross_polytope", "gfx_mesh3_draw", "gfx_mesh3_draw_wireframe", "gfx_mesh3_draw_batch", "gfx_mesh3_draw_batch_wireframe", "gfx_mesh3_draw_batch_lit", "gfx_mesh3_draw_lit", "gfx_mesh3_draw_smooth_lit", "gfx_mesh3_draw_batch_smooth_lit", "gfx_mesh3_pick", "gfx_mesh3_pick_batch",
    "gfx_mesh3_close", "gfx_mesh3_stats", "gfx_mesh3_resources",
    "gfx_mesh_resources", "gfx_mesh_tex3_create", "gfx_mesh_tex3_draw", "gfx_mesh_tex3_draw_batch", "gfx_mesh_tex3_draw_batch_lit", "gfx_mesh_tex3_draw_lit",
    "gfx_mesh4_create", "gfx_mesh4_draw", "gfx_mesh4_pick", "gfx_mesh4_pick_batch", "gfx_mesh4_draw_wireframe", "gfx_mesh4_draw_batch", "gfx_mesh4_draw_batch_wireframe", "gfx_mesh4_draw_batch_lit", "gfx_mesh4_draw_lit", "gfx_mesh4_close", "gfx_mesh4_stats",
    "phys_aabb_overlap", "phys_aabb_pairs", "phys_sphere_overlap", "phys_sweep_aabb", "phys_sweep_aabb_first", "phys_sweep_sphere", "phys_bounce",
    // Retained software UI and synthetic input.
    "gfx_ui_create", "gfx_ui_add", "gfx_ui_set", "gfx_ui_close",
    "gfx_ui_layout", "gfx_ui_rect", "gfx_ui_hit", "gfx_ui_stats", "gfx_ui_resources", "gfx_ui_accessibility", "gfx_ui_shown", "gfx_ui_set_shown", "gfx_ui_set_layouts", "gfx_ui_set_alignment", "gfx_ui_reorder", "gfx_ui_tab_order",
    "gfx_ui_scrollable", "gfx_ui_scroll_info", "gfx_ui_set_scroll",
    "gfx_ui_virtual_rows", "gfx_ui_virtual_range", "gfx_ui_virtual_start", "gfx_ui_virtual_index", "gfx_ui_virtual_scroll_to",
    "gfx_ui_reveal", "gfx_ui_scrollbar", "gfx_ui_scrollbar_info", "gfx_ui_visible_rect",
    "gfx_ui_widget", "gfx_ui_checked", "gfx_ui_set_checked", "gfx_ui_set_checks", "gfx_ui_enabled", "gfx_ui_set_enabled", "gfx_ui_set_enabled_many", "gfx_ui_set_label", "gfx_ui_set_labels",
    "gfx_ui_number", "gfx_ui_set_number", "gfx_ui_set_numbers",
    "gfx_ui_value", "gfx_ui_set_value", "gfx_ui_set_values", "gfx_ui_placeholder", "gfx_ui_image", "gfx_ui_image_region", "gfx_ui_caret", "gfx_ui_selection", "gfx_ui_set_selection", "gfx_ui_edit",
    "gfx_ui_pointer_caret", "gfx_ui_focus_reveal", "gfx_ui_focused", "gfx_ui_set_focus", "gfx_ui_theme", "gfx_ui_style", "gfx_ui_corner_radius", "gfx_ui_border",
    "gfx_ui_dispatch", "gfx_ui_dispatch_events", "gfx_ui_damage", "gfx_ui_multi_damage", "gfx_ui_render",
    // Numeric transforms used by drawing/physics code. These preserve
    // the shared runtime's argument checks and conversion semantics.
    "str", "to_string", "to_str", "num", "int", "float", "bool", "abs", "min", "max", "clamp", "sqrt", "pow", "math_pow", "hypot", "math_hypot", "math_factorial", "math_mean", "math_variance", "math_stddev", "math_statistics", "math_lerp", "math_inverse_lerp", "math_smoothstep", "math_quantiles", "math_matmul", "math_matmul_exact", "math_matrix_transpose", "math_matrix_identity", "math_vector_norm", "math_vector_normalize", "math_vector_dot", "math_sum_exact", "math_vector_distance", "math_vector_cross3",
    "sin", "cos", "tan", "floor", "ceil", "round", "log", "exp", "gcd", "lcm",
    // Optional font layout uses the same dynamically loaded runtimes,
    // availability checks, caret geometry, and cache as AST/VM.
    "gfx_font_available", "gfx_font_load", "gfx_font_shaping_available",
    "gfx_font_load_shaped", "gfx_font_caret", "gfx_font_hit_caret",
    "gfx_font_close", "gfx_font_measure", "gfx_font_text", "gfx_font_stats",
    "gfx_ui_font",
    // Real SDL window operations use the existing shared runtime and its
    // handle/permission checks. Native clipboard remains outside this set.
    "gfx_gamepads_available", "gfx_gamepads_open", "gfx_gamepads_close", "gfx_gamepads_poll", "gfx_available", "gfx_open", "gfx_open_with_renderer", "gfx_renderer_info", "gfx_open_resizable", "gfx_window_set_size", "gfx_present", "gfx_present_stats",
    "gfx_poll", "gfx_key", "gfx_key_pressed", "gfx_key_released",
    "gfx_ui_input", "gfx_text_input", "gfx_ui_wheel_input", "gfx_ui_drag_input",
    "gfx_ui_poll", "gfx_ui_wait"
};
static const std::unordered_set<std::string> SHARED_BUILTIN_SET(
    SHARED_BUILTINS.begin(),SHARED_BUILTINS.end());

// Track only lexical outer names actually referenced by a lambda. Copies
// across block emitters preserve shadowing; nested lambdas propagate their
// capture use to the enclosing lambda when it must retain that binding.
struct CaptureContext {
    std::unordered_set<std::string>* used=nullptr;
    std::unordered_set<std::string> available;
    // Upcoming declarations in active lexical scopes. Ordinary reads
    // before a declaration still resolve the currently visible binding.
    std::unordered_set<std::string> pending;
    // A closure must not freeze an outer binding that a later declaration
    // in its enclosing environment could shadow. Reject only a use of
    // that name before it is shadowed by the closure's own declarations.
    std::unordered_set<std::string> blocked;
};
void native_potential_locals(const std::vector<std::shared_ptr<Stmt>>& body,
                             std::unordered_set<std::string>& names){
    for(const auto& stmt:body){
        if(auto* var=dynamic_cast<const VarDeclStmt*>(stmt.get()))names.insert(var->name.lexeme);
        else if(auto* fn=dynamic_cast<const FunctionStmt*>(stmt.get()))names.insert(fn->name.lexeme);
        else if(auto* unpack=dynamic_cast<const DestructureStmt*>(stmt.get()))
            for(const auto& name:unpack->names)names.insert(name.lexeme);
        // Blocks, iteration, catch and using scopes are analyzed when entered.
    }
}

class NativeExprEmitter : public ExprVisitor<std::string> {
public:
    NativeExprEmitter(const std::unordered_set<std::string>& known_functions,
                      std::unordered_set<std::string>& shared_references,
                      const std::unordered_set<std::string>& global_names,
                      std::unordered_set<std::string> locals={}, CaptureContext captures={})
        : known_functions_(known_functions), shared_references_(shared_references),global_names_(global_names),locals_(std::move(locals)),captures_(std::move(captures)) {}

    void add_local(const std::string& name){
        locals_.insert(name);captures_.available.erase(name);
        captures_.pending.erase(name);captures_.blocked.erase(name);
    }
    void prepare_scope(const std::vector<std::shared_ptr<Stmt>>& body,
                       const std::unordered_set<std::string>& declared={}){
        std::unordered_set<std::string> names;
        native_potential_locals(body,names);
        for(const auto& name:names)if(!declared.count(name))captures_.pending.insert(name);
    }
    void prepare_params(const std::vector<Token>& params){
        for(const auto& param:params)captures_.pending.insert(param.lexeme);
    }
    const auto& locals() const{return locals_;}
    const auto& capture_context()const{return captures_;}
    void check_capture(const std::string& name)const{
        if(captures_.blocked.count(name))
            throw std::runtime_error("Forward or ambiguous native lexical capture requires the interpreter: "+name);
    }
    void record_capture(const std::string& name){
        check_capture(name);
        if(captures_.used&&captures_.available.count(name))captures_.used->insert(name);
    }

    std::string emit(const Expr& expr) {
        return expr.accept(*this);
    }

    std::string visit(const BinaryExpr& expr) override {
        const auto l=emit(*expr.left);
        if(expr.op.type==TokenType::QuestionQuestion){
            // ?? is lazy, even when the right expression would throw.
            return "([&]() -> Value { Value _rvn_left = "+l+
                "; if(!_rvn_left.is_nil())return _rvn_left; return "+emit(*expr.right)+"; })()";
        }
        if(expr.op.type==TokenType::Is){
            if(auto* var=dynamic_cast<const VariableExpr*>(expr.right.get()))
                return "rvn_rt::is_type("+l+", "+escape_cpp_string(var->name.lexeme)+")";
            return "([&]() -> Value { Value _rvn_left = "+l+
                "; rvn_rt::TemporaryRoot _rvn_left_root(_rvn_left); Value _rvn_right = "+
                emit(*expr.right)+"; return rvn_rt::is_type(_rvn_left, _rvn_right.to_string()); })()";
        }
        const char* op=nullptr;
        switch(expr.op.type){
            case TokenType::Plus:op="add";break;
            case TokenType::Minus:op="sub";break;
            case TokenType::Star:op="mul";break;
            case TokenType::Slash:op="div";break;
            case TokenType::Percent:op="mod";break;
            case TokenType::EqualEqual:op="eq";break;
            case TokenType::BangEqual:op="neq";break;
            case TokenType::Less:op="lt";break;
            case TokenType::LessEqual:op="lte";break;
            case TokenType::Greater:op="gt";break;
            case TokenType::GreaterEqual:op="gte";break;
            default:return "Value()";
        }
        const auto r=emit(*expr.right);
        // An inline scalar constant has neither visible effects nor failure
        // paths. Borrow both arguments without copying a Value/GC root.
        if(scalar_literal(*expr.left)||scalar_literal(*expr.right))
            return "rvn_rt::"+std::string(op)+"("+l+", "+r+")";
        // Reading a slot may throw, but cannot change the already evaluated
        // left value; explicitly sequence references and extend temporaries.
        if(stable_read(*expr.right))
            return "([&]() -> Value { const Value& _rvn_left = "+l+
                "; const Value& _rvn_right = "+r+"; return rvn_rt::"+op+"(_rvn_left, _rvn_right); })()";
        // C++ function-argument evaluation is not left-to-right. Snapshot
        // the left operand before evaluating the right, not just its slot.
        return "([&]() -> Value { Value _rvn_left = "+l+
            "; rvn_rt::TemporaryRoot _rvn_left_root(_rvn_left); Value _rvn_right = "+
            r+"; return rvn_rt::"+op+"(_rvn_left, _rvn_right); })()";
    }

    std::string visit(const GroupingExpr& expr) override {
        return "(" + emit(*expr.expression) + ")";
    }

    std::string visit(const LiteralExpr& expr) override {
        if (expr.value.is_nil()) return "Value()";
        if (expr.value.is_bool()) return expr.value.as_bool() ? "Value(true)" : "Value(false)";
        if (expr.value.is_number()) {
            double n = expr.value.as_number();
            if (std::isnan(n)) return "Value(std::nan(\"\"))";
            if (std::isinf(n)) return n > 0 ? "Value(std::numeric_limits<double>::infinity())" : "Value(-std::numeric_limits<double>::infinity())";
            std::ostringstream ss;
            ss.imbue(std::locale::classic());
            ss << std::setprecision(17) << n;
            std::string s = ss.str();
            if (s.find('.') == std::string::npos && s.find('e') == std::string::npos && s.find('E') == std::string::npos) {
                s += ".0";
            }
            return "Value(" + s + ")";
        }
        if (expr.value.is_string()) {
            return "Value(" + cpp_owned_string(expr.value.as_string()) + ")";
        }
        return "Value()";
    }

    std::string visit(const UnaryExpr& expr) override {
        if (expr.op.type == TokenType::Bang) {
            return "rvn_rt::lnot(" + emit(*expr.right) + ")";
        }
        if (expr.op.type == TokenType::Minus) {
            return "rvn_rt::neg(" + emit(*expr.right) + ")";
        }
        if (expr.op.type == TokenType::Move) {
            if (auto* var_expr = dynamic_cast<const VariableExpr*>(expr.right.get())) {
                const auto& name=var_expr->name.lexeme;
                if(locals_.count(name)){record_capture(name);return var_ident(name)+".move_out("+escape_cpp_string(name)+")";}
                return "rvn_rt::move_binding("+binding_slot(name)+", "+escape_cpp_string(name)+")";
            }
            return "([&]() -> Value { throw std::runtime_error(\"Operand of 'move' must be a simple variable name.\"); })()";
        }
        return emit(*expr.right);
    }

    std::string visit(const VariableExpr& expr) override {
        const std::string& name = expr.name.lexeme;
        return "rvn_rt::read_binding("+binding_slot(name)+", "+escape_cpp_string(name)+")";
    }

    std::string visit(const AssignExpr& expr) override {
        const auto& name=expr.name.lexeme;
        record_shared(name);
        if(locals_.count(name)){record_capture(name);return var_ident(name)+".assign("+emit(*expr.value)+")";}
        if(global_names_.count(name))return "([&]() -> Value { Value _rvn_rhs="+emit(*expr.value)+";return rvn_rt::global_assign("+global_ident(name,known_functions_)+", "+defined_ident(name)+", std::move(_rvn_rhs), "+escape_cpp_string(name)+"); })()";
        if(SHARED_BUILTIN_SET.count(name))return "(" + var_ident(name) + " = " + emit(*expr.value) + ")";
        // Interpreter assignment evaluates the RHS before resolving the
        // target. Preserve that ordering even when the target is missing.
        return "([&]() -> Value { Value _rvn_rhs="+emit(*expr.value)+"; (void)_rvn_rhs; return rvn_rt::undefined_binding("+escape_cpp_string(name)+"); })()";
    }

    std::string visit(const LogicalExpr& expr) override {
        std::string l = emit(*expr.left);
        std::string r = emit(*expr.right);
        if (expr.op.type == TokenType::AmpAmp) {
            return "([&]() -> Value { Value _l = " + l + "; return _l.is_truthy() ? " + r + " : _l; })()";
        } else if (expr.op.type == TokenType::PipePipe) {
            return "([&]() -> Value { Value _l = " + l + "; return _l.is_truthy() ? _l : " + r + "; })()";
        }
        return "Value()";
    }

    std::string visit(const CallExpr& expr) override {
        std::vector<std::string> args;
        for(const auto& arg:expr.arguments)args.push_back(emit(*arg));
        std::string setup,dispatch,root_required="true";
        if(auto* var=dynamic_cast<const VariableExpr*>(expr.callee.get())){
            const auto& name=var->name.lexeme;
            if(name=="print"){
                std::string res="([&]() -> Value { rvn_rt::print(std::vector<Value>{";
                for(std::size_t i=0;i<args.size();++i){if(i)res+=", ";res+=args[i];}
                return res+"}, true); return Value(); })()";
            }
            if(auto kind=core_builtin_kind(name);kind&&args.size()==core_builtin_arities[static_cast<std::size_t>(*kind)]){
                const auto id="static_cast<CoreBuiltin>("+std::to_string(static_cast<std::size_t>(*kind))+")";
                root_required="!rvn_rt::original_core_call("+id+", _rvn_callee)";
                dispatch="rvn_rt::guarded_core_call("+id+", _rvn_callee, _rvn_args.values())";
            }else if(known_functions_.count(name)){
                root_required="!"+guard_ident(name)+".matches(_rvn_callee)";
                dispatch=guard_ident(name)+".invoke(_rvn_callee, _rvn_args.values())";
            }
        }
        if(dispatch.empty())dispatch="rvn_rt::call(_rvn_callee, _rvn_args.vector())";
        // Canonical static declarations and builtins have no lexical cells.
        // Other callables remain rooted during arguments and invocation.
        std::string res="([&]() -> Value { Value _rvn_callee = "+emit(*expr.callee)+
            "; rvn_rt::TemporaryRoot _rvn_callee_root(_rvn_callee, "+root_required+
            "); rvn_rt::RootedCallArguments<"+std::to_string(args.size())+"> _rvn_args; ";
        for(std::size_t i=0;i<args.size();++i)
            res+="_rvn_args.set("+std::to_string(i)+", "+args[i]+"); ";
        return res+"return "+dispatch+"; })()";
    }

    std::string visit(const ArrayExpr& expr) override {
        // Pure reads/literals cannot invoke a collector. Leave the compact
        // initializer list in place for them; otherwise root the result.
        bool simple=true;
        for(const auto& elem:expr.elements)if(!stable_read(*elem)&&!dynamic_cast<const LiteralExpr*>(elem.get()))simple=false;
        if(simple){
            std::string res="rvn_rt::make_array({";
            for(std::size_t i=0;i<expr.elements.size();++i){if(i)res+=", ";res+=emit(*expr.elements[i]);}
            return res+"})";
        }
        std::string res="([&]() -> Value { Value _rvn_array = rvn_rt::empty_array(); gc::ScopedRoot _rvn_array_root(_rvn_array); _rvn_array.as_array()->reserve("+std::to_string(expr.elements.size())+"); ";
        for(const auto& elem:expr.elements){
            const auto* unary=dynamic_cast<const UnaryExpr*>(elem.get());
            bool spread=unary&&unary->op.type==TokenType::DotDotDot;
            res+="rvn_rt::append_array(_rvn_array, "+emit(spread?*unary->right:*elem)+", "+(spread?"true":"false")+"); ";
        }
        return res+"return _rvn_array; })()";
    }

    std::string visit(const MapExpr& expr) override {
        // Literal keys with pure values have no observable collection or
        // key mutation before the aggregate is constructed.
        bool simple=true;
        for(const auto& [key,val]:expr.entries)
            if(!dynamic_cast<const LiteralExpr*>(key.get())||(val&&!stable_read(*val)&&!dynamic_cast<const LiteralExpr*>(val.get())))simple=false;
        if(simple){
            std::string res="rvn_rt::make_map({";
            for(std::size_t i=0;i<expr.entries.size();++i){
                if(i)res+=", ";
                const auto& [key,val]=expr.entries[i];
                const auto* literal=dynamic_cast<const LiteralExpr*>(key.get());
                res+="{"+cpp_owned_string(literal->value.to_string())+", "+(val?emit(*val):"Value()")+"}";
            }
            return res+"})";
        }
        std::string res="([&]() -> Value { Value _rvn_map = rvn_rt::empty_map(); gc::ScopedRoot _rvn_map_root(_rvn_map); _rvn_map.as_map()->reserve("+std::to_string(expr.entries.size())+"); ";
        for(const auto& [key,val]:expr.entries){
            if(const auto* unary=dynamic_cast<const UnaryExpr*>(key.get());unary&&unary->op.type==TokenType::DotDotDot){
                res+="rvn_rt::spread_map(_rvn_map, "+emit(*unary->right)+"); ";
                continue;
            }
            // AST converts the key after evaluation of the value. A
            // container key can be changed by that evaluation.
            res+="{ Value _rvn_key = "+emit(*key)+"; rvn_rt::TemporaryRoot _rvn_key_root(_rvn_key); Value _rvn_value = "+
                (val?emit(*val):"Value()")+"; (*_rvn_map.as_map())[_rvn_key.to_string()] = std::move(_rvn_value); } ";
        }
        return res+"return _rvn_map; })()";
    }

    std::string visit(const IndexExpr& expr) override {
        std::string code = "([&]() -> Value { Value _access_obj = " + emit(*expr.object) + "; ";
        if (expr.is_optional) code += "if (_access_obj.is_nil()) return Value(); ";
        code+="rvn_rt::TemporaryRoot _rvn_receiver_root(_access_obj); ";
        if (expr.is_slice) {
            std::string s_val = expr.slice_start ? emit(*expr.slice_start) : "Value()";
            std::string e_val = expr.slice_end ? emit(*expr.slice_end) : "Value()";
            std::string has_s = expr.slice_start ? "true" : "false";
            std::string has_e = expr.slice_end ? "true" : "false";
            code+="Value _access_start = "+s_val+"; ";
            if(expr.slice_start)code+="if(!_access_start.is_number()||!std::isfinite(_access_start.as_number()))throw std::runtime_error(\"Slice start index must be a finite number.\"); ";
            code+="if(!_access_obj.is_array()&&!_access_obj.is_string())throw std::runtime_error(\"Only arrays and strings can be sliced.\"); ";
            return code+"Value _access_end = "+e_val+
                "; return rvn_rt::slice(_access_obj, _access_start, _access_end, "+has_s+", "+has_e+"); })()";
        }
        std::string idx_str = expr.index ? emit(*expr.index) : "Value()";
        std::string opt_str = expr.is_optional ? "true" : "false";
        return code + "Value _access_idx = " + idx_str +
            "; return rvn_rt::index_get(_access_obj, _access_idx, " + opt_str + "); })()";
    }

    std::string visit(const IndexAssignExpr& expr) override {
        return "([&]() -> Value { Value _access_obj = " + emit(*expr.object) +
            "; Value _access_idx = " + emit(*expr.index) + "; Value _access_val = " +
            emit(*expr.value) + "; return rvn_rt::index_set(_access_obj, _access_idx, _access_val); })()";
    }

    std::string visit(const PropertyExpr& expr) override {
        std::string obj_str = emit(*expr.object);
        std::string prop = escape_cpp_string(expr.name.lexeme);
        std::string opt = expr.is_optional ? "true" : "false";
        return "rvn_rt::property_get(" + obj_str + ", " + prop + ", " + opt + ")";
    }

    std::string visit(const PropertyAssignExpr& expr) override {
        return "([&]() -> Value { Value _access_obj = " + emit(*expr.object) +
            "; Value _access_val = " + emit(*expr.value) + "; return rvn_rt::property_set(_access_obj, " +
            escape_cpp_string(expr.name.lexeme) + ", _access_val); })()";
    }

    std::string visit(const LambdaExpr& expr) override;
    std::string emit_closure(const std::string& name,const std::vector<Token>& params,
                             const std::vector<std::shared_ptr<Stmt>>& body,
                             const std::vector<std::shared_ptr<Expr>>& defaults,bool variadic);

    std::string visit(const PipelineExpr& expr) override {
        std::string l = emit(*expr.left);
        std::string r = emit(*expr.right);
        return "([&]() -> Value { Value _pipe_left = " + l +
               "; rvn_rt::TemporaryRoot _pipe_left_root(_pipe_left); Value _pipe_right = " + r +
               "; rvn_rt::TemporaryRoot _pipe_right_root(_pipe_right); return rvn_rt::call(_pipe_right, {_pipe_left}); })()";
    }

    std::string visit(const MatchExpr& expr) override {
        std::string val_str = emit(*expr.value);
        std::ostringstream ss;
        ss << "([&]() -> Value {\n"
           << "    Value _m = " << val_str << ";\n";
        for (const auto& arm : expr.arms) {
            if (arm.is_wildcard) {
                ss << "    return " << emit(*arm.body) << ";\n";
            } else if (arm.pattern) {
                ss << "    if ((rvn_rt::eq(_m, " << emit(*arm.pattern) << ")).is_truthy()) {\n"
                   << "        return " << emit(*arm.body) << ";\n"
                   << "    }\n";
            }
        }
        ss << "    return Value();\n"
           << "})()";
        return ss.str();
    }

private:
    std::string binding_slot(const std::string& name){
        if(locals_.count(name)){record_capture(name);return var_ident(name)+".get()";}
        record_shared(name);
        if(global_names_.count(name))return "rvn_rt::global_read("+global_ident(name,known_functions_)+", "+defined_ident(name)+", "+escape_cpp_string(name)+")";
        if(SHARED_BUILTIN_SET.count(name))return var_ident(name);
        return "rvn_rt::undefined_binding("+escape_cpp_string(name)+")";
    }
    void record_shared(const std::string& name){
        check_capture(name);
        if(!locals_.count(name)&&SHARED_BUILTIN_SET.count(name))shared_references_.insert(name);
    }
    const std::unordered_set<std::string>& known_functions_;
    std::unordered_set<std::string>& shared_references_;
    const std::unordered_set<std::string>& global_names_;
    std::unordered_set<std::string> locals_;
    CaptureContext captures_;
};

class NativeStmtEmitter : public StmtVisitor<void> {
public:
    NativeStmtEmitter(std::ostringstream& out,
                      const std::unordered_set<std::string>& known_functions,
                      std::unordered_set<std::string>& shared_references,
                      const std::unordered_set<std::string>& global_names,
                      int indent_level = 1,std::unordered_set<std::string> locals={},
                      std::unordered_set<std::string> declared={},bool top_level=false,CaptureContext captures={},
                      bool using_scope=false,bool* using_return=nullptr)
        : out_(out), known_functions_(known_functions), shared_references_(shared_references),global_names_(global_names),
          expr_emitter_(known_functions,shared_references,global_names,std::move(locals),std::move(captures)), indent_level_(indent_level),
          declared_(std::move(declared)),top_level_(top_level),using_scope_(using_scope),using_return_(using_return) {}

    void emit(const Stmt& stmt) {
        stmt.accept(*this);
    }

    void visit(const ExpressionStmt& stmt) override {
        indent();
        out_ << expr_emitter_.emit(*stmt.expression) << ";\n";
    }

    void visit(const PrintStmt& stmt) override {
        // A later argument may perform I/O itself; print each previous value
        // and the separating space before evaluating the next argument.
        if (stmt.expressions.empty()) {
            indent();
            out_ << "rvn_rt::print(std::vector<Value>{";
            if (stmt.expression) out_ << expr_emitter_.emit(*stmt.expression);
            out_ << "}, " << (stmt.newline ? "true" : "false") << ");\n";
            return;
        }
        for (size_t i = 0; i < stmt.expressions.size(); ++i) {
            if (i > 0) {
                indent();
                out_ << "rvn_rt::print(std::vector<Value>{Value(\" \")}, false);\n";
            }
            indent();
            out_ << "rvn_rt::print(std::vector<Value>{" << expr_emitter_.emit(*stmt.expressions[i])
                 << "}, " << (stmt.newline && i + 1 == stmt.expressions.size() ? "true" : "false") << ");\n";
        }
    }

    void visit(const VarDeclStmt& stmt) override {
        const auto init=stmt.initializer?expr_emitter_.emit(*stmt.initializer):"Value()";
        const auto target=emit_binding(stmt.name.lexeme,init);
        if (!stmt.type_annotation.empty()) {
            indent();
            out_ << "rvn_rt::assert_declared_type(" << target
                 << ", " << escape_cpp_string(stmt.type_annotation) << ", "
                 << escape_cpp_string(stmt.name.lexeme) << ");\n";
        }
    }

    void visit(const BlockStmt& stmt) override {
        indent();
        out_ << "{\n";
        NativeStmtEmitter inner(out_, known_functions_, shared_references_,global_names_, indent_level_ + 1,expr_emitter_.locals(),{},false,expr_emitter_.capture_context(),using_scope_,using_return_);
        inner.expr_emitter_.prepare_scope(stmt.statements);
        for (const auto& s : stmt.statements) {
            inner.emit(*s);
        }
        indent();
        out_ << "}\n";
    }

    void visit(const IfStmt& stmt) override {
        indent();
        out_ << "if ((" << expr_emitter_.emit(*stmt.condition) << ").is_truthy()) {\n";
        {
            NativeStmtEmitter inner(out_, known_functions_, shared_references_,global_names_, indent_level_ + 1,expr_emitter_.locals(),{},false,expr_emitter_.capture_context(),using_scope_,using_return_);
            if (stmt.then_branch) inner.emit(*stmt.then_branch);
        }
        if (stmt.else_branch) {
            indent();
            out_ << "} else {\n";
            NativeStmtEmitter inner(out_, known_functions_, shared_references_,global_names_, indent_level_ + 1,expr_emitter_.locals(),{},false,expr_emitter_.capture_context(),using_scope_,using_return_);
            inner.emit(*stmt.else_branch);
        }
        indent();
        out_ << "}\n";
    }

    void visit(const WhileStmt& stmt) override {
        indent();
        out_ << "while ((" << expr_emitter_.emit(*stmt.condition) << ").is_truthy()) {\n";
        {
            NativeStmtEmitter inner(out_, known_functions_, shared_references_,global_names_, indent_level_ + 1,expr_emitter_.locals(),{},false,expr_emitter_.capture_context(),using_scope_,using_return_);
            if (stmt.body) inner.emit(*stmt.body);
        }
        indent();
        out_ << "}\n";
    }

    void visit(const ForInStmt& stmt) override {
        indent();out_<<"{\n";++indent_level_;
        const auto snapshot="_rvn_iteration_"+std::to_string(tmp_counter_++);
        indent();out_<<"Value "<<snapshot<<"(std::make_shared<std::vector<Value>>(rvn_rt::for_in_iterable("<<expr_emitter_.emit(*stmt.iterable)<<")));\n";
        indent();out_<<"gc::ScopedRoot "<<snapshot<<"_root("<<snapshot<<");\n";
        indent();out_<<"for(const Value& _rvn_item : *"<<snapshot<<".as_array()){\n";
        indent();out_<<"    rvn_rt::NativeLocal "<<var_ident(stmt.variable.lexeme)<<"(_rvn_item);\n";
        {
            NativeStmtEmitter inner(out_, known_functions_, shared_references_,global_names_, indent_level_ + 1,expr_emitter_.locals(),{},false,expr_emitter_.capture_context(),using_scope_,using_return_);
            inner.expr_emitter_.add_local(stmt.variable.lexeme);inner.declared_.insert(stmt.variable.lexeme);
            if (stmt.body) inner.emit(*stmt.body);
        }
        indent();out_<<"}\n";--indent_level_;
        indent();out_<<"}\n";
    }

    void visit(const BreakStmt&) override {
        indent();
        out_ << "break;\n";
    }

    void visit(const ContinueStmt&) override {
        indent();
        out_ << "continue;\n";
    }

    void visit(const ReturnStmt& stmt) override {
        indent();
        if(using_scope_){
            if(!using_return_)throw std::runtime_error("Return outside a native function.");
            *using_return_=true;
            out_<<"throw rvn_rt::NativeUsingReturn("<<(stmt.value?expr_emitter_.emit(*stmt.value):"Value()")<<");\n";
        }else if(stmt.value)out_<<"return "<<expr_emitter_.emit(*stmt.value)<<";\n";
        else out_<<"return Value();\n";
    }

    void visit(const TryCatchStmt& stmt) override {
        indent();
        out_ << "try {\n";
        {
            NativeStmtEmitter inner(out_, known_functions_, shared_references_,global_names_, indent_level_ + 1,expr_emitter_.locals(),{},false,expr_emitter_.capture_context(),using_scope_,using_return_);
            if (stmt.try_block) inner.emit(*stmt.try_block);
        }
        indent();
        out_ << "} catch (const std::exception& _err) {\n";
        {
            indent_level_++;
            indent();
            out_ << "rvn_rt::NativeLocal " << var_ident(stmt.error_var.lexeme) << "(rvn_rt::native_exception_value(_err));\n";
            NativeStmtEmitter inner(out_, known_functions_, shared_references_,global_names_, indent_level_,expr_emitter_.locals(),{},false,expr_emitter_.capture_context(),using_scope_,using_return_);
            inner.expr_emitter_.add_local(stmt.error_var.lexeme);inner.declared_.insert(stmt.error_var.lexeme);
            if (stmt.catch_block) inner.emit(*stmt.catch_block);
            indent_level_--;
        }
        indent();
        out_ << "}\n";
    }

    void visit(const ThrowStmt& stmt) override {
        indent();
        out_ << "throw rvn_rt::NativeThrownValue(" << expr_emitter_.emit(*stmt.value) << ");\n";
    }

    void visit(const DestructureStmt& stmt) override {
        indent();
        std::string init = expr_emitter_.emit(*stmt.initializer);
        std::string tmp_name = "_destruct_tmp_" + std::to_string(tmp_counter_++);
        out_ << "rvn_rt::NativeLocal " << tmp_name << "{" << init << "};\n";
        for(std::size_t i=0;i<stmt.names.size();++i){
            const auto value=stmt.kind==DestructureKind::Array?
                "rvn_rt::destructure_array_elem("+tmp_name+".get(), "+std::to_string(i)+")":
                "rvn_rt::destructure_map_elem("+tmp_name+".get(), "+escape_cpp_string(stmt.names[i].lexeme)+")";
            emit_binding(stmt.names[i].lexeme,value);
        }
        // The initializer must not keep a large collection alive after
        // the bindings have copied their selected elements.
        indent();out_ << tmp_name << ".assign(Value());\n";
    }

    void visit(const UsingStmt& stmt) override {
        indent();out_<<"{\n";++indent_level_;
        const auto tmp="_rvn_using_"+std::to_string(tmp_counter_++);
        const auto binding=var_ident(stmt.name.lexeme);
        indent();out_<<"Value "<<tmp<<" = "<<expr_emitter_.emit(*stmt.initializer)<<";\n";
        indent();out_<<"gc::ScopedRoot "<<tmp<<"_root("<<tmp<<");\n";
        indent();out_<<"rvn_rt::NativeLocal "<<binding<<"("<<tmp<<");\n";
        indent();out_<<"rvn_rt::NativeUsingGuard "<<tmp<<"_guard("<<tmp<<","<<binding<<");\n";
        indent();out_<<"try {\n";
        {
            NativeStmtEmitter inner(out_,known_functions_,shared_references_,global_names_,indent_level_+1,expr_emitter_.locals(),{},false,expr_emitter_.capture_context(),true,using_return_);
            inner.expr_emitter_.add_local(stmt.name.lexeme);inner.declared_.insert(stmt.name.lexeme);
            inner.expr_emitter_.prepare_scope(stmt.body,inner.declared_);
            for(const auto& statement:stmt.body)inner.emit(*statement);
        }
        indent();out_<<"} catch (const rvn_rt::NativeUsingReturn&) {\n";
        indent();out_<<"    "<<tmp<<"_guard.finish();\n";
        indent();out_<<"    throw;\n";
        indent();out_<<"}\n";
        --indent_level_;indent();out_<<"}\n";
    }

    void visit(const StructStmt&) override {
        throw std::runtime_error("Scoped struct declarations require the interpreter.");
    }

    void visit(const ClassStmt&) override {
        throw std::runtime_error("Class declarations require the interpreter.");
    }

    void visit(const FunctionStmt& stmt) override {
        // Top-level declarations are emitted separately. Reserve a local
        // slot first so the closure can resolve its own mutable binding.
        if(top_level_)throw std::runtime_error("Unexpected native function declaration.");
        if(stmt.is_async)throw std::runtime_error("Async functions require the interpreter.");
        const auto& name=stmt.name.lexeme;
        if(!declared_.count(name))emit_binding(name,"Value()");
        const auto closure=expr_emitter_.emit_closure(name,stmt.params,stmt.body,stmt.param_defaults,stmt.is_variadic);
        emit_binding(name,closure);
    }

    void visit(const ImportStmt& stmt) override {
        // Native slots and the AST module environment are not linked.
        // Reject before emitting C++, rather than calling a nonexistent
        // host API or silently changing the meaning of an import.
        throw std::runtime_error("Module imports require the interpreter: "+stmt.module_path+
            ". Use 'raven build' or 'ravenc --native' for a standalone module bundle.");
    }

private:
    std::string emit_binding(const std::string& name,const std::string& init){
        const auto target=top_level_&&global_names_.count(name)?global_ident(name,known_functions_):var_ident(name);
        if(top_level_&&global_names_.count(name)){
            if(SHARED_BUILTIN_SET.count(name))shared_references_.insert(name);
            indent();out_<<target<<" = "<<init<<";\n";
            indent();out_<<defined_ident(name)<<" = true;\n";return target;
        }
        if(declared_.count(name)){
            indent();out_<<target<<".assign("<<init<<");\n";return target+".get()";
        }
        // C++ introduces a variable before evaluating its initializer. A
        // separate temporary preserves Raven's outer binding on shadowing.
        const auto tmp="_rvn_binding_"+std::to_string(tmp_counter_++);
        indent();out_<<"Value "<<tmp<<" = "<<init<<";\n";
        indent();out_<<"rvn_rt::NativeLocal "<<target<<"(std::move("<<tmp<<"));\n";
        declared_.insert(name);expr_emitter_.add_local(name);return target+".get()";
    }
    void indent() {
        for (int i = 0; i < indent_level_; ++i) {
            out_ << "    ";
        }
    }

    std::ostringstream& out_;
    const std::unordered_set<std::string>& known_functions_;
    std::unordered_set<std::string>& shared_references_;
    const std::unordered_set<std::string>& global_names_;
    NativeExprEmitter expr_emitter_;
    int indent_level_;
    std::unordered_set<std::string> declared_;
    bool top_level_;
    bool using_scope_;
    bool* using_return_;
    static inline int tmp_counter_ = 0;
};

std::string NativeExprEmitter::visit(const LambdaExpr& expr) {
    return emit_closure("",expr.params,expr.body,expr.param_defaults,expr.is_variadic);
}
std::string NativeExprEmitter::emit_closure(const std::string& name,const std::vector<Token>& params,
                                           const std::vector<std::shared_ptr<Stmt>>& body,
                                           const std::vector<std::shared_ptr<Expr>>& defaults,bool variadic) {
        std::ostringstream ss;
        const auto [minimum,maximum]=native_arity(params,defaults,variadic);
        ss << "rvn_rt::make_callable_with_captures(" << escape_cpp_string(name) << ", " << minimum << ", " << maximum << ", [=](const std::vector<Value>& rvn_args) mutable -> Value {\n";
        std::unordered_set<std::string> used;
        auto blocked=captures_.blocked;
        blocked.insert(captures_.pending.begin(),captures_.pending.end());
        NativeExprEmitter inner_emitter(known_functions_,shared_references_,global_names_,locals_,
                                        CaptureContext{&used,locals_,{},std::move(blocked)});
        inner_emitter.prepare_scope(body);
        inner_emitter.prepare_params(params);
        for(std::size_t i=0;i<params.size();++i){
            const auto& name=params[i].lexeme;
            if(variadic&&i+1==params.size()){
                ss<<"    auto _rvn_rest = std::make_shared<std::vector<Value>>();\n";
                ss<<"    for(std::size_t _i="<<i<<";_i<rvn_args.size();++_i)_rvn_rest->push_back(rvn_args[_i]);\n";
                ss<<"    rvn_rt::NativeLocal "<<var_ident(name)<<"{Value(_rvn_rest)};\n";
            }else{
                std::string def="Value()";if(i<defaults.size()&&defaults[i])def=inner_emitter.emit(*defaults[i]);
                ss<<"    Value _rvn_param_"<<i<<" = rvn_args.size() > "<<i<<" ? rvn_args["<<i<<"] : "<<def<<";\n";
                ss<<"    rvn_rt::NativeLocal "<<var_ident(name)<<"(std::move(_rvn_param_"<<i<<"));\n";
            }
            inner_emitter.add_local(name);
        }
        std::unordered_set<std::string> declared;
        for(const auto& param:params)declared.insert(param.lexeme);
        bool using_return=false;std::ostringstream body_code;
        NativeStmtEmitter emitter(body_code,known_functions_,shared_references_,global_names_,1,inner_emitter.locals(),declared,false,inner_emitter.capture_context(),false,&using_return);
        for(const auto& statement:body)if(statement)emitter.emit(*statement);
        if(using_return)ss<<"    try {\n";
        ss<<body_code.str();
        if(using_return)ss<<"    } catch(const rvn_rt::NativeUsingReturn& signal){return signal.value();}\n";
        ss << "    return Value();\n";
        ss << "}, std::vector<std::shared_ptr<rvn_rt::NativeCell>>{";
        std::vector<std::string> ordered(used.begin(),used.end());std::sort(ordered.begin(),ordered.end());
        for(std::size_t i=0;i<ordered.size();++i){
            if(i)ss<<", ";
            record_capture(ordered[i]);ss<<var_ident(ordered[i])<<".capture_cell()";
        }
        ss<<"})";
        return ss.str();
    }


} // namespace

std::string NativeCompiler::compile_to_c(const std::vector<std::shared_ptr<Stmt>>& statements,
                                        const std::string& module_name) {
    (void)module_name;
    std::ostringstream header,out;
    std::unordered_set<std::string> shared_references;

    header << "// Generated by Raven AOT Native Compiler\n";
    header << "#include \"raven/native/native_runtime.hpp\"\n\n";
    header << "using namespace raven;\n";
    header << "namespace rvn_rt = raven::native::rt;\n\n";

    // Global slots are declared before any function implementation, but become
    // defined in source order. Distinct declarations keep distinct callable
    // bodies even if a later declaration reuses the same global name.
    std::unordered_set<std::string> known_functions,global_names;
    std::vector<const FunctionStmt*> functions;
    std::vector<const StructStmt*> structs;
    std::unordered_map<const FunctionStmt*,std::string> function_symbols;
    std::unordered_map<const StructStmt*,std::string> struct_symbols;
    std::vector<const Stmt*> top_level_stmts;
    std::size_t ordinal=0;
    for(const auto& stmt:statements){
        if(!stmt)continue;
        top_level_stmts.push_back(stmt.get());
        if(auto* fn=dynamic_cast<const FunctionStmt*>(stmt.get())){
            if(fn->is_async)throw std::runtime_error("Async functions require the interpreter.");
            known_functions.insert(fn->name.lexeme);global_names.insert(fn->name.lexeme);functions.push_back(fn);
            function_symbols.emplace(fn,fn_ident(fn->name.lexeme)+"_"+std::to_string(ordinal++));
        }else if(auto* st=dynamic_cast<const StructStmt*>(stmt.get())){
            known_functions.insert(st->name.lexeme);global_names.insert(st->name.lexeme);structs.push_back(st);
            struct_symbols.emplace(st,fn_ident(st->name.lexeme)+"_"+std::to_string(ordinal++));
        }else if(auto* var=dynamic_cast<const VarDeclStmt*>(stmt.get()))global_names.insert(var->name.lexeme);
        else if(auto* destruct=dynamic_cast<const DestructureStmt*>(stmt.get()))for(const auto& name:destruct->names)global_names.insert(name.lexeme);
    }
    std::vector<std::string> ordered_names(global_names.begin(),global_names.end());std::sort(ordered_names.begin(),ordered_names.end());
    for(const auto& name:ordered_names){
        header<<"Value "<<global_ident(name,known_functions)<<";\n";
        header<<"bool "<<defined_ident(name)<<" = false;\n";
        if(known_functions.count(name))header<<"rvn_rt::NativeStaticCall "<<guard_ident(name)<<";\n";
        if(SHARED_BUILTIN_SET.count(name))shared_references.insert(name);
    }
    out<<"// --- Forward Declarations ---\n";
    for(const auto* fn:functions)out<<"Value "<<function_symbols.at(fn)<<"(std::span<const Value> rvn_args);\n";
    for(const auto* st:structs)out<<"Value "<<struct_symbols.at(st)<<"(std::span<const Value> rvn_args);\n";
    out<<"\n";

    // 3. Define Struct Constructors
    for (const auto* st : structs) {
        out << "Value " << struct_symbols.at(st) << "(std::span<const Value> rvn_args) {\n";
        out << "    auto m = std::make_shared<std::unordered_map<std::string, Value>>();\n";
        out << "    (*m)[\"__type__\"] = Value(" << escape_cpp_string(st->name.lexeme) << ");\n";
        for (size_t i = 0; i < st->fields.size(); ++i) {
            out << "    (*m)[" << escape_cpp_string(st->fields[i].lexeme)
                << "] = rvn_args.size() > " << i << " ? rvn_args[" << i << "] : Value();\n";
        }
        out << "    return Value(m);\n";
        out << "}\n";

    }

    // 4. Define Function Implementations
    for (const auto* fn : functions) {
        NativeExprEmitter expr_emitter(known_functions,shared_references,global_names);
        expr_emitter.prepare_scope(fn->body);
        expr_emitter.prepare_params(fn->params);
        std::unordered_set<std::string> params;
        out << "Value " << function_symbols.at(fn) << "(std::span<const Value> rvn_args) {\n";
        for (size_t i = 0; i < fn->params.size(); ++i) {
            std::string def_val = "Value()";
            if (i < fn->param_defaults.size() && fn->param_defaults[i]) {
                def_val = expr_emitter.emit(*fn->param_defaults[i]);
            }
            if (fn->is_variadic && i + 1 == fn->params.size()) {
                out << "    auto rvn_rest_vec = std::make_shared<std::vector<Value>>();\n";
                out << "    for (size_t _idx = " << i << "; _idx < rvn_args.size(); ++_idx) {\n";
                out << "        rvn_rest_vec->push_back(rvn_args[_idx]);\n";
                out << "    }\n";
                out << "    rvn_rt::NativeLocal " << var_ident(fn->params[i].lexeme) << "{Value(rvn_rest_vec)};\n";
            } else {
                out << "    Value _rvn_param_" << i << " = rvn_args.size() > " << i << " ? rvn_args[" << i << "] : " << def_val << ";\n";
                out << "    rvn_rt::NativeLocal " << var_ident(fn->params[i].lexeme) << "(std::move(_rvn_param_" << i << "));\n";
            }
            params.insert(fn->params[i].lexeme);expr_emitter.add_local(fn->params[i].lexeme);
        }

        bool using_return=false;std::ostringstream body_code;
        NativeStmtEmitter stmt_emitter(body_code,known_functions,shared_references,global_names,1,params,params,false,expr_emitter.capture_context(),false,&using_return);
        for(const auto& body_stmt:fn->body)stmt_emitter.emit(*body_stmt);
        if(using_return)out<<"    try {\n";
        out<<body_code.str();
        if(using_return)out<<"    } catch(const rvn_rt::NativeUsingReturn& signal){return signal.value();}\n";
        out << "    return Value();\n";
        out << "}\n";

    }

    // 5. Generate main()
    out << "int main(int argc, char* argv[]) {\n";
    out << "    rvn_rt::init(argc, argv);\n\n";

    // Keep static slots rooted for their entire active program lifetime.
    // ScopedRoot is unconditional even when a slot is currently nil.
    for(const auto& name:ordered_names)
        out<<"    gc::ScopedRoot _rvn_global_root_"<<name<<"("<<global_ident(name,known_functions)<<");\n";

    std::ostringstream main_body;
    {
        NativeStmtEmitter main_emitter(main_body,known_functions,shared_references,global_names,2,{},{},true);
        for(const auto* stmt:top_level_stmts){
            if(auto* fn=dynamic_cast<const FunctionStmt*>(stmt)){
                const auto [minimum,maximum]=native_arity(fn->params,fn->param_defaults,fn->is_variadic);
                main_body<<"        "<<val_ident(fn->name.lexeme)<<" = rvn_rt::make_callable_range("<<escape_cpp_string(fn->name.lexeme)<<", "<<minimum<<", "<<maximum<<", [](const std::vector<Value>& args){return "<<function_symbols.at(fn)<<"(args);});\n";
                main_body<<"        "<<guard_ident(fn->name.lexeme)<<".bind("<<val_ident(fn->name.lexeme)<<", &"<<function_symbols.at(fn)<<", "<<minimum<<", "<<maximum<<");\n";
                main_body<<"        "<<defined_ident(fn->name.lexeme)<<" = true;\n";
            }else if(auto* st=dynamic_cast<const StructStmt*>(stmt)){
                main_body<<"        "<<val_ident(st->name.lexeme)<<" = rvn_rt::make_callable("<<escape_cpp_string(st->name.lexeme)<<", "<<st->fields.size()<<", [](const std::vector<Value>& args){return "<<struct_symbols.at(st)<<"(args);});\n";
                main_body<<"        "<<guard_ident(st->name.lexeme)<<".bind("<<val_ident(st->name.lexeme)<<", &"<<struct_symbols.at(st)<<", "<<st->fields.size()<<", "<<st->fields.size()<<");\n";
                main_body<<"        "<<defined_ident(st->name.lexeme)<<" = true;\n";
            }else main_emitter.emit(*stmt);
        }
    }
    out<<"    try {\n";
    for(const auto& name:SHARED_BUILTINS){
        if(!shared_references.count(name))continue;
        if(!global_names.count(name)){
            header<<"Value "<<var_ident(name)<<";\n";
            out<<"        gc::ScopedRoot _rvn_shared_root_"<<name<<"("<<var_ident(name)<<");\n";
        }
        out<<"        "<<global_ident(name,known_functions)<<" = rvn_rt::bind_shared_builtin("<<escape_cpp_string(name)<<");\n";
        if(global_names.count(name))out<<"        "<<defined_ident(name)<<" = true;\n";
    }
    out << main_body.str();
    out << "    } catch (const std::exception& e) {\n";
    out << "        std::cerr << \"Runtime error: \" << rvn_rt::native_exception_value(e).to_string() << \"\\n\";\n";
    out << "        return 70;\n";
    out << "    }\n\n";
    out << "    return 0;\n";
    out << "}\n";

    return header.str()+out.str();
}

std::string NativeCompiler::find_host_compiler() {
    // CXX names a single compiler executable, not a shell command.
    if (const char* env_cxx = std::getenv("CXX"); env_cxx && *env_cxx) return env_cxx;
#ifdef RAVEN_NATIVE_CXX_PATH
    if (fs::exists(RAVEN_NATIVE_CXX_PATH)) return RAVEN_NATIVE_CXX_PATH;
#endif
#ifdef _MSC_VER
    return "cl.exe";
#else
    return "c++";
#endif
}

std::string NativeCompiler::find_raven_lib() {
#ifdef _MSC_VER
    const fs::path library_name = "raven_core.lib";
#else
    const fs::path library_name = "libraven_core.a";
#endif
    if (const char* env_lib = std::getenv("RAVEN_LIB_DIR")) {
        fs::path p = fs::path(env_lib) / library_name;
        if (fs::is_regular_file(p)) return p.string();
    }

    std::vector<fs::path> candidates;
    // Prefer the library adjacent to the running tool: a checkout elsewhere
    // must not select a different runtime ABI.
    std::string exe_dir = platform::fs_executable_dir();
    if (!exe_dir.empty()) {
        const auto root = fs::path(exe_dir);
        candidates.push_back(root / library_name);
        candidates.push_back(root / ".." / "lib" / library_name);
    }
    const auto cwd = fs::current_path();
    candidates.push_back(cwd / "build" / library_name);
    candidates.push_back(cwd / "build" / "Release" / library_name);
    candidates.push_back(cwd / "build" / "Debug" / library_name);
    candidates.push_back(cwd / "lib" / library_name);
#ifndef _WIN32
    candidates.push_back(fs::path("/usr/local/lib") / library_name);
#endif
    for (const auto& p : candidates) {
        if (fs::is_regular_file(p)) return p.string();
    }
    return "";
}

std::string NativeCompiler::find_raven_include_dir() {
    if (const char* env_inc = std::getenv("RAVEN_INCLUDE_DIR")) {
        if (fs::is_regular_file(fs::path(env_inc) / "raven" / "value.hpp")) return env_inc;
    }

    std::vector<fs::path> candidates;
    const std::string exe_dir = platform::fs_executable_dir();
    if (!exe_dir.empty()) {
        const auto root = fs::path(exe_dir);
        candidates.push_back(root / "include");
        candidates.push_back(root / ".." / "include");
        candidates.push_back(root / ".." / ".." / "include");
    }
    candidates.push_back(fs::current_path() / "include");
    candidates.push_back(fs::current_path() / ".." / "include");
#ifndef _WIN32
    candidates.push_back(fs::path("/usr/local/include"));
#endif
    for (const auto& p : candidates) {
        if (fs::is_regular_file(p / "raven" / "value.hpp")) return p.string();
    }
    return "";
}

namespace {
// The interpreter executes module declarations in the global environment
// and visits each canonical identity once. Mirror that ordering for
// top-level, declaration-only modules; reject initialization that would
// require the interpreter's dynamic module environment or side effects.
std::vector<std::shared_ptr<Stmt>> flatten_native_imports(const modules::SourceBundle& bundle){
    using Statements=std::vector<std::shared_ptr<Stmt>>;
    struct Frame {std::uint32_t id;Statements statements;std::size_t next=0;};
    const auto parse=[&](std::uint32_t id){
        Lexer lexer(bundle.modules.at(id).source);
        Parser parser(lexer.tokenize(),id);auto body=parser.parse();
        if(parser.has_error())throw std::runtime_error("Invalid source in native module: "+parser.errors().front());
        return body;
    };
    const auto pure_declaration=[](const Stmt& stmt){
        if(dynamic_cast<const FunctionStmt*>(&stmt)||dynamic_cast<const StructStmt*>(&stmt))return true;
        const auto* var=dynamic_cast<const VarDeclStmt*>(&stmt);
        if(!var)return false;
        if(!var->initializer)return true;
        // Pure constant expressions may allocate, but cannot call code,
        // move values, or read ambient bindings. Bound both the total
        // syntax size and recursive native emission depth.
        constexpr std::size_t max_literal_nodes=65536,max_literal_depth=128;
        struct Pending {const Expr* expr;std::size_t depth;};
        std::vector<Pending> pending{{var->initializer.get(),1}};
        std::size_t count=0;
        while(!pending.empty()){
            const auto [expr,depth]=pending.back();pending.pop_back();
            if(!expr||depth>max_literal_depth||++count>max_literal_nodes||pending.size()>max_literal_nodes-count)return false;
            if(dynamic_cast<const LiteralExpr*>(expr))continue;
            const auto add=[&](const Expr* child){pending.push_back({child,depth+1});};
            const auto room=[&](std::size_t n){return n<=max_literal_nodes-count-pending.size();};
            if(const auto* group=dynamic_cast<const GroupingExpr*>(expr)){
                if(!room(1))return false;
                add(group->expression.get());continue;
            }
            if(const auto* unary=dynamic_cast<const UnaryExpr*>(expr)){
                if((unary->op.type!=TokenType::Minus&&unary->op.type!=TokenType::Bang)||!room(1))return false;
                add(unary->right.get());continue;
            }
            if(const auto* binary=dynamic_cast<const BinaryExpr*>(expr)){
                switch(binary->op.type){
                    case TokenType::Plus:case TokenType::Minus:case TokenType::Star:
                    case TokenType::Slash:case TokenType::Percent:case TokenType::EqualEqual:
                    case TokenType::BangEqual:case TokenType::Less:case TokenType::LessEqual:
                    case TokenType::Greater:case TokenType::GreaterEqual:case TokenType::QuestionQuestion:break;
                    default:return false;
                }
                if(!room(2))return false;
                add(binary->left.get());add(binary->right.get());continue;
            }
            if(const auto* logical=dynamic_cast<const LogicalExpr*>(expr)){
                if((logical->op.type!=TokenType::AmpAmp&&logical->op.type!=TokenType::PipePipe)||!room(2))return false;
                add(logical->left.get());add(logical->right.get());continue;
            }
            if(const auto* array=dynamic_cast<const ArrayExpr*>(expr)){
                if(!room(array->elements.size()))return false;
                for(const auto& item:array->elements)add(item.get());
                continue;
            }
            if(const auto* map=dynamic_cast<const MapExpr*>(expr)){
                if(map->entries.size()>(max_literal_nodes-count-pending.size())/2)return false;
                for(const auto& [key,value]:map->entries){
                    const auto* label=dynamic_cast<const LiteralExpr*>(key.get());
                    if(!label||!label->value.is_string())return false;
                    add(key.get());add(value.get());
                }
                continue;
            }
            return false;
        }
        return true;
    };
    Statements flattened;
    std::vector<bool> seen(bundle.modules.size(),false);
    std::vector<Frame> stack;
    seen[0]=true;stack.push_back({0,parse(0),0});
    while(!stack.empty()){
        auto& frame=stack.back();
        if(frame.next==frame.statements.size()){stack.pop_back();continue;}
        auto stmt=std::move(frame.statements[frame.next++]);
        if(!stmt)continue;
        if(const auto* imp=dynamic_cast<const ImportStmt*>(stmt.get())){
            const auto& refs=bundle.modules[frame.id].imports;const auto it=refs.find(imp->module_path);
            if(it==refs.end()||it->second>=bundle.modules.size())
                throw std::runtime_error("Unresolved native module: "+imp->module_path);
            const auto id=it->second;
            if(!seen[id]){seen[id]=true;stack.push_back({id,parse(id),0});}
            continue;
        }
        if(frame.id!=0&&!pure_declaration(*stmt))
            throw std::runtime_error("Native module initialization must contain only functions, structs, bounded constant globals and top-level imports. Use 'raven build' for interpreted module bundles.");
        flattened.push_back(std::move(stmt));
    }
    return flattened;
}
}
bool NativeCompiler::compile_to_file(const std::string& input_path,
                                    const std::string& output_path,
                                    const NativeCompilerOptions& options) {
    std::ifstream file(input_path);
    if (!file.is_open()) {
        std::cerr << "Error: Could not open source file '" << input_path << "'\n";
        return false;
    }

    std::ostringstream ss;
    ss << file.rdbuf();

    Lexer lexer(ss.str());
    auto tokens = lexer.tokenize();

    Parser parser(tokens);
    auto statements = parser.parse();

    if (parser.has_error()) {
        for (const auto& err : parser.errors()) {
            std::cerr << err << "\n";
        }
        return false;
    }

    try{
        const bool has_import=std::any_of(tokens.begin(),tokens.end(),[](const Token& t){return t.type==TokenType::Import;});
        if(has_import)statements=flatten_native_imports(modules::collect_source_bundle(fs::path(input_path),ss.str()));
    }catch(const std::exception& error){
        std::cerr<<"Native compilation: "<<error.what()<<"\n";return false;
    }
    if (options.optimize) {
        statements = Optimizer::optimize(statements);
    }

    std::string cpp_code;
    try{cpp_code=compile_to_c(statements,fs::path(input_path).stem().string());}
    catch(const std::runtime_error& error){
        std::cerr<<"Native compilation: "<<error.what()<<"\n";return false;
    }

    if (options.emit_c) {
        std::string c_out = options.c_output_path.empty() ? output_path : options.c_output_path;
        if (c_out.empty()) {
            std::cout << cpp_code;
            return true;
        }
        if(platform::same_existing_file(input_path,c_out)){
            std::cerr<<"Error: C++ output would overwrite the source file.\n";return false;
        }
        platform::ArtifactTransaction artifact(c_out);
        if(!artifact){std::cerr<<"Error: Cannot stage C++ output.\n";return false;}
        std::ofstream out(artifact.file(),std::ios::binary);
        if(!out)return false;
        out<<cpp_code;out.close();
        if(!out||!artifact.commit()){std::cerr<<"Error: Could not publish C++ output.\n";return false;}
        return true;
    }

    std::string host_comp = !options.host_compiler.empty() ? options.host_compiler : find_host_compiler();
    std::string raven_lib = find_raven_lib();
    std::string raven_inc = find_raven_include_dir();

    if (raven_lib.empty()) {
        std::cerr << "Error: Native compilation requires the matching Raven core library. Run CMake build first or set RAVEN_LIB_DIR.\n";
        return false;
    }

    if (raven_inc.empty()) {
        std::cerr << "Error: Raven headers not found. Set RAVEN_INCLUDE_DIR.\n";
        return false;
    }

#ifdef RAVEN_LLVM_JIT
    // CMake's static raven_core link interface is not inherited by the
    // separate host compiler process. Resolve the same LLVM shared library.
    // Relocated source-built toolchains may explicitly override its path.
    std::string llvm_library;
    if(const char* override_lib=std::getenv("RAVEN_LLVM_LIB");override_lib&&*override_lib)
        llvm_library=override_lib;
#ifdef RAVEN_NATIVE_LLVM_LIBRARY
    if(llvm_library.empty())llvm_library=RAVEN_NATIVE_LLVM_LIBRARY;
#endif
    std::error_code llvm_error;
    if(!llvm_library.empty()){
        const auto canonical=fs::canonical(llvm_library,llvm_error);
        if(!llvm_error&&fs::is_regular_file(canonical,llvm_error)&&!llvm_error)
            llvm_library=canonical.string();
        else llvm_library.clear();
    }
    if(llvm_library.empty()){
        std::cerr<<"Error: Native compilation with LLVM-enabled Raven requires the matching LLVM library. Set RAVEN_LLVM_LIB.\n";
        return false;
    }
    if(platform::same_existing_file(llvm_library,output_path)){
        std::cerr<<"Error: Native output would overwrite the LLVM runtime library.\n";return false;
    }
#endif

    if(platform::same_existing_file(input_path,output_path)||
       platform::same_existing_file(raven_lib,output_path)||
       platform::same_existing_file(platform::fs_executable_path(),output_path)){
        std::cerr<<"Error: Native output would overwrite an input or runtime file.\n";return false;
    }
    platform::ArtifactTransaction artifact(output_path);
    if(!artifact){std::cerr<<"Error: Cannot stage native output.\n";return false;}
    const auto staged_output=artifact.file().string();

    // Write generated C++ code to temporary file
    platform::TemporaryDirectory temp_dir;
    if (temp_dir.path().empty()) {
        std::cerr << "Error: Failed to create temporary directory for C++ generation.\n";
        return false;
    }
    const fs::path tmp_cpp = temp_dir.path() / "source.cpp";
    {
        std::ofstream out(tmp_cpp);
        if (!out.is_open()) {
            std::cerr << "Error: Failed to create temporary file for C++ generation.\n";
            return false;
        }
        out << cpp_code;out.close();
        if(!out){std::cerr<<"Error: Could not write temporary C++ source.\n";return false;}
    }

    // Pass a vector of arguments directly to the host compiler. This works
    // with spaces and shell metacharacters in project paths without invoking
    // cmd.exe or a POSIX shell.
    std::string crypto_library;
    [[maybe_unused]] bool configured_crypto = false;
    if (const char* env_lib = std::getenv("RAVEN_CRYPTO_LIB"); env_lib && *env_lib) {
        crypto_library = env_lib;
    }
#ifdef RAVEN_NATIVE_CRYPTO_LIBRARY
    if (crypto_library.empty() && fs::is_regular_file(RAVEN_NATIVE_CRYPTO_LIBRARY)) {
        crypto_library = RAVEN_NATIVE_CRYPTO_LIBRARY;
        configured_crypto = true;
    }
#endif
#ifdef RAVEN_NATIVE_CRYPTO_LIBRARY
    configured_crypto = configured_crypto || crypto_library == RAVEN_NATIVE_CRYPTO_LIBRARY;
#endif
    std::vector<std::string> args;
#ifdef _MSC_VER
    args = {"/nologo", "/std:c++20", "/EHsc", "/permissive-",
            "/DNOMINMAX", "/DWIN32_LEAN_AND_MEAN", "/D_CRT_SECURE_NO_WARNINGS",
            "/DUNICODE", "/D_UNICODE"};
#ifdef RAVEN_NATIVE_DEBUG_BUILD
    args.emplace_back("/MDd");
#else
    args.emplace_back("/MD");
#endif
    args.emplace_back(options.optimize ? "/O2" : "/Od");
#ifdef RAVEN_COMPACT_VALUES
    args.emplace_back("/DRAVEN_COMPACT_VALUES");
#endif
    args.emplace_back("/I" + raven_inc);
    for (const auto& inc : options.extra_include_dirs) args.emplace_back("/I" + inc);
    for (const auto& flag : options.extra_cxx_flags) args.push_back(flag);
    args.push_back(tmp_cpp.string());
    args.emplace_back("/Fo" + (temp_dir.path() / "source.obj").string());
    args.emplace_back("/Fe" + staged_output);
    args.emplace_back("/link");
    args.push_back(raven_lib);
#ifdef RAVEN_LLVM_JIT
    args.push_back(llvm_library);
#endif
    args.push_back(crypto_library.empty() ? "libcrypto.lib" : crypto_library);
    args.emplace_back("ws2_32.lib");
    for (const auto& lib : options.extra_lib_dirs) args.emplace_back("/LIBPATH:" + lib);
#else
    args = {"-std=c++20", options.optimize ? "-O3" : "-O0"};
    if (!options.optimize) args.emplace_back("-g");
#ifdef RAVEN_COMPACT_VALUES
    args.emplace_back("-DRAVEN_COMPACT_VALUES");
#endif
    args.push_back(tmp_cpp.string());
    args.emplace_back("-I" + raven_inc);
    for (const auto& inc : options.extra_include_dirs) args.emplace_back("-I" + inc);
    args.push_back(raven_lib);
#ifdef RAVEN_LLVM_JIT
    args.push_back(llvm_library);
#if !defined(_WIN32) && !defined(_WIN64)
    // Linker arguments remain separate, including paths with commas/spaces.
    // The resulting program can find the non-system LLVM shared library.
    args.emplace_back("-Xlinker");args.emplace_back("-rpath");
    args.emplace_back("-Xlinker");args.push_back(fs::path(llvm_library).parent_path().string());
#endif
#endif
    for (const auto& lib : options.extra_lib_dirs) args.emplace_back("-L" + lib);
    for (const auto& flag : options.extra_cxx_flags) args.push_back(flag);
    args.push_back(crypto_library.empty() ? "-lcrypto" : crypto_library);
    if (configured_crypto) {
        for (const auto arg : raven_native_crypto_dependency_args) {
            if (!arg.empty()) args.emplace_back(arg);
        }
    }
    // The core dynamically loads SDL and other optional components even
    // when OpenSSL itself is dynamically linked. Keep the configured
    // platform loader library independent of crypto overrides.
    for (const auto arg : raven_native_system_dependency_args) {
        if (!arg.empty()) args.emplace_back(arg);
    }
    args.emplace_back("-pthread");
    args.emplace_back("-o");
    args.push_back(staged_output);
#endif

    if (options.verbose) {
        std::cout << "Executing compiler: " << host_comp;
        for (const auto& arg : args) std::cout << " " << std::quoted(arg);
        std::cout << "\n";
    }

    const int ret = platform::run_process(host_comp, args);

    if (ret != 0) {
        std::cerr << "Error: Host C++ compilation failed with code " << ret << "\n";
        return false;
    }

#if !defined(_WIN32) && !defined(_WIN64)
    if(chmod(staged_output.c_str(),0755)!=0){
        std::cerr<<"Error: Could not mark native artifact executable.\n";return false;
    }
#endif
    if(!artifact.commit()){std::cerr<<"Error: Host compiler did not produce a publishable artifact.\n";return false;}
    return true;
}

} // namespace raven::native
