#include "raven/doc_generator.hpp"
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include <algorithm>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <sstream>

namespace raven {

std::vector<DocItem> DocGenerator::extract(const std::string& source) {
    std::vector<Lexer::ProtectedSpan> spans;
    Lexer lexer(source);
    auto tokens=lexer.tokenize(spans);
    Parser parser(tokens);
    const auto declarations=parser.parse();
    if(parser.has_error()){
        std::string message="Cannot document invalid Raven source.";
        for(const auto& error:parser.errors())message+="\n"+error;
        throw std::runtime_error(message);
    }
    std::vector<std::size_t> line_starts{0};
    for(std::size_t i=0;i<source.size();++i)if(source[i]=='\n')line_starts.push_back(i+1);
    const auto offset=[&](const Token& t){
        if(t.line<1||t.column<1||static_cast<std::size_t>(t.line)>line_starts.size())return source.size();
        return std::min(source.size(),line_starts[t.line-1]+static_cast<std::size_t>(t.column-1));
    };
    const auto in_protected=[&](std::size_t pos){
        const auto span=std::upper_bound(spans.begin(),spans.end(),pos,[](auto p,const auto& s){return p<s.begin;});
        return span!=spans.begin()&&pos<(span-1)->end;
    };
    const auto trim=[](std::string_view text){
        const auto a=text.find_first_not_of(" \t\r\n");
        if(a==std::string_view::npos)return std::string{};
        return std::string(text.substr(a,text.find_last_not_of(" \t\r\n")-a+1));
    };
    const auto comments=[&](int first_line){
        std::vector<std::string> lines;
        for(int l=first_line-1;l>=1;--l){
            const auto start=line_starts[l-1];
            auto end=l<static_cast<int>(line_starts.size())?line_starts[l]-1:source.size();
            if(end>start&&source[end-1]=='\r')--end;
            auto first=start;while(first<end&&(source[first]==' '||source[first]=='\t'))++first;
            const auto span=std::lower_bound(spans.begin(),spans.end(),first,[](const auto& s,auto p){return s.begin<p;});
            if(first+2>end||source.compare(first,2,"//")!=0||span==spans.end()||span->begin!=first)break;
            auto body=first+2;if(body<end&&source[body]==' ')++body;
            lines.emplace_back(source.substr(body,end-body));
        }
        std::string result;
        for(auto i=lines.rbegin();i!=lines.rend();++i){if(i!=lines.rbegin())result+='\n';result+=*i;}
        return result;
    };
    std::vector<DocItem> items;
    std::size_t cursor=0;
    for(const auto& declaration:declarations){
        const auto* fn=dynamic_cast<const FunctionStmt*>(declaration.get());
        const auto* structure=dynamic_cast<const StructStmt*>(declaration.get());
        const auto* klass=dynamic_cast<const ClassStmt*>(declaration.get());
        if(!fn&&!structure&&!klass)continue;
        const auto& name=fn?fn->name:structure?structure->name:klass->name;
        while(cursor<tokens.size()&&tokens[cursor]!=name)++cursor;
        if(cursor==tokens.size()||cursor==0)throw std::runtime_error("Cannot locate declaration source span.");
        const auto declaration_token=fn&&fn->is_async&&cursor>=2?cursor-2:cursor-1;
        DocItem item{fn?"fn":structure?"struct":"class",name.lexeme,{},comments(tokens[declaration_token].line),tokens[declaration_token].line,false,{}};
        if(fn){
            item.is_async=fn->is_async;
            if(cursor+1>=tokens.size()||tokens[cursor+1].type!=TokenType::LeftParen)
                throw std::runtime_error("Cannot locate function signature.");
            std::size_t begin=offset(tokens[cursor+1])+1;
            std::vector<TokenType> nested;
            for(auto j=cursor+2;j<tokens.size();++j){
                const auto& tok=tokens[j];const auto pos=offset(tok);
                if(in_protected(pos))continue;
                const auto type=tok.type;
                if(type==TokenType::RightParen&&nested.empty()){
                    auto arg=trim(std::string_view(source).substr(begin,pos-begin));
                    if(!arg.empty())item.params.push_back(std::move(arg));
                    if(j+2<tokens.size()&&(tokens[j+1].type==TokenType::Colon||tokens[j+1].type==TokenType::Arrow))
                        item.return_type=tokens[j+2].lexeme;
                    cursor=j;break;
                }
                if(type==TokenType::Comma&&nested.empty()){
                    item.params.push_back(trim(std::string_view(source).substr(begin,pos-begin)));begin=pos+1;continue;
                }
                if(type==TokenType::LeftParen||type==TokenType::LeftBrace||type==TokenType::LeftBracket)nested.push_back(type);
                else if(type==TokenType::RightParen||type==TokenType::RightBrace||type==TokenType::RightBracket){
                    if(nested.empty())throw std::runtime_error("Cannot locate nested signature.");
                    nested.pop_back();
                }
            }
            if(item.params.size()!=fn->params.size())throw std::runtime_error("Cannot locate complete function parameters.");
        }
        items.push_back(std::move(item));++cursor;
    }
    return items;
}

std::string DocGenerator::to_markdown(const std::string& module_name,const std::vector<DocItem>& items){
    std::ostringstream out;
    std::unordered_map<std::string,int> counts;
    std::vector<std::string> anchors;
    const auto signature=[](const DocItem& item){
        std::string value=(item.is_async?"async ":"")+item.kind+" "+item.name;
        if(item.kind=="fn"){
            value+="(";
            for(std::size_t i=0;i<item.params.size();++i){if(i)value+=", ";value+=item.params[i];}
            value+=")";
            if(!item.return_type.empty())value+=": "+item.return_type;
        }
        return value;
    };
    // A variable-length code delimiter also accommodates raw backticks in
    // default parameter expressions without corrupting the Markdown.
    const auto code=[](std::string value){
        // Avoid malformed multiline headings and link labels. Raw parameter
        // text remains available in DocItem.
        std::string flattened;flattened.reserve(value.size());
        for(std::size_t i=0;i<value.size();++i){
            if(value[i]=='\r'&&i+1<value.size()&&value[i+1]=='\n')continue;
            flattened+=value[i]=='\r'||value[i]=='\n'?' ':value[i];
        }
        value=std::move(flattened);
        std::size_t run=0,max_run=0;
        for(char c:value){if(c=='`'){max_run=std::max(max_run,++run);}else run=0;}
        const std::string fence(max_run+1,'`');
        if(max_run)return fence+" "+value+" "+fence;
        return fence+value+fence;
    };
    out<<"# Module "<<code(module_name)<<"\n\n";
    if(items.empty()){out<<"*No top-level functions, structs or classes found.*\n";return out.str();}
    out<<"## Index\n\n";
    for(const auto& item:items){
        std::string anchor=item.kind+"-"+item.name;
        const auto count=++counts[anchor];if(count>1)anchor+="-"+std::to_string(count);
        anchors.push_back(anchor);
        out<<"- ["<<code(signature(item))<<"](#"<<anchor<<")\n";
    }
    out<<"\n## Documentation\n\n";
    for(std::size_t i=0;i<items.size();++i){
        const auto& item=items[i];
        out<<"<a name=\""<<anchors[i]<<"\"></a>\n\n### "<<code(signature(item))<<"\n\n";
        if(!item.comment.empty())out<<item.comment<<"\n\n";
        else out<<"*No documentation provided.*\n\n";
    }
    return out.str();
}

} // namespace raven
