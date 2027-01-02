#include <gtest/gtest.h>
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/lsp.hpp"
#include "raven/runtime/json_codec.hpp"
#include <sstream>
#include <unordered_map>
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


TEST(LanguageServerTest, DocumentCompletionTracksTopLevelDeclarationsAndEdits){
    std::string large="let separate=2;let "+std::string(257,'X')+"=1;";
    for(int i=0;i<600;++i)large+="let v"+std::to_string(i)+"=0;";
    const std::vector<std::string> requests={
        R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///a.rvn","version":2,"text":"let outer=1\nlet [left,right]=[1,2];\nasync fn work(){let hidden=1;fn inner(){}}\nclass Widget {}\nstruct Pair {x,y}\nlet map=3;\nfor let iterator in [1] {let loopLocal=1;}\n// fn phantom() {}\nlet text=\"\ud83d\ude00 fn notReal() {}\";"}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///b.rvn","version":1,"text":")"+large+R"("}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/completion","id":"a","params":{"textDocument":{"uri":"file:///a.rvn"},"position":{"line":8,"character":30}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/completion","id":"mid-surrogate","params":{"textDocument":{"uri":"file:///a.rvn"},"position":{"line":8,"character":11}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/completion","id":"string","params":{"textDocument":{"uri":"file:///a.rvn"},"position":{"line":8,"character":12}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/completion","id":"comment","params":{"textDocument":{"uri":"file:///a.rvn"},"position":{"line":7,"character":18}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/completion","id":"b","params":{"textDocument":{"uri":"file:///b.rvn"},"position":{"line":0,"character":1}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/didChange","params":{"textDocument":{"uri":"file:///a.rvn","version":3},"contentChanges":[{"text":"let fresh=1;\nfor let notGlobal in [1] {let hiddenAgain=1;}\nasync fn incomplete(){let stillHidden=1;\nle"}]}})",
        R"({"jsonrpc":"2.0","method":"textDocument/completion","id":"edit","params":{"textDocument":{"uri":"file:///a.rvn"},"position":{"line":3,"character":2}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/didChange","params":{"textDocument":{"uri":"file:///a.rvn","version":2},"contentChanges":[{"text":"let stale=1;"}]}})",
        R"({"jsonrpc":"2.0","method":"textDocument/completion","id":"stale","params":{"textDocument":{"uri":"file:///a.rvn"},"position":{"line":0,"character":1}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/didClose","params":{"textDocument":{"uri":"file:///a.rvn"}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/completion","id":"closed","params":{"textDocument":{"uri":"file:///a.rvn"},"position":{"line":0,"character":0}}})",
        R"({"jsonrpc":"2.0","method":"exit"})"};
    std::stringstream input,output;for(const auto& r:requests)input<<"Content-Length: "<<r.size()<<"\r\n\r\n"<<r;
    LanguageServer::run(input,output);
    std::unordered_map<std::string,Value> replies;
    std::string header,blank;
    while(std::getline(output,header)){
        ASSERT_TRUE(header.starts_with("Content-Length: "));
        const auto n=std::stoul(header.substr(16));std::getline(output,blank);ASSERT_EQ(blank,"\r");
        std::string body(n,'\0');output.read(body.data(),static_cast<std::streamsize>(n));
        ASSERT_EQ(static_cast<std::size_t>(output.gcount()),n);
        const auto reply=json::decode(body);const auto& fields=*reply.as_map();
        if(auto it=fields.find("id");it!=fields.end()&&it->second.is_string())
            replies.emplace(it->second.as_string(),fields.at("result"));
    }
    const auto candidates=[&](const char* id){
        std::unordered_map<std::string,int> labels;
        for(const auto& item:*replies.at(id).as_array()){
            const auto& fields=*item.as_map();
            EXPECT_TRUE(labels.emplace(fields.at("label").as_string(),static_cast<int>(fields.at("kind").as_number())).second);
        }
        return labels;
    };
    ASSERT_EQ(replies.size(),8u);
    auto a=candidates("a");
    EXPECT_EQ(a.at("outer"),6);EXPECT_EQ(a.at("left"),6);EXPECT_EQ(a.at("right"),6);
    EXPECT_EQ(a.at("work"),3);EXPECT_EQ(a.at("Widget"),7);EXPECT_EQ(a.at("Pair"),7);
    EXPECT_EQ(a.at("map"),6);EXPECT_TRUE(a.count("arr_extend"));
    for(auto name:{"hidden","inner","iterator","loopLocal","phantom","notReal","separate"})EXPECT_FALSE(a.count(name))<<name;
    auto mid=candidates("mid-surrogate");EXPECT_TRUE(mid.count("arr_extend"));EXPECT_FALSE(mid.count("outer"));
    EXPECT_TRUE(candidates("string").empty());EXPECT_TRUE(candidates("comment").empty());
    auto b=candidates("b");EXPECT_TRUE(b.count("separate"));EXPECT_FALSE(b.count("outer"));
    EXPECT_TRUE(b.count("v510"));EXPECT_FALSE(b.count("v511"));EXPECT_FALSE(b.count(std::string(257,'X')));
    auto edit=candidates("edit");EXPECT_EQ(edit.at("fresh"),6);EXPECT_EQ(edit.at("incomplete"),3);
    EXPECT_FALSE(edit.count("stillHidden"));EXPECT_FALSE(edit.count("notGlobal"));EXPECT_FALSE(edit.count("hiddenAgain"));EXPECT_FALSE(edit.count("outer"));
    auto stale=candidates("stale");EXPECT_EQ(stale,edit);EXPECT_FALSE(stale.count("stale"));
    auto closed=candidates("closed");EXPECT_TRUE(closed.count("arr_extend"));EXPECT_FALSE(closed.count("fresh"));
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

TEST(LanguageServerTest, FormattingOptionsKeepUtf16WholeDocumentRange){
    const std::vector<std::string> requests={
        R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///format.rvn","text":"fn f(){\r\nlet a=1;\r\n}\r\nlet tail=\"\ud83d\ude00\";"}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/formatting","id":"spaces","params":{"textDocument":{"uri":"file:///format.rvn"},"options":{"tabSize":2,"insertSpaces":true}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/formatting","id":"tabs","params":{"textDocument":{"uri":"file:///format.rvn"},"options":{"tabSize":8,"insertSpaces":false}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/formatting","id":"default","params":{"textDocument":{"uri":"file:///format.rvn"}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/formatting","id":"zero","params":{"textDocument":{"uri":"file:///format.rvn"},"options":{"tabSize":0}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/formatting","id":"large","params":{"textDocument":{"uri":"file:///format.rvn"},"options":{"tabSize":33}}})",
        R"({"jsonrpc":"2.0","method":"textDocument/formatting","id":"type","params":{"textDocument":{"uri":"file:///format.rvn"},"options":{"insertSpaces":1}}})",
        R"({"jsonrpc":"2.0","method":"exit"})"};
    std::stringstream input,output;for(const auto& r:requests)input<<"Content-Length: "<<r.size()<<"\r\n\r\n"<<r;
    LanguageServer::run(input,output);
    auto get=[](const Value& v,const char* k){return v.as_map()->at(k);};
    std::string header,blank;std::size_t edits=0,errors=0;
    while(std::getline(output,header)){
        ASSERT_TRUE(header.starts_with("Content-Length: "));
        const auto n=std::stoul(header.substr(16));std::getline(output,blank);ASSERT_EQ(blank,"\r");
        std::string body(n,'\0');output.read(body.data(),static_cast<std::streamsize>(n));ASSERT_EQ(static_cast<std::size_t>(output.gcount()),n);
        const auto msg=json::decode(body);if(!msg.as_map()->count("id"))continue;
        const auto id=get(msg,"id").as_string();
        if(id=="spaces"||id=="tabs"||id=="default"){
            const auto result=get(msg,"result").as_array();ASSERT_EQ(result->size(),1u);
            const auto edit=result->at(0);const auto end=get(get(edit,"range"),"end");
            EXPECT_EQ(get(end,"line").as_number(),3);EXPECT_EQ(get(end,"character").as_number(),14);
            const std::string indent=id=="spaces"?"  ":id=="tabs"?"\t":"    ";
            EXPECT_EQ(get(edit,"newText").as_string(),"fn f(){\r\n"+indent+"let a=1;\r\n}\r\nlet tail=\"\xf0\x9f\x98\x80\";");++edits;
        }else{
            EXPECT_EQ(get(get(msg,"error"),"code").as_number(),-32602);++errors;
        }
    }
    EXPECT_EQ(edits,3u);EXPECT_EQ(errors,3u);
}
