#include <gtest/gtest.h>
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/lsp.hpp"
#include "raven/runtime/json_codec.hpp"
#include <sstream>
#include "raven/linter.hpp"
#include "raven/linter.hpp"
#include "raven/formatter.hpp"
#include "raven/doc_generator.hpp"

using namespace raven;

class AstStringifier : public ExprVisitor<std::string> {
public:
    std::string print(const Expr& expr) {
        return expr.accept(*this);
    }

    std::string visit(const BinaryExpr& expr) override {
        return "(" + expr.op.lexeme + " " + expr.left->accept(*this) + " " + expr.right->accept(*this) + ")";
    }

    std::string visit(const GroupingExpr& expr) override {
        return "(group " + expr.expression->accept(*this) + ")";
    }

    std::string visit(const LiteralExpr& expr) override {
        return expr.value.to_string();
    }

    std::string visit(const UnaryExpr& expr) override {
        return "(" + expr.op.lexeme + " " + expr.right->accept(*this) + ")";
    }

    std::string visit(const VariableExpr& expr) override {
        return expr.name.lexeme;
    }

    std::string visit(const AssignExpr& expr) override {
        return "(= " + expr.name.lexeme + " " + expr.value->accept(*this) + ")";
    }

    std::string visit(const LogicalExpr& expr) override {
        return "(" + expr.op.lexeme + " " + expr.left->accept(*this) + " " + expr.right->accept(*this) + ")";
    }

    std::string visit(const CallExpr& expr) override {
        std::string res = "(call " + expr.callee->accept(*this);
        for (const auto& arg : expr.arguments) {
            res += " " + arg->accept(*this);
        }
        res += ")";
        return res;
    }

    std::string visit(const ArrayExpr& expr) override {
        std::string res = "[";
        for (size_t i = 0; i < expr.elements.size(); ++i) {
            res += expr.elements[i]->accept(*this);
            if (i + 1 < expr.elements.size()) res += ", ";
        }
        res += "]";
        return res;
    }

    std::string visit(const MapExpr& expr) override {
        std::string res = "{";
        for (size_t i = 0; i < expr.entries.size(); ++i) {
            res += expr.entries[i].first->accept(*this);
            if (expr.entries[i].second) {
                res += ": " + expr.entries[i].second->accept(*this);
            }
            if (i + 1 < expr.entries.size()) res += ", ";
        }
        res += "}";
        return res;
    }

    std::string visit(const IndexExpr& expr) override {
        return "(index " + expr.object->accept(*this) + " " + expr.index->accept(*this) + ")";
    }

    std::string visit(const IndexAssignExpr& expr) override {
        return "(= (index " + expr.object->accept(*this) + " " + expr.index->accept(*this) + ") " + expr.value->accept(*this) + ")";
    }

    std::string visit(const PropertyExpr& expr) override {
        return "(prop " + expr.object->accept(*this) + " " + expr.name.lexeme + ")";
    }

    std::string visit(const PropertyAssignExpr& expr) override {
        return "(= (prop " + expr.object->accept(*this) + " " + expr.name.lexeme + ") " + expr.value->accept(*this) + ")";
    }

    std::string visit(const LambdaExpr& /*expr*/) override {
        return "(lambda)";
    }

    std::string visit(const PipelineExpr& expr) override {
        return "(pipeline " + expr.left->accept(*this) + " " + expr.right->accept(*this) + ")";
    }

    std::string visit(const MatchExpr& expr) override {
        std::string res = "(match " + expr.value->accept(*this);
        for (const auto& arm : expr.arms) {
            res += " (arm ";
            if (arm.is_wildcard) res += "_";
            else res += arm.pattern->accept(*this);
            res += " => " + arm.body->accept(*this) + ")";
        }
        res += ")";
        return res;
    }
};

TEST(ParserTest, OperatorPrecedence) {
    Lexer lexer("2 + 3 * 4");
    Parser parser(lexer.tokenize());
    auto expr = parser.parse_expression();

    ASSERT_NE(expr, nullptr);
    AstStringifier printer;
    EXPECT_EQ(printer.print(*expr), "(+ 2 (* 3 4))");
}

