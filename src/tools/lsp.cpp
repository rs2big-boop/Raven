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
#include <iostream>
#include <optional>
#include <string_view>
#include <unordered_map>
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
Value completions(){auto v=arr();for(auto symbol:symbols){const std::string_view label=symbol;const bool keyword=label=="class"||label=="this"||label=="is"||label=="let"||label=="fn"||label=="struct"||label=="match"||label=="return"||label=="if"||label=="else"||label=="while"||label=="for"||label=="import"||label=="loop"||label=="true"||label=="false";v.as_array()->push_back(obj({{"label",Value(symbol)},{"kind",Value(keyword?14:3)},{"detail",Value(keyword?"Raven keyword":"Raven builtin")}}));}return v;}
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
    std::unordered_map<std::string,std::string> documents;std::size_t total=0;bool shutdown=false;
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
            if(uri.empty()||!content->is_string()||content->as_string().size()>4*1024*1024)continue;auto it=documents.find(uri);auto previous=it==documents.end()?0:it->second.size();if((it==documents.end()&&documents.size()>=64)||total-previous+content->as_string().size()>32*1024*1024)continue;total=total-previous+content->as_string().size();documents[uri]=content->as_string();diagnostics(out,uri,documents[uri]);
        }else if(method=="textDocument/didClose"){if(auto it=documents.find(uri);it!=documents.end()){total-=it->second.size();documents.erase(it);diagnostics(out,uri,"");}}
        else if(method=="textDocument/completion"){if(is_request)respond(out,id,completions());}
        else if(method=="textDocument/formatting"){if(!is_request)continue;auto edits=arr();if(auto it=documents.find(uri);it!=documents.end()){auto formatted=Formatter::format(it->second);if(formatted!=it->second){auto l=static_cast<std::size_t>(std::count(it->second.begin(),it->second.end(),'\n'));auto line=line_at(it->second,l);edits.as_array()->push_back(obj({{"range",range(0,0,l,utf16_count(line,line.size()))},{"newText",Value(std::move(formatted))}}));}}respond(out,id,edits);}
        else if(method=="textDocument/hover"){if(!is_request)continue;Value result;auto it=documents.find(uri);const auto& pos=field(params,"position");auto l=number_field(pos,"line"),c=number_field(pos,"character");if(it!=documents.end()&&l&&c){auto word=word_at(it->second,*l,*c);if(!word.empty()){auto doc=get_hover_documentation(word);if(doc.empty())doc="### `"+word+"`\n\nRaven identifier";else{try{doc=json::decode("\""+doc+"\"").as_string();}catch(const std::exception&){}}
            result=obj({{"contents",obj({{"kind",Value("markdown")},{"value",Value(doc)}})}});}}respond(out,id,result);}
        // The old code action fabricated edits at line zero. Do not offer
        // an edit unless a future provider can prove its precise range.
        else if(method=="textDocument/documentSymbol"){if(is_request){auto it=documents.find(uri);respond(out,id,it==documents.end()?arr():document_symbols(uri,it->second));}}
        else if(method=="textDocument/codeAction"){if(is_request)respond(out,id,arr());}
        else if(is_request)rpc_error(out,id,-32601,"Method not found");
    }
}
} // namespace raven
