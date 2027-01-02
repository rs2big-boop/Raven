#pragma once
#include "raven/graphics/grapheme.hpp"
#include <string_view>

namespace raven::graphics::detail {
// Greedy logical line wrapping. The input is one already validated UTF-8
// line (paragraph input is bounded to 256 bytes). Measure takes a full
// prefix so shaped runs need not assume additive glyph widths.
// Prefer standalone ASCII spaces; a long word breaks only at grapheme
// boundaries. An oversized cluster is emitted once and left to clipping.
template<class Measure,class Visit>
void wrap_paragraph_line(std::string_view line,int available,Measure measure,Visit visit){
    if(line.empty()||available<=0){visit(line);return;}
    std::size_t start=0;
    while(start<line.size()){
        if(measure(line.substr(start))<=available){visit(line.substr(start));break;}
        // Most prose wraps at a word boundary. Measure whole-word
        // candidates first so shaping is not repeated for every character.
        std::size_t space=std::string_view::npos;
        for(auto p=line.find(' ',start+1);p!=std::string_view::npos;p=line.find(' ',p+1)){
            if(grapheme::next(line,p)!=p+1)continue;
            if(measure(line.substr(start,p-start))>available)break;
            space=p;
        }
        if(space!=std::string_view::npos){
            visit(line.substr(start,space-start));start=space;
            while(start<line.size()&&line[start]==' '&&grapheme::next(line,start)==start+1)++start;
            continue;
        }
        // A long first word needs a grapheme-safe hard break.
        std::size_t end=start;
        for(std::size_t p=start;p<line.size();){
            const auto next=grapheme::next(line,p);
            if(measure(line.substr(start,next-start))>available){
                if(end==start){visit(line.substr(start,next-start));start=next;}
                else{visit(line.substr(start,end-start));start=end;}
                break;
            }
            end=next;p=next;
            if(p==line.size()){visit(line.substr(start));start=line.size();break;}
        }
    }
}
}