TEST(ParserTest, GroupingPrecedence) {
    Lexer lexer("(2 + 3) * 4");
    Parser parser(lexer.tokenize());
    auto expr = parser.parse_expression();

    ASSERT_NE(expr, nullptr);
    AstStringifier printer;
    EXPECT_EQ(printer.print(*expr), "(* (group (+ 2 3)) 4)");
}

TEST(ParserTest, ComparisonAndEquality) {
    Lexer lexer("a >= 18 == true");
    Parser parser(lexer.tokenize());
    auto expr = parser.parse_expression();

    ASSERT_NE(expr, nullptr);
    AstStringifier printer;
    EXPECT_EQ(printer.print(*expr), "(== (>= a 18) true)");
}

TEST(ParserTest, LetStatement) {
    Lexer lexer("let age = 20;");
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    ASSERT_EQ(stmts.size(), 1);
    auto var_decl = dynamic_cast<VarDeclStmt*>(stmts[0].get());
    ASSERT_NE(var_decl, nullptr);
    EXPECT_EQ(var_decl->name.lexeme, "age");
    ASSERT_NE(var_decl->initializer, nullptr);

    AstStringifier printer;
    EXPECT_EQ(printer.print(*var_decl->initializer), "20");
}

TEST(ParserTest, IfElseStatement) {
    Lexer lexer("if (x > 0) { print(x); } else { print(0); }");
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    ASSERT_EQ(stmts.size(), 1);
    auto if_stmt = dynamic_cast<IfStmt*>(stmts[0].get());
    ASSERT_NE(if_stmt, nullptr);

    AstStringifier printer;
    EXPECT_EQ(printer.print(*if_stmt->condition), "(> x 0)");
    EXPECT_NE(if_stmt->then_branch, nullptr);
    EXPECT_NE(if_stmt->else_branch, nullptr);
}

TEST(ParserTest, WhileStatement) {
    Lexer lexer("while (i < 10) { i = i + 1; }");
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    ASSERT_EQ(stmts.size(), 1);
    auto while_stmt = dynamic_cast<WhileStmt*>(stmts[0].get());
    ASSERT_NE(while_stmt, nullptr);

    AstStringifier printer;
    EXPECT_EQ(printer.print(*while_stmt->condition), "(< i 10)");
}

TEST(ParserTest, FunctionDeclaration) {
    Lexer lexer("fn add(a, b) { return a + b; }");
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    ASSERT_EQ(stmts.size(), 1);
    auto fn_stmt = dynamic_cast<FunctionStmt*>(stmts[0].get());
    ASSERT_NE(fn_stmt, nullptr);
    EXPECT_EQ(fn_stmt->name.lexeme, "add");
    ASSERT_EQ(fn_stmt->params.size(), 2);
    EXPECT_EQ(fn_stmt->params[0].lexeme, "a");
    EXPECT_EQ(fn_stmt->params[1].lexeme, "b");
    EXPECT_EQ(fn_stmt->body.size(), 1);
}

TEST(ParserTest, ArrayAndMapLiterals) {
    Lexer lexer("[1, 2, 3]");
    Parser parser(lexer.tokenize());
    auto expr = parser.parse_expression();

    ASSERT_NE(expr, nullptr);
    AstStringifier printer;
    EXPECT_EQ(printer.print(*expr), "[1, 2, 3]");
}

TEST(ParserTest, MatchExpression) {
    Lexer lexer("match (status) { 200 => \"OK\", 404 => \"Not Found\", _ => \"Unknown\" }");
    Parser parser(lexer.tokenize());
    auto expr = parser.parse_expression();

    ASSERT_NE(expr, nullptr);
    AstStringifier printer;
    EXPECT_EQ(printer.print(*expr), "(match status (arm 200 => OK) (arm 404 => Not Found) (arm _ => Unknown))");
}

TEST(ParserTest, ImportStatement) {
    Lexer lexer("import \"stdlib/math\";");
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    ASSERT_EQ(stmts.size(), 1);
    auto import_stmt = dynamic_cast<ImportStmt*>(stmts[0].get());
    ASSERT_NE(import_stmt, nullptr);
    EXPECT_EQ(import_stmt->module_path, "stdlib/math");
}

