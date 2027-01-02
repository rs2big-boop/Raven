#include "raven/lsp.hpp"
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/linter.hpp"
#include "raven/formatter.hpp"
#include "raven/environment.hpp"
#include "raven/runtime/json_codec.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cctype>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
namespace raven {
static std::string get_hover_documentation(const std::string& symbol) {
    static const std::unordered_map<std::string, std::string> docs = {
        {"class", "### `class` Keyword\\nDefines an object-oriented class with fields, overloaded constructors, and methods.\\n\\n```raven\\nclass Node {\\n    data\\n    next\\n    Node(data) { this.data = data; }\\n}\\n```"},
        {"this", "### `this` Keyword\\nImplicit reference to the active object instance within a class or method.\\n\\n```raven\\nthis.data = value;\\n```"},
        {"let", "### `let` Keyword\\nDeclares a mutable or immutable variable scoped to the current block.\\n\\n```raven\\nlet x = 42;\\n```"},
        {"fn", "### `fn` Keyword\\nDeclares a named function or lambda closure.\\n\\n```raven\\nfn add(a, b) { return a + b; }\\n```"},
        {"struct", "### `struct` Keyword\\nDeclares a lightweight structured data record.\\n\\n```raven\\nstruct Point { x, y };\\n```"},
        {"match", "### `match` Expression\\nEvaluates pattern matching branches against a target value.\\n\\n```raven\\nlet res = match (status) { 200 => \"OK\", _ => \"Error\" };\\n```"},
        {"is", "### `is` Operator\\nRuntime type inspection operator (`expr is Type`).\\n\\n```raven\\nif (val is Number) { ... }\\n```"},
        {"loop", "### `loop` Statement\\nInfinite execution loop, equivalent to `while (true)`.\\n\\n```raven\\nloop { if (done) break; }\\n```"},
        {"spawn", "### `spawn(callable)` Builtin\\nSpawns a native OS thread executing concurrently.\\n\\n```raven\\nspawn(fn() { ... });\\n```"},
        {"map", "### `map(array, transform_fn)` Builtin\\nMaps each element of an array to a new transformed array.\\n\\n```raven\\nlet sq = map([1, 2, 3], x => x * x);\\n```"},
        {"filter", "### `filter(array, predicate_fn)` Builtin\\nFilters elements satisfying the predicate function.\\n\\n```raven\\nlet evens = filter(arr, x => x % 2 == 0);\\n```"},
        {"reduce", "### `reduce(array, fn, initial)` Builtin\\nFolds an array from left to right using accumulator.\\n\\n```raven\\nlet sum = reduce([1, 2, 3], (acc, x) => acc + x, 0);\\n```"},
        {"print", "### `print(value)` Builtin\\nPrints string representation of value to standard output without trailing newline.\\n\\n```raven\\nprint(\"Loading... \");\\n```"},
        {"println", "### `println(value)` Builtin\\nPrints string representation of value to standard output followed by a newline.\\n\\n```raven\\nprintln(\"Hello, Raven!\");\\n```"},
        {"len", "### `len(container)` Builtin\\nReturns number of elements in array, characters in string, or keys in map.\\n\\n```raven\\nlet n = len([1, 2, 3]); // 3\\n```"},
        {"to_json", "### `to_json(value)` Builtin\\nEncodes native Raven value into JSON string.\\n\\n```raven\\nlet s = to_json({\"name\": \"Raven\"});\\n```"},
        {"parse_json", "### `parse_json(string)` Builtin\\nParses JSON string into Raven maps, arrays, numbers, and strings.\\n\\n```raven\\nlet obj = parse_json(\"{\\\"a\\\": 1}\");\\n```"},
        {"read_file", "### `read_file(path)` Builtin\\nReads entire file at path into a string.\\n\\n```raven\\nlet content = read_file(\"data.txt\");\\n```"},
        {"write_file", "### `write_file(path, content)` Builtin\\nWrites content string to file at path.\\n\\n```raven\\nwrite_file(\"data.txt\", \"hello\");\\n```"}
    };
    auto it = docs.find(symbol);
    if (it != docs.end()) return it->second;
    return "";
}

namespace {
using Dict=std::unordered_map<std::string,Value>;using List=std::vector<Value>;
Value obj(std::initializer_list<std::pair<const std::string,Value>> fields){return Value(std::make_shared<Dict>(fields));}
Value arr(){return Value(std::make_shared<List>());}
const Value& field(const Value& v,const char* key){static const Value nil;if(!v.is_map())return nil;const auto& m=*v.as_map();auto i=m.find(key);return i==m.end()?nil:i->second;}
bool has(const Value& v,const char* key){return v.is_map()&&v.as_map()->count(key);}
std::string text_field(const Value& v,const char* key){auto& x=field(v,key);return x.is_string()?x.as_string():std::string{};}
std::optional<std::size_t> number_field(const Value& v,const char* key){const auto& x=field(v,key);if(!x.is_number()||!std::isfinite(x.as_number())||x.as_number()<0||x.as_number()>16777216||std::trunc(x.as_number())!=x.as_number())return std::nullopt;return static_cast<std::size_t>(x.as_number());}
std::size_t utf8_size(std::string_view s,std::size_t at){
    if(at>=s.size())return 0;const auto f=static_cast<unsigned char>(s[at]);if(f<128)return 1;
    unsigned cp=0,min=0;std::size_t n=0;if(f>=0xc2&&f<=0xdf){n=2;cp=f&31;min=0x80;}else if(f>=0xe0&&f<=0xef){n=3;cp=f&15;min=0x800;}else if(f>=0xf0&&f<=0xf4){n=4;cp=f&7;min=0x10000;}else return 0;
    if(n>s.size()-at)return 0;for(std::size_t i=1;i<n;++i){auto b=static_cast<unsigned char>(s[at+i]);if((b&0xc0)!=0x80)return 0;cp=(cp<<6)|(b&63);}
    return cp>=min&&cp<=0x10ffff&&!(cp>=0xd800&&cp<=0xdfff)?n:0;
}
std::string safe_utf8(std::string_view s){std::string out;out.reserve(s.size());for(std::size_t i=0;i<s.size();){auto n=utf8_size(s,i);if(!n){out+="\xef\xbf\xbd";++i;}else{out.append(s.substr(i,n));i+=n;}}return out;}
std::size_t utf16_count(std::string_view s,std::size_t bytes){std::size_t units=0;for(std::size_t i=0;i<std::min(bytes,s.size());){auto n=utf8_size(s,i);if(!n)n=1;if(i+n>bytes)break;units+=n==4?2:1;i+=n;}return units;}
std::optional<std::size_t> byte_at(std::string_view s,std::size_t units){std::size_t i=0,current=0;for(;i<s.size()&&current<units;){auto n=utf8_size(s,i);if(!n)n=1;current+=n==4?2:1;i+=n;}if(current!=units)return std::nullopt;return i;}
std::string_view line_at(std::string_view doc,std::size_t line){std::size_t start=0;while(line--){auto end=doc.find('\n',start);if(end==std::string_view::npos)return {};start=end+1;}auto end=doc.find('\n',start);if(end==std::string_view::npos)end=doc.size();if(end>start&&doc[end-1]=='\r')--end;return doc.substr(start,end-start);}
Value position(std::size_t line,std::size_t col){return obj({{"line",Value(static_cast<double>(line))},{"character",Value(static_cast<double>(col))}});}
Value range(std::size_t line,std::size_t a,std::size_t end_line,std::size_t b){return obj({{"start",position(line,a)},{"end",position(end_line,b)}});}
struct LineIndex {
    std::string_view doc;std::vector<std::size_t> starts{0};
    explicit LineIndex(std::string_view text):doc(text){for(std::size_t i=0;i<doc.size();++i)if(doc[i]=='\n')starts.push_back(i+1);}
    std::string_view line(std::size_t n)const{
        if(n>=starts.size())return {};auto begin=starts[n],end=n+1<starts.size()?starts[n+1]-1:doc.size();
        if(end>begin&&doc[end-1]=='\r')--end;return doc.substr(begin,end-begin);
    }
};
Value token_range(const LineIndex& lines,int line,int byte_column,std::size_t length=1){
    std::size_t l=static_cast<std::size_t>(std::max(1,line)-1);l=std::min(l,lines.starts.size()-1);auto text=lines.line(l);auto byte=std::min(static_cast<std::size_t>(std::max(1,byte_column)-1),text.size());while(byte>0&&byte<text.size()&&(static_cast<unsigned char>(text[byte])&0xc0)==0x80)--byte;
    auto width=utf8_size(text,byte);auto end=std::min(text.size(),byte+std::max(width,length));while(end<text.size()&&(static_cast<unsigned char>(text[end])&0xc0)==0x80)++end;
    return range(l,utf16_count(text,byte),l,utf16_count(text,end));
}
std::pair<int,int> parse_location(std::string_view message){int line=1,col=1;if(message.starts_with("[line ")){auto pos=message.find(", col ");if(pos!=std::string_view::npos){std::from_chars(message.data()+6,message.data()+pos,line);auto end=message.find(']',pos+6);if(end!=std::string_view::npos)std::from_chars(message.data()+pos+6,message.data()+end,col);}}return {line,col};}
std::string word_at(std::string_view doc,std::size_t line,std::size_t col){auto s=line_at(doc,line);auto at=byte_at(s,col);if(!at||s.empty())return {};auto word=[](char c){return std::isalnum(static_cast<unsigned char>(c))||c=='_';};auto i=*at;if(i==s.size()||(i<s.size()&&!word(s[i]))){if(!i||!word(s[i-1]))return {};--i;}auto a=i,b=i+1;while(a&&word(s[a-1]))--a;while(b<s.size()&&word(s[b]))++b;return std::string(s.substr(a,b-a));}
std::optional<std::string> header_line(std::istream& in){
    std::string value;char ch;
    while(in.get(ch)){if(ch=='\n')return value;if(value.size()>=8192)return std::nullopt;value+=ch;}
    return std::nullopt;
}
std::optional<std::string> read_rpc(std::istream& in){std::optional<std::size_t> len;std::size_t lines=0;while(true){auto next=header_line(in);if(!next||++lines>32)return std::nullopt;auto header=std::move(*next);if(!header.empty()&&header.back()=='\r')header.pop_back();if(header.empty())break;auto colon=header.find(':');if(colon==std::string::npos)return std::nullopt;auto name=header.substr(0,colon);for(auto& c:name)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));if(name!="content-length")continue;if(len)return std::nullopt;auto val=std::string_view(header).substr(colon+1);while(!val.empty()&&(val.front()==' '||val.front()=='\t'))val.remove_prefix(1);while(!val.empty()&&(val.back()==' '||val.back()=='\t'))val.remove_suffix(1);std::size_t n;auto [end,ec]=std::from_chars(val.data(),val.data()+val.size(),n);if(ec!=std::errc()||end!=val.data()+val.size()||n>16*1024*1024)return std::nullopt;len=n;}
    if(!in||!len)return std::nullopt;std::string req(*len,'\0');in.read(req.data(),static_cast<std::streamsize>(*len));if(static_cast<std::size_t>(in.gcount())!=*len)return std::nullopt;return req;
}
void send(std::ostream& out,const Value& message){auto body=json::encode(message);out<<"Content-Length: "<<body.size()<<"\r\n\r\n";out.write(body.data(),static_cast<std::streamsize>(body.size()));out.flush();}
void respond(std::ostream& out,const Value& id,const Value& result){send(out,obj({{"jsonrpc",Value("2.0")},{"id",id},{"result",result}}));}
void rpc_error(std::ostream& out,const Value& id,int code,const char* message){send(out,obj({{"jsonrpc",Value("2.0")},{"id",id},{"error",obj({{"code",Value(code)},{"message",Value(message)}})}}));}
void diagnostics(std::ostream& out,const std::string& uri,const std::string& doc){auto issues=arr();const LineIndex lines(doc);Lexer lexer(doc);Parser parser(lexer.tokenize());auto statements=parser.parse();if(parser.has_error()){for(auto& err:parser.errors()){if(issues.as_array()->size()>=512)break;auto [line,col]=parse_location(err);issues.as_array()->push_back(obj({{"range",token_range(lines,line,col)},{"severity",Value(1)},{"source",Value("raven")},{"message",Value(safe_utf8(err))}}));}}else{Linter linter;for(auto& i:linter.analyze(statements)){if(issues.as_array()->size()>=512)break;int severity=i.severity==LintSeverity::Error?1:i.severity==LintSeverity::Warning?2:3;issues.as_array()->push_back(obj({{"range",token_range(lines,i.line,i.column)},{"severity",Value(severity)},{"source",Value("raven")},{"message",Value(safe_utf8(i.message))}}));}}
    send(out,obj({{"jsonrpc",Value("2.0")},{"method",Value("textDocument/publishDiagnostics")},{"params",obj({{"uri",Value(uri)},{"diagnostics",issues}})}}));}
