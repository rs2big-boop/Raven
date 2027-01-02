#include "raven/formatter.hpp"
#include "raven/lexer.hpp"
#include <algorithm>
#include <string_view>
#include <vector>

namespace raven {
namespace {
bool horizontal(char c){return c==' '||c=='\t';}
bool opening(char c){return c=='{'||c=='['||c=='(';}
bool closing(char c){return c=='}'||c==']'||c==')';}
bool matches(char a,char b){return (a=='{'&&b=='}')||(a=='['&&b==']')||(a=='('&&b==')');}
bool identical_tokens(const std::vector<Token>& a,const std::vector<Token>& b){
    if(a.size()!=b.size())return false;
    for(std::size_t i=0;i<a.size();++i)if(a[i].type!=b[i].type||a[i].lexeme!=b[i].lexeme)return false;
    return true;
}
}
std::string Formatter::format(const std::string& source) {
    return format(source,FormattingOptions{});
}
std::string Formatter::format(const std::string& source,const FormattingOptions& options) {
    if(options.max_output_bytes&&source.size()>options.max_output_bytes)return source;
    const auto tab_size=options.tab_size>=1&&options.tab_size<=32?options.tab_size:4;
    std::vector<Lexer::ProtectedSpan> spans;
    Lexer lexer(source);const auto before=lexer.tokenize(spans);
    // Malformed lexical input is left alone. Formatting should not attempt
    // to repair or silently rewrite a partial literal in an editor buffer.
    if(std::any_of(before.begin(),before.end(),[](const Token& t){return t.type==TokenType::Invalid;}))return source;
    std::string out;out.reserve(source.size());std::vector<char> nesting;
    std::size_t span_index=0,line_begin=0;
    while(line_begin<source.size()){
        const auto lf=source.find('\n',line_begin);
        const auto end=lf==std::string::npos?source.size():lf+1;
        auto content_end=lf==std::string::npos?end:lf;
        if(content_end>line_begin&&source[content_end-1]=='\r')--content_end;
        while(span_index<spans.size()&&spans[span_index].end<=line_begin)++span_index;
        const bool continuing=span_index<spans.size()&&spans[span_index].begin<line_begin;
        auto first=line_begin;while(first<content_end&&horizontal(source[first]))++first;
        auto last=content_end;while(last>first&&horizontal(source[last-1]))--last;
        // Preserve raw multiline content in its entirety; on a start line
        // retain any trailing bytes belonging to protected text/comments.
        if(!continuing){
            for(auto i=span_index;i<spans.size()&&spans[i].begin<content_end;++i)
                if(spans[i].end>last)last=std::min(content_end,spans[i].end);
            if(first<last){
                auto level=nesting.size(),at=first;
                while(at<last&&closing(source[at])&&level>0&&matches(nesting[level-1],source[at])){
                    --level;++at;while(at<last&&horizontal(source[at]))++at;
                }
                // Avoid huge indentation amplification for malformed/deep input.
                out.append((options.insert_spaces?tab_size:1)*std::min<std::size_t>(128,level),options.insert_spaces?' ':'\t');
                out.append(source,first,last-first);
            }
        }else out.append(source,line_begin,content_end-line_begin);
        out.append(source,content_end,end-content_end); // preserve LF/CRLF and EOF
        // Editor requests should never expand a bounded open document into
        // an arbitrarily large response. Refuse the whole edit, not a prefix.
        if(options.max_output_bytes&&out.size()>options.max_output_bytes)return source;
        // Count only actual source delimiters; lexical spans exclude quoted
        // braces, comments, escapes and synthesized interpolation tokens.
        for(auto at=line_begin;at<content_end;){
            while(span_index<spans.size()&&spans[span_index].end<=at)++span_index;
            if(span_index<spans.size()&&spans[span_index].begin<=at){at=std::min(content_end,spans[span_index].end);continue;}
            const char c=source[at++];
            if(opening(c))nesting.push_back(c);
            else if(closing(c)&&!nesting.empty()&&matches(nesting.back(),c))nesting.pop_back();
        }
        line_begin=end;
    }
    // The raw lexer remains the final guard: byte-for-byte literal values,
    // identifiers, operators and all other semantic tokens must survive.
    if(out==source)return out;
    Lexer formatted(out);return identical_tokens(before,formatted.tokenize())?out:source;
}
} // namespace raven