TEST(ParserTest, LinterDetectsUnusedVariables) {
    Lexer lexer("let unused_val = 100; let used_val = 50; print(used_val);");
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    Linter linter;
    auto issues = linter.analyze(stmts);
    ASSERT_EQ(issues.size(), 1);
    EXPECT_EQ(issues[0].severity, LintSeverity::Warning);
    EXPECT_NE(issues[0].message.find("unused_val"), std::string::npos);
}

TEST(ParserTest, LinterDetectsTypeMismatchInAnnotations) {
    Lexer lexer("let count: Number = \"invalid_string\"; print(count);");
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    Linter linter;
    auto issues = linter.analyze(stmts);
    ASSERT_EQ(issues.size(), 1);
    EXPECT_EQ(issues[0].severity, LintSeverity::Error);
    EXPECT_NE(issues[0].message.find("Type mismatch"), std::string::npos);
    EXPECT_NE(issues[0].message.find("count"), std::string::npos);
}

TEST(ParserTest, FormatterIndentation) {
    std::string unformatted =
        "fn calculate(a, b) {\n"
        "let res = a + b;\n"
        "return res;\n"
        "}\n";

    std::string formatted = Formatter::format(unformatted);
    EXPECT_EQ(formatted,
        "fn calculate(a, b) {\n"
        "    let res = a + b;\n"
        "    return res;\n"
        "}\n");
}

TEST(ParserTest, DocGeneratorExtraction) {
    std::string source =
        "// Adds two numbers together\n"
        "fn add(x, y) {\n"
        "    return x + y;\n"
        "}\n";

    auto items = DocGenerator::extract(source);
    ASSERT_EQ(items.size(), 1);
    EXPECT_EQ(items[0].name, "add");
    EXPECT_EQ(items[0].params.size(), 2);
    EXPECT_EQ(items[0].comment, "Adds two numbers together");

    std::string md = DocGenerator::to_markdown("math", items);
    EXPECT_NE(md.find("Module `math`"), std::string::npos);
    EXPECT_NE(md.find("fn add(x, y)"), std::string::npos);
}

TEST(ParserTest, DecimalLiteralOverflowProducesDiagnostic) {
    for(const auto* source:{"println(1e999);","println(1e+);","println(1__2);","println(1e_2);"}){
        Lexer lexer(source);Parser parser(lexer.tokenize());
        EXPECT_NO_THROW(parser.parse());EXPECT_TRUE(parser.has_error())<<source;
    }
}

TEST(LinterTest, LiteralDeclarationDiagnosticsMatchRuntimeRules){
    Lexer l("let a:Number=nil;let b:Int=\"allowed\";let c:Number=\"bad\";let d:Function=3;println(a,b,c,d);");Parser p(l.tokenize());auto statements=p.parse();ASSERT_FALSE(p.has_error());Linter lint;auto issues=lint.analyze(statements);
    ASSERT_EQ(issues.size(),2u);for(const auto& i:issues)EXPECT_EQ(i.severity,LintSeverity::Error);EXPECT_NE(issues[0].message.find("'c'"),std::string::npos);EXPECT_NE(issues[1].message.find("'d'"),std::string::npos);
    Lexer l2("let unused=1;");Parser p2(l2.tokenize());auto i=lint.analyze(p2.parse());ASSERT_EQ(i.size(),1u);EXPECT_EQ(i[0].severity,LintSeverity::Warning);
}