const char* symbols[]={"class","this","print","println","len","abs","sort_arr","format","to_json","parse_json","map","filter","reduce","keys","values","is","unique","slice","regex_match","http_get","spawn","chan_create","chan_send","chan_recv","chan_close","let","fn","struct","match","return","if","else","while","for","import","loop","true","false","arr_reserve","arr_extend","arr_capacity","gfx_canvas","gfx_mesh3_draw_lit","gfx_mesh4_draw_lit"};
// Keep the completion index conservative: document-level declarations only.
// For valid syntax, use the AST so control statements cannot introduce
// spurious global candidates. While typing, fall back to a bounded,
// delimiter-aware declaration scan, without promoting nested locals.
struct DeclarationCompletion {std::string label;int kind;};
std::vector<DeclarationCompletion> document_declarations(const std::string& doc,std::vector<Lexer::ProtectedSpan>& protected_spans){
    std::vector<DeclarationCompletion> result;
    std::unordered_set<std::string> seen;
    const auto add=[&](const Token& name,int kind){
        if(result.size()<512&&name.lexeme.size()<=256&&seen.insert(name.lexeme).second)
            result.push_back({safe_utf8(name.lexeme),kind});
    };
    Lexer lexer(doc);const auto tokens=lexer.tokenize(protected_spans);
    Parser parser(tokens);auto statements=parser.parse();
    if(!parser.has_error()){
        for(const auto& stmt:statements){
            if(result.size()==512)break;
            if(const auto* f=dynamic_cast<const FunctionStmt*>(stmt.get()))add(f->name,3);
            else if(const auto* v=dynamic_cast<const VarDeclStmt*>(stmt.get()))add(v->name,6);
            else if(const auto* c=dynamic_cast<const ClassStmt*>(stmt.get()))add(c->name,7);
            else if(const auto* s=dynamic_cast<const StructStmt*>(stmt.get()))add(s->name,7);
            else if(const auto* d=dynamic_cast<const DestructureStmt*>(stmt.get()))
                for(const auto& name:d->names)add(name,6);
        }
        return result;
    }

    std::vector<TokenType> closes;
    bool control_pending=false;
    const auto boundary=[&](std::size_t i){
        // Raven permits implicit semicolons at a line break.
        if(i==0)return true;
        const auto previous=tokens[i-1].type;
        return previous==TokenType::Semicolon||previous==TokenType::RightBrace||
               tokens[i-1].line<tokens[i].line;
    };
    for(std::size_t i=0;i<tokens.size();++i){
        const auto type=tokens[i].type;
        if(closes.empty()){
            if(type==TokenType::If||type==TokenType::Else||type==TokenType::While||
               type==TokenType::For||type==TokenType::Loop||type==TokenType::Try||
               type==TokenType::Catch||type==TokenType::Using)
                control_pending=true;
            if(type==TokenType::Semicolon)control_pending=false;
            const bool start=boundary(i)||(type==TokenType::Fn&&i>0&&
                tokens[i-1].type==TokenType::Async&&boundary(i-1));
            if(!control_pending&&start&&i+1<tokens.size()&&tokens[i+1].type==TokenType::Identifier){
                if(type==TokenType::Let)add(tokens[i+1],6);
                else if(type==TokenType::Fn)add(tokens[i+1],3);
                else if(type==TokenType::Class||type==TokenType::Struct)add(tokens[i+1],7);
                if(result.size()==512)break;
            }
        }
        switch(type){
            case TokenType::LeftBrace:closes.push_back(TokenType::RightBrace);break;
            case TokenType::LeftParen:closes.push_back(TokenType::RightParen);break;
            case TokenType::LeftBracket:closes.push_back(TokenType::RightBracket);break;
            case TokenType::RightBrace:case TokenType::RightParen:case TokenType::RightBracket:
                // On a mismatched delimiter, keep only earlier safe candidates.
                if(closes.empty()||closes.back()!=type)return result;
                closes.pop_back();
                if(closes.empty()&&type==TokenType::RightBrace)control_pending=false;
                break;
            default:break;
        }
    }
    return result;
}
struct CompletionIndex {
    std::vector<DeclarationCompletion> declarations;
    std::vector<std::uint64_t> protected_positions;
    bool protected_at(std::size_t offset)const{
        return !protected_positions.empty()&&
               ((protected_positions[offset/64]>>(offset%64))&1u)!=0;
    }
};
CompletionIndex completion_index(const std::string& doc){
    std::vector<Lexer::ProtectedSpan> spans;
    CompletionIndex index;
    index.declarations=document_declarations(doc,spans);
    if(!spans.empty()){
        // One bit per byte position, including the EOF caret. With the
        // existing 32 MiB document budget this is roughly 4 MiB total.
        index.protected_positions.resize(doc.size()/64+1);
        for(const auto& span:spans){
            // A caret before the opening delimiter is still in code.
            // A line-comment ending or possibly unterminated EOF span is
            // conservatively protected through its final caret. Interpolated
            // strings are protected as a whole until interpolation scope
            // can be safely resolved.
            const bool include_end=span.end==doc.size()||
                std::string_view(doc).substr(span.begin,2)=="//";
            for(auto i=span.begin+1;i<span.end+static_cast<std::size_t>(include_end);++i)
                index.protected_positions[i/64]|=std::uint64_t{1}<<(i%64);
        }
    }
    return index;
}
struct OpenDocument {
    std::string text;
    std::optional<int> version;
    std::optional<CompletionIndex> completions;
};
std::optional<int> document_version(const Value& td){
    const auto& v=field(td,"version");
    if(!v.is_number())return std::nullopt;
    const auto n=v.as_number();
    if(!std::isfinite(n)||std::trunc(n)!=n||n<std::numeric_limits<int>::min()||
       n>std::numeric_limits<int>::max())return std::nullopt;
    return static_cast<int>(n);
}
std::optional<std::size_t> completion_offset(std::string_view text,std::size_t line,std::size_t column){
    // Locate only the requested line; repeated completion requests do not
    // need to allocate an index for every line of the document.
    std::size_t start=0;
    while(line--){
        const auto end=text.find('\n',start);
        if(end==std::string_view::npos)return std::nullopt;
        start=end+1;
    }
    auto end=text.find('\n',start);
    if(end==std::string_view::npos)end=text.size();
    if(end>start&&text[end-1]=='\r')--end;
    if(auto byte=byte_at(text.substr(start,end-start),column))return start+*byte;
    return std::nullopt;
}
Value completions(const std::vector<DeclarationCompletion>* declarations=nullptr){
    auto v=arr();std::unordered_set<std::string> seen;
    if(declarations)for(const auto& candidate:*declarations){
        seen.insert(candidate.label);
        v.as_array()->push_back(obj({{"label",Value(candidate.label)},{"kind",Value(candidate.kind)},{"detail",Value("Raven document declaration")}}));
    }
    for(auto symbol:symbols){
        if(!seen.insert(symbol).second)continue;
        const std::string_view label=symbol;
        const bool keyword=label=="class"||label=="this"||label=="is"||label=="let"||label=="fn"||label=="struct"||label=="match"||label=="return"||label=="if"||label=="else"||label=="while"||label=="for"||label=="import"||label=="loop"||label=="true"||label=="false";
        v.as_array()->push_back(obj({{"label",Value(symbol)},{"kind",Value(keyword?14:3)},{"detail",Value(keyword?"Raven keyword":"Raven builtin")}}));
    }
    return v;
}
Value document_symbols(const std::string& uri,const std::string& doc){
    auto result=arr();const LineIndex lines(doc);Lexer lexer(doc);Parser p(lexer.tokenize());auto statements=p.parse();if(p.has_error())return result;
    for(const auto& stmt:statements){if(result.as_array()->size()>=4096)break;const Token* name=nullptr;int kind=0;
        if(const auto* f=dynamic_cast<const FunctionStmt*>(stmt.get())){name=&f->name;kind=12;}
        else if(const auto* v=dynamic_cast<const VarDeclStmt*>(stmt.get())){name=&v->name;kind=13;}
        else if(const auto* c=dynamic_cast<const ClassStmt*>(stmt.get())){name=&c->name;kind=5;}
        else if(const auto* s=dynamic_cast<const StructStmt*>(stmt.get())){name=&s->name;kind=23;}
        if(name)result.as_array()->push_back(obj({{"name",Value(safe_utf8(name->lexeme))},{"kind",Value(kind)},{"location",obj({{"uri",Value(uri)},{"range",token_range(lines,name->line,name->column,name->lexeme.size())}})}}));
    }
    return result;
}
}
void LanguageServer::run(std::istream& in,std::ostream& out){
    std::unordered_map<std::string,OpenDocument> documents;std::size_t total=0;bool shutdown=false;
    while(auto frame=read_rpc(in)){
        Value request;try{request=json::decode(*frame);}catch(const std::exception&){rpc_error(out,Value(),-32700,"Parse error");continue;}
        if(!request.is_map()||text_field(request,"jsonrpc")!="2.0"||!field(request,"method").is_string()){rpc_error(out,Value(),-32600,"Invalid Request");continue;}
        const bool is_request=has(request,"id");const auto id=field(request,"id");if(is_request&&!id.is_number()&&!id.is_string()&&!id.is_nil()){rpc_error(out,Value(),-32600,"Invalid Request");continue;}
        const auto method=text_field(request,"method");const auto& params=field(request,"params");const auto& td=field(params,"textDocument");const auto uri=text_field(td,"uri");
        if(method=="exit")break;
        if(shutdown){if(is_request)rpc_error(out,id,-32600,"Server shut down");continue;}
        if(method=="initialize"){if(is_request)respond(out,id,obj({{"capabilities",obj({{"textDocumentSync",obj({{"openClose",Value(true)},{"change",Value(1)}})},{"hoverProvider",Value(true)},{"completionProvider",obj({})},{"documentFormattingProvider",Value(true)},{"documentSymbolProvider",Value(true)},{"positionEncoding",Value("utf-16")}})}}));}
        else if(method=="shutdown"){shutdown=true;if(is_request)respond(out,id,Value());}
        else if(method=="textDocument/didOpen"||method=="textDocument/didChange"){
            const Value* content=&field(td,"text");if(method=="textDocument/didChange"){const auto& changes=field(params,"contentChanges");if(!changes.is_array()||changes.as_array()->empty())continue;const auto& latest=changes.as_array()->back();if(has(latest,"range"))continue;content=&field(latest,"text");}
            if(uri.empty()||!content->is_string()||content->as_string().size()>4*1024*1024)continue;
            auto it=documents.find(uri);
            auto version=document_version(td);
            if(has(td,"version")&&!version)continue;
            if(method=="textDocument/didChange"&&it!=documents.end()&&it->second.version){
                if(version&&*version<=*it->second.version)continue;
                if(!version)version=it->second.version;
            }
            const auto previous=it==documents.end()?0:it->second.text.size();
            if((it==documents.end()&&documents.size()>=64)||total-previous+content->as_string().size()>32*1024*1024)continue;
            total=total-previous+content->as_string().size();
            documents[uri]=OpenDocument{content->as_string(),version,std::nullopt};
            diagnostics(out,uri,documents.at(uri).text);
        }else if(method=="textDocument/didClose"){if(auto it=documents.find(uri);it!=documents.end()){total-=it->second.text.size();documents.erase(it);diagnostics(out,uri,"");}}
        else if(method=="textDocument/completion"){
            if(!is_request)continue;
            const std::vector<DeclarationCompletion>* declarations=nullptr;
            if(auto it=documents.find(uri);it!=documents.end()){
                const auto& pos=field(params,"position");
                const auto line=number_field(pos,"line"),column=number_field(pos,"character");
                // All top-level candidates are offered at any valid UTF-16
                // position; VS Code does its normal prefix filtering.
                if(line&&column)if(const auto offset=completion_offset(it->second.text,*line,*column)){
                    auto& cache=it->second.completions;
                    if(!cache)cache=completion_index(it->second.text);
                    if(cache->protected_at(*offset)){respond(out,id,arr());continue;}
                    declarations=&cache->declarations;
                }
            }
            respond(out,id,completions(declarations));
        }
        else if(method=="textDocument/formatting"){
            if(!is_request)continue;
            auto edits=arr();
            if(auto it=documents.find(uri);it!=documents.end()){
                FormattingOptions options;options.max_output_bytes=4*1024*1024;
                const auto& supplied=field(params,"options");
                if(has(params,"options")&&!supplied.is_map()){
                    rpc_error(out,id,-32602,"Invalid formatting options");continue;
                }
                if(has(supplied,"tabSize")){
                    const auto tab=number_field(supplied,"tabSize");
                    if(!tab||*tab<1||*tab>32){rpc_error(out,id,-32602,"tabSize must be an integer from 1 to 32");continue;}
                    options.tab_size=*tab;
                }
                if(has(supplied,"insertSpaces")){
                    const auto& spaces=field(supplied,"insertSpaces");
                    if(!spaces.is_bool()){rpc_error(out,id,-32602,"insertSpaces must be boolean");continue;}
                    options.insert_spaces=spaces.as_bool();
                }
                auto formatted=Formatter::format(it->second.text,options);
                if(formatted!=it->second.text){
                    auto l=static_cast<std::size_t>(std::count(it->second.text.begin(),it->second.text.end(),'\n'));
                    auto line=line_at(it->second.text,l);
                    edits.as_array()->push_back(obj({{"range",range(0,0,l,utf16_count(line,line.size()))},{"newText",Value(std::move(formatted))}}));
                }
            }
            respond(out,id,edits);
        }
        else if(method=="textDocument/hover"){if(!is_request)continue;Value result;auto it=documents.find(uri);const auto& pos=field(params,"position");auto l=number_field(pos,"line"),c=number_field(pos,"character");if(it!=documents.end()&&l&&c){auto word=word_at(it->second.text,*l,*c);if(!word.empty()){auto doc=get_hover_documentation(word);if(doc.empty())doc="### `"+word+"`\n\nRaven identifier";else{try{doc=json::decode("\""+doc+"\"").as_string();}catch(const std::exception&){}}
            result=obj({{"contents",obj({{"kind",Value("markdown")},{"value",Value(doc)}})}});}}respond(out,id,result);}
        // The old code action fabricated edits at line zero. Do not offer
        // an edit unless a future provider can prove its precise range.
        else if(method=="textDocument/documentSymbol"){if(is_request){auto it=documents.find(uri);respond(out,id,it==documents.end()?arr():document_symbols(uri,it->second.text));}}
        else if(method=="textDocument/codeAction"){if(is_request)respond(out,id,arr());}
        else if(is_request)rpc_error(out,id,-32601,"Method not found");
    }
}
} // namespace raven
