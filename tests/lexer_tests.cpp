#include <gtest/gtest.h>
#include "raven/lexer.hpp"
#include "raven/formatter.hpp"

using namespace raven;

TEST(LexerTest, EmptySource) {
    Lexer lexer("");
    auto tokens = lexer.tokenize();

    ASSERT_EQ(tokens.size(), 1);
    EXPECT_EQ(tokens[0].type, TokenType::EndOfFile);
    EXPECT_EQ(tokens[0].lexeme, "");
    EXPECT_EQ(tokens[0].line, 1);
    EXPECT_EQ(tokens[0].column, 1);
}

TEST(LexerTest, WhitespaceOnly) {
    Lexer lexer("   \t  \n   ");
    auto tokens = lexer.tokenize();

    ASSERT_EQ(tokens.size(), 1);
    EXPECT_EQ(tokens[0].type, TokenType::EndOfFile);
    EXPECT_EQ(tokens[0].line, 2);
    EXPECT_EQ(tokens[0].column, 4);
}

TEST(LexerTest, Keywords) {
    Lexer lexer("let if else while print fn return true false");
    auto tokens = lexer.tokenize();

    ASSERT_EQ(tokens.size(), 10);
    EXPECT_EQ(tokens[0].type, TokenType::Let);
    EXPECT_EQ(tokens[1].type, TokenType::If);
    EXPECT_EQ(tokens[2].type, TokenType::Else);
    EXPECT_EQ(tokens[3].type, TokenType::While);
    EXPECT_EQ(tokens[4].type, TokenType::Print);
    EXPECT_EQ(tokens[5].type, TokenType::Fn);
    EXPECT_EQ(tokens[6].type, TokenType::Return);
    EXPECT_EQ(tokens[7].type, TokenType::True);
    EXPECT_EQ(tokens[8].type, TokenType::False);
    EXPECT_EQ(tokens[9].type, TokenType::EndOfFile);
}

TEST(LexerTest, Identifiers) {
    Lexer lexer("age foo_bar x123 letter let_var");
    auto tokens = lexer.tokenize();

    ASSERT_EQ(tokens.size(), 6);
    EXPECT_EQ(tokens[0], (Token{TokenType::Identifier, "age", 1, 1}));
    EXPECT_EQ(tokens[1], (Token{TokenType::Identifier, "foo_bar", 1, 5}));
    EXPECT_EQ(tokens[2], (Token{TokenType::Identifier, "x123", 1, 13}));
    EXPECT_EQ(tokens[3], (Token{TokenType::Identifier, "letter", 1, 18}));
    EXPECT_EQ(tokens[4], (Token{TokenType::Identifier, "let_var", 1, 25}));
    EXPECT_EQ(tokens[5].type, TokenType::EndOfFile);
}

TEST(LexerTest, Numbers) {
    Lexer lexer("0 20 12345 3.14");
    auto tokens = lexer.tokenize();

    ASSERT_EQ(tokens.size(), 5);
    EXPECT_EQ(tokens[0], (Token{TokenType::Number, "0", 1, 1}));
    EXPECT_EQ(tokens[1], (Token{TokenType::Number, "20", 1, 3}));
    EXPECT_EQ(tokens[2], (Token{TokenType::Number, "12345", 1, 6}));
    EXPECT_EQ(tokens[3], (Token{TokenType::Number, "3.14", 1, 12}));
    EXPECT_EQ(tokens[4].type, TokenType::EndOfFile);
}

TEST(LexerTest, StringsWithEscapes) {
    Lexer lexer("\"Hello, World!\" \"Ran\\nCohen\"");
    auto tokens = lexer.tokenize();

    ASSERT_EQ(tokens.size(), 3);
    EXPECT_EQ(tokens[0], (Token{TokenType::String, "Hello, World!", 1, 1}));
    EXPECT_EQ(tokens[1], (Token{TokenType::String, "Ran\nCohen", 1, 17}));
    EXPECT_EQ(tokens[2].type, TokenType::EndOfFile);
}

TEST(LexerTest, SingleAndTwoCharOperators) {
    Lexer lexer("= == ! != < <= > >= + - * / % && ||");
    auto tokens = lexer.tokenize();

    std::vector<TokenType> expected = {
        TokenType::Equal,
        TokenType::EqualEqual,
        TokenType::Bang,
        TokenType::BangEqual,
        TokenType::Less,
        TokenType::LessEqual,
        TokenType::Greater,
        TokenType::GreaterEqual,
        TokenType::Plus,
        TokenType::Minus,
        TokenType::Star,
        TokenType::Slash,
        TokenType::Percent,
        TokenType::AmpAmp,
        TokenType::PipePipe,
        TokenType::EndOfFile
    };

    ASSERT_EQ(tokens.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        EXPECT_EQ(tokens[i].type, expected[i]);
    }
}