TEST(LanguageServerTest, FramedJsonRpcPreservesStringIdsAndFullDocumentChanges){
    const std::vector<std::string> requests={
        R"({"jsonrpc":"2.0","method":"initialize","id":"init-a","params":{}})",
        R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///a\"b.rvn","text":"fn f(){\r\nlet a=\"\ud83d\ude00\";println(a);\r\n}"}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/formatting","id":"fmt","params":{"textDocument":{"uri":"file:///a\"b.rvn"}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/documentSymbol","id":"symbols","params":{"textDocument":{"uri":"file:///a\"b.rvn"}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/didChange","params":{"textDocument":{"uri":"file:///a\"b.rvn"},"contentChanges":[{"text":""}]}})",
        R"({"jsonrpc":"2.0","method":"textDocument/formatting","id":"empty","params":{"textDocument":{"uri":"file:///a\"b.rvn"}}})",
        R"({"jsonrpc":"2.0","method":"shutdown","id":5})",R"({"jsonrpc":"2.0","method":"exit"})"};
    std::stringstream input,output;for(const auto& r:requests)input<<"Content-Length: "<<r.size()<<"\r\n\r\n"<<r;
    LanguageServer::run(input,output);std::vector<Value> replies;std::string header,blank;while(std::getline(output,header)){ASSERT_TRUE(header.starts_with("Content-Length: "));const auto n=std::stoul(header.substr(16));std::getline(output,blank);ASSERT_EQ(blank,"\r");std::string body(n,'\0');output.read(body.data(),static_cast<std::streamsize>(n));ASSERT_EQ(static_cast<std::size_t>(output.gcount()),n);replies.push_back(json::decode(body));}
    ASSERT_EQ(replies.size(),7u);const auto get=[](const Value& v,const char* k){return v.as_map()->at(k);};
    EXPECT_EQ(get(replies[0],"id").as_string(),"init-a");EXPECT_EQ(get(get(replies[1],"params"),"uri").as_string(),"file:///a\"b.rvn");
    const auto edit=get(replies[2],"result").as_array()->at(0);const auto end=get(get(edit,"range"),"end");EXPECT_EQ(get(end,"line").as_number(),2);EXPECT_EQ(get(end,"character").as_number(),1);EXPECT_NE(get(edit,"newText").as_string().find("\r\n    let a="),std::string::npos);
    EXPECT_EQ(get(get(replies[3],"result").as_array()->at(0),"name").as_string(),"f");EXPECT_TRUE(get(get(replies[4],"params"),"diagnostics").as_array()->empty());EXPECT_TRUE(get(replies[5],"result").as_array()->empty());EXPECT_TRUE(get(replies[6],"result").is_nil());
    std::istringstream invalid("Content-Length: 123\r\n\r\n{}");std::ostringstream blank_output;LanguageServer::run(invalid,blank_output);EXPECT_TRUE(blank_output.str().empty());
}

TEST(ParserTest, DocGeneratorUsesParsedTopLevelDeclarationsAndRawSignatures) {
    const std::string source=R"RVN(
// A greeting function.
fn greet(name: String = "a,b)", options = [1, 2],
    callback = fn(x,y) { return x+y; }): String {
    fn inner() { return 0; }
    return name;
}
/*
fn phantom() {}
*/
let text = "line
fn not_real() {}
";
// A background task.
async fn work(...args) { return args; }
struct Pair { left, right }
class Example {}
)RVN";
    const auto items=DocGenerator::extract(source);
    ASSERT_EQ(items.size(),4u);
    EXPECT_EQ(items[0].name,"greet");ASSERT_EQ(items[0].params.size(),3u);
    EXPECT_EQ(items[0].params[0],"name: String = \"a,b)\"");
    EXPECT_EQ(items[0].params[1],"options = [1, 2]");
    EXPECT_EQ(items[0].params[2],"callback = fn(x,y) { return x+y; }");
    EXPECT_EQ(items[0].return_type,"String");EXPECT_EQ(items[0].comment,"A greeting function.");
    EXPECT_EQ(items[1].name,"work");EXPECT_TRUE(items[1].is_async);
    EXPECT_EQ(items[1].params[0],"...args");EXPECT_EQ(items[1].comment,"A background task.");
    EXPECT_EQ(items[2].kind,"struct");EXPECT_EQ(items[3].kind,"class");
    const auto md=DocGenerator::to_markdown("example",items);
    EXPECT_NE(md.find("async fn work(...args)"),std::string::npos);
    EXPECT_NE(md.find("name=\"fn-greet\""),std::string::npos);
    EXPECT_EQ(md.find("phantom"),std::string::npos);
    EXPECT_THROW(DocGenerator::extract("fn incomplete("),std::runtime_error);
}