TEST(LexerTest, CommentsSkipped) {
    std::string source =
        "// this is a comment\n"
        "let x = 10; /* multi\n"
        "line */ let y = 20;";

    Lexer lexer(source);
    auto tokens = lexer.tokenize();

    EXPECT_EQ(tokens[0], (Token{TokenType::Let, "let", 2, 1}));
    EXPECT_EQ(tokens[1], (Token{TokenType::Identifier, "x", 2, 5}));
    EXPECT_EQ(tokens[2], (Token{TokenType::Equal, "=", 2, 7}));
    EXPECT_EQ(tokens[3], (Token{TokenType::Number, "10", 2, 9}));
    EXPECT_EQ(tokens[4], (Token{TokenType::Semicolon, ";", 2, 11}));

    EXPECT_EQ(tokens[5], (Token{TokenType::Let, "let", 3, 9}));
    EXPECT_EQ(tokens[6], (Token{TokenType::Identifier, "y", 3, 13}));
    EXPECT_EQ(tokens[7], (Token{TokenType::Equal, "=", 3, 15}));
    EXPECT_EQ(tokens[8], (Token{TokenType::Number, "20", 3, 17}));
    EXPECT_EQ(tokens[9], (Token{TokenType::Semicolon, ";", 3, 19}));
}

TEST(LexerTest, FullLetStatement) {
    Lexer lexer("let age = 20;");
    auto tokens = lexer.tokenize();

    ASSERT_EQ(tokens.size(), 6);
    EXPECT_EQ(tokens[0], (Token{TokenType::Let, "let", 1, 1}));
    EXPECT_EQ(tokens[1], (Token{TokenType::Identifier, "age", 1, 5}));
    EXPECT_EQ(tokens[2], (Token{TokenType::Equal, "=", 1, 9}));
    EXPECT_EQ(tokens[3], (Token{TokenType::Number, "20", 1, 11}));
    EXPECT_EQ(tokens[4], (Token{TokenType::Semicolon, ";", 1, 13}));
    EXPECT_EQ(tokens[5].type, TokenType::EndOfFile);
}

TEST(LexerTest, ThisKeyword) {
    Lexer lexer("this data");
    auto tokens = lexer.tokenize();

    ASSERT_EQ(tokens.size(), 3);
    EXPECT_EQ(tokens[0].type, TokenType::This);
    EXPECT_EQ(tokens[0].lexeme, "this");
    EXPECT_EQ(tokens[1].type, TokenType::Identifier);
    EXPECT_EQ(tokens[2].type, TokenType::EndOfFile);
}

TEST(LexerTest, InvalidCharacters) {
    Lexer lexer("@ # $");
    auto tokens = lexer.tokenize();

    ASSERT_EQ(tokens.size(), 4);
    EXPECT_EQ(tokens[0], (Token{TokenType::Invalid, "@", 1, 1}));
    EXPECT_EQ(tokens[1], (Token{TokenType::Invalid, "#", 1, 3}));
    EXPECT_EQ(tokens[2], (Token{TokenType::Invalid, "$", 1, 5}));
    EXPECT_EQ(tokens[3].type, TokenType::EndOfFile);
}

TEST(LexerTest, ScientificAndSeparatedDecimalLiterals) {
    Lexer lexer("1e3 1.25E-2 1_000.25 1e+2 6.02e2_3");
    const auto tokens=lexer.tokenize();
    ASSERT_EQ(tokens.size(),6u);
    for(std::size_t i=0;i<5;++i)EXPECT_EQ(tokens[i].type,TokenType::Number);
    EXPECT_EQ(tokens[0].lexeme,"1e3");EXPECT_EQ(tokens[1].lexeme,"1.25E-2");
    EXPECT_EQ(tokens[2].lexeme,"1_000.25");EXPECT_EQ(tokens[3].lexeme,"1e+2");
    EXPECT_EQ(tokens[4].lexeme,"6.02e2_3");
    for(const auto* source:{"1e","1e+","1__2","1_","1e_2","1.2_","1e2_"}){
        Lexer bad(source);const auto invalid=bad.tokenize();
        ASSERT_FALSE(invalid.empty());EXPECT_EQ(invalid[0].type,TokenType::Invalid)<<source;
    }
}

TEST(FormatterTest, PreservesRawLiteralAndCommentBytesAndBalancesActualDelimiters){
    const std::string source="fn f(){\r\nlet a=\"\"\"  line  \r\n    inner { }  \r\n\r\n    \"\"\";\r\n// brace }\r\n/* {\r\n  comment }\r\n*/\r\nlet b= [\r\n1,\r\n2\r\n];\r\nprintln(f\"prefix {len(b)} \\{  \r\n    continuation }\");\r\n}\r\n";
    const auto formatted=Formatter::format(source);EXPECT_NE(source,formatted);EXPECT_EQ(formatted,Formatter::format(formatted));
    EXPECT_NE(formatted.find("    let a=\"\"\"  line  \r\n    inner { }  \r\n\r\n    \"\"\";"),std::string::npos);
    EXPECT_NE(formatted.find("    // brace }\r\n    /* {\r\n  comment }\r\n*/\r\n    let b= [\r\n        1,\r\n        2\r\n    ];"),std::string::npos);
    Lexer a(source),b(formatted);auto x=a.tokenize(),y=b.tokenize();ASSERT_EQ(x.size(),y.size());for(std::size_t i=0;i<x.size();++i){EXPECT_EQ(x[i].type,y[i].type);EXPECT_EQ(x[i].lexeme,y[i].lexeme);}
    EXPECT_EQ(Formatter::format("let a=\"unfinished\n    contents"),"let a=\"unfinished\n    contents");
    EXPECT_EQ(Formatter::format("fn f(){\n  println(1);\n}"),"fn f(){\n    println(1);\n}");
}
TEST(FormatterTest, LexerProtectedByteSpansCoverCommentsAndInterpolatedStrings){
    const std::string source="// {\nlet a=\"\"\"hello\nworld\"\"\"; /* } */ let b=f\"{1+2}\";";
    Lexer l(source);std::vector<Lexer::ProtectedSpan> spans;auto a=l.tokenize(spans);Lexer plain(source);EXPECT_EQ(a,plain.tokenize());
    ASSERT_EQ(spans.size(),4u);EXPECT_EQ(source.substr(spans[0].begin,spans[0].end-spans[0].begin),"// {");EXPECT_EQ(source.substr(spans[1].begin,spans[1].end-spans[1].begin),"\"\"\"hello\nworld\"\"\"");EXPECT_EQ(source.substr(spans[2].begin,spans[2].end-spans[2].begin),"/* } */");EXPECT_EQ(source.substr(spans[3].begin,spans[3].end-spans[3].begin),"f\"{1+2}\"");
}

TEST(FormatterTest, IndentationOptionsKeepRawBytesAndCliDefault){
    const std::string source="fn f(){\r\nlet a=\"\"\"  line \r\n  raw } \r\n\"\"\";\r\n/* comment \r\n  raw {\r\n*/\r\nlet b=[\r\n1\r\n];\r\n}\r\n";
    const std::string two="fn f(){\r\n  let a=\"\"\"  line \r\n  raw } \r\n\"\"\";\r\n  /* comment \r\n  raw {\r\n*/\r\n  let b=[\r\n    1\r\n  ];\r\n}\r\n";
    const std::string tabs="fn f(){\r\n\tlet a=\"\"\"  line \r\n  raw } \r\n\"\"\";\r\n\t/* comment \r\n  raw {\r\n*/\r\n\tlet b=[\r\n\t\t1\r\n\t];\r\n}\r\n";
    const auto a=Formatter::format(source,{2,true,0});
    const auto b=Formatter::format(source,{8,false,0});
    EXPECT_EQ(a,two);EXPECT_EQ(b,tabs);
    EXPECT_EQ(Formatter::format(a,{2,true,0}),a);EXPECT_EQ(Formatter::format(b,{8,false,0}),b);
    EXPECT_EQ(Formatter::format(source),Formatter::format(source,{4,true,0}));
    EXPECT_EQ(Formatter::format(source,{0,true,0}),Formatter::format(source));
    EXPECT_EQ(Formatter::format(source,{32,true,source.size()}),source);
    auto tokens=Lexer(source).tokenize();
    for(const auto& formatted:{a,b}){
        auto other=Lexer(formatted).tokenize();ASSERT_EQ(tokens.size(),other.size());
        for(std::size_t i=0;i<tokens.size();++i){EXPECT_EQ(tokens[i].type,other[i].type);EXPECT_EQ(tokens[i].lexeme,other[i].lexeme);}
    }
}
