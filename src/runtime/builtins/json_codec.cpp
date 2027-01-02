#include "raven/runtime/json_codec.hpp"
#include "raven/runtime/decimal_parse.hpp"

#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#include "raven/concurrency/container_lock.hpp"
#include "raven/runtime/memory/cycle_collector.hpp"
#include "raven/runtime/integer_conversion.hpp"

namespace raven::json {
namespace {

// JSON permits all Unicode scalar values. Raw strings must be valid UTF-8;
// ASCII control characters are handled by the string encoder/decoder.
std::size_t utf8_width(std::string_view text,std::size_t at) noexcept {
    if(at>=text.size())return 0;
    const auto lead=static_cast<unsigned char>(text[at]);
    if(lead<0x80)return 1;
    unsigned cp=0,minimum=0;std::size_t width=0;
    if(lead>=0xc2&&lead<=0xdf){cp=lead&31;minimum=0x80;width=2;}
    else if(lead>=0xe0&&lead<=0xef){cp=lead&15;minimum=0x800;width=3;}
    else if(lead>=0xf0&&lead<=0xf4){cp=lead&7;minimum=0x10000;width=4;}
    else return 0;
    if(width>text.size()-at)return 0;
    for(std::size_t i=1;i<width;++i){
        const auto byte=static_cast<unsigned char>(text[at+i]);
        if((byte&0xc0)!=0x80)return 0;
        cp=(cp<<6)|(byte&63);
    }
    return cp>=minimum&&cp<=0x10ffff&&!(cp>=0xd800&&cp<=0xdfff)?width:0;
}

void append_scalar(std::string& out,unsigned cp){
    if(cp<0x80){out.push_back(static_cast<char>(cp));return;}
    if(cp<0x800){out.push_back(static_cast<char>(0xc0|(cp>>6)));}
    else if(cp<0x10000){
        out.push_back(static_cast<char>(0xe0|(cp>>12)));
        out.push_back(static_cast<char>(0x80|((cp>>6)&63)));
    }else{
        out.push_back(static_cast<char>(0xf0|(cp>>18)));
        out.push_back(static_cast<char>(0x80|((cp>>12)&63)));
        out.push_back(static_cast<char>(0x80|((cp>>6)&63)));
    }
    out.push_back(static_cast<char>(0x80|(cp&63)));
}

// Some supported C++ standard libraries still lack floating-point
// charconv overloads. Detect them on a dependent type and use the classic
// stream fallback without changing the JSON grammar or precision.
template <class Float>
bool format_decimal(Float value,char* first,char* last,std::string_view& result){
    if constexpr(requires{std::to_chars(first,last,value,std::chars_format::general,
                                         std::numeric_limits<Float>::max_digits10);}){
        const auto converted=std::to_chars(first,last,value,std::chars_format::general,
                                          std::numeric_limits<Float>::max_digits10);
        if(converted.ec==std::errc{}){
            result=std::string_view(first,static_cast<std::size_t>(converted.ptr-first));
            return true;
        }
    }
    return false;
}


class Encoder {
public:
    std::string run(const Value& value){append_value(value,0);return std::move(out_);}
private:
    std::string out_;
    std::unordered_set<const void*> ancestors_;
    [[noreturn]] static void fail(const char* message){throw std::runtime_error(std::string("to_json(): ")+message);}
    void append(std::string_view bytes){
        if(bytes.size()>max_document_bytes-out_.size())fail("document exceeds 64 MiB");
        out_.append(bytes);
    }
    void quote(std::string_view text){
        static constexpr char hex[]="0123456789abcdef";
        append("\"");
        if(text.size()>max_document_bytes-out_.size())fail("document exceeds 64 MiB");
        std::size_t start=0;
        for(std::size_t i=0;i<text.size();){
            const auto byte=static_cast<unsigned char>(text[i]);
            if(byte>=0x80){
                const auto width=utf8_width(text,i);
                if(!width)fail("string is not valid UTF-8");
                i+=width;continue;
            }
            std::string_view escape;
            char control[6]={'\\','u','0','0','0','0'};
            switch(byte){
                case '"':escape="\\\"";break;
                case '\\':escape="\\\\";break;
                case '\b':escape="\\b";break;
                case '\f':escape="\\f";break;
                case '\n':escape="\\n";break;
                case '\r':escape="\\r";break;
                case '\t':escape="\\t";break;
                default:
                    if(byte<32){
                        control[4]=hex[byte>>4];control[5]=hex[byte&15];
                        escape=std::string_view(control,sizeof(control));
                    }
                    break;
            }
            if(!escape.empty()){
                append(text.substr(start,i-start));append(escape);start=i+1;
            }
            ++i;
        }
        append(text.substr(start));append("\"");
    }
    void number(double n){
        if(!std::isfinite(n))fail("JSON numbers must be finite");
        // Integral doubles in signed range retain the existing compact form;
        // preserve the sign of negative zero. The classic locale and full
        // double precision also work on toolchains without floating to_chars.
        if(n==0&&std::signbit(n)){append("-0.0");return;}
        if(std::trunc(n)==n){
            if(const auto integer=truncate_i64(n)){append(std::to_string(*integer));return;}
        }
        char buffer[64];
        std::string_view formatted_number;
        if(format_decimal(n,buffer,buffer+sizeof(buffer),formatted_number)){
            append(formatted_number);return;
        }
        std::ostringstream formatted;
        formatted.imbue(std::locale::classic());
        formatted<<std::setprecision(std::numeric_limits<double>::max_digits10)<<n;
        append(formatted.str());
    }
    void enter(const void* key,std::size_t depth){
        if(depth>=max_nesting)fail("nesting exceeds 256 containers");
        if(!key)fail("null container handle");
        if(!ancestors_.insert(key).second)fail("cyclic container cannot be represented as JSON");
    }
    void append_value(const Value& value,std::size_t depth){
        if(value.is_nil()){append("null");return;}
        if(value.is_bool()){append(value.as_bool()?"true":"false");return;}
        if(value.is_number()){number(value.as_number());return;}
        if(value.is_string()){quote(value.as_string());return;}
        if(value.is_array()){
            const auto ptr=value.as_array();enter(ptr.get(),depth);
            // Snapshot one level under its container lock and then release
            // before visiting descendants, avoiding nested shard locks.
            std::vector<Value> items;
            {std::lock_guard lock(concurrency::ContainerLock::get_mutex(ptr.get()));items=*ptr;}
            gc::ScopedRoots roots;for(const auto& item:items)roots.add(item);
            append("[");
            for(std::size_t i=0;i<items.size();++i){
                if(i)append(", ");
                append_value(items[i],depth+1);
            }
            append("]");ancestors_.erase(ptr.get());return;
        }
        if(value.is_map()){
            const auto ptr=value.as_map();enter(ptr.get(),depth);
            std::vector<std::pair<std::string,Value>> items;
            {std::lock_guard lock(concurrency::ContainerLock::get_mutex(ptr.get()));
                items.reserve(ptr->size());for(const auto& item:*ptr)items.emplace_back(item.first,item.second);}
            gc::ScopedRoots roots;for(const auto& item:items)roots.add(item.second);
            append("{");
            for(std::size_t i=0;i<items.size();++i){
                if(i)append(", ");
                quote(items[i].first);append(": ");append_value(items[i].second,depth+1);
            }
            append("}");ancestors_.erase(ptr.get());return;
        }
        fail("value is not JSON data");
    }
};

class Decoder {
public:
    explicit Decoder(std::string_view source):src_(source){}
    Value run(){
        if(src_.size()>max_document_bytes)fail("document exceeds 64 MiB");
        auto value=parse_value(0);skip_ws();
        if(pos_!=src_.size())fail("unexpected trailing data");
        return value;
    }
private:
    std::string_view src_;
    std::size_t pos_=0;
    [[noreturn]] void fail(const char* message) const{
        throw std::runtime_error("parse_json(): "+std::string(message)+" at byte "+std::to_string(pos_));
    }
    void skip_ws(){
        while(pos_<src_.size()){
            const char c=src_[pos_];
            if(c!=' '&&c!='\t'&&c!='\n'&&c!='\r')break;
            ++pos_;
        }
    }
    bool consume(char c){
        if(pos_<src_.size()&&src_[pos_]==c){++pos_;return true;}
        return false;
    }
    void require(char c,const char* message){if(!consume(c))fail(message);}
    bool digit() const noexcept{return pos_<src_.size()&&src_[pos_]>='0'&&src_[pos_]<='9';}
    void literal(std::string_view expected){
        if(src_.substr(pos_,expected.size())!=expected)fail("invalid JSON literal");
        pos_+=expected.size();
    }
    Value parse_value(std::size_t depth){
        skip_ws();if(pos_>=src_.size())fail("expected a JSON value");
        switch(src_[pos_]){
            case '{':return object(depth);
            case '[':return array(depth);
            case '"':return Value(string());
            case 't':literal("true");return Value(true);
            case 'f':literal("false");return Value(false);
            case 'n':literal("null");return Value();
            default:if(src_[pos_]=='-'||digit())return number();fail("expected a JSON value");
        }
    }
    Value object(std::size_t depth){
        if(depth>=max_nesting)fail("nesting exceeds 256 containers");
        ++pos_;skip_ws();
        Value result(std::make_shared<std::unordered_map<std::string,Value>>());
        gc::ScopedRoot root(result);
        const auto map=result.as_map();
        if(consume('}'))return result;
        for(;;){
            if(pos_>=src_.size()||src_[pos_]!='"')fail("expected an object member name");
            auto name=string();skip_ws();require(':',"expected ':' after member name");
            (*map)[std::move(name)]=parse_value(depth+1);
            skip_ws();if(consume('}'))return result;
            require(',',"expected ',' or '}'");skip_ws();
        }
    }
    Value array(std::size_t depth){
        if(depth>=max_nesting)fail("nesting exceeds 256 containers");
        ++pos_;skip_ws();
        Value result(std::make_shared<std::vector<Value>>());
        gc::ScopedRoot root(result);
        const auto items=result.as_array();
        if(consume(']'))return result;
        for(;;){
            items->push_back(parse_value(depth+1));
            skip_ws();if(consume(']'))return result;
            require(',',"expected ',' or ']'");
        }
    }
    unsigned hex4(){
        unsigned result=0;
        for(int i=0;i<4;++i){
            if(pos_>=src_.size())fail("incomplete Unicode escape");
            const auto c=src_[pos_++];unsigned digit_value;
            if(c>='0'&&c<='9')digit_value=static_cast<unsigned>(c-'0');
            else if(c>='a'&&c<='f')digit_value=static_cast<unsigned>(c-'a'+10);
            else if(c>='A'&&c<='F')digit_value=static_cast<unsigned>(c-'A'+10);
            else fail("invalid Unicode escape");
            result=(result<<4)|digit_value;
        }
        return result;
    }
    std::string string(){
        ++pos_;std::string result;std::size_t start=pos_;
        while(pos_<src_.size()){
            const auto byte=static_cast<unsigned char>(src_[pos_]);
            if(byte=='"'){result.append(src_.substr(start,pos_-start));++pos_;return result;}
            if(byte<32)fail("unescaped control character");
            if(byte>=0x80){
                const auto width=utf8_width(src_,pos_);
                if(!width)fail("string is not valid UTF-8");
                pos_+=width;continue;
            }
            if(byte!='\\'){++pos_;continue;}
            result.append(src_.substr(start,pos_-start));
            ++pos_;if(pos_>=src_.size())fail("incomplete string escape");
            switch(src_[pos_++]){
                case '"':result.push_back('"');break;
                case '\\':result.push_back('\\');break;
                case '/':result.push_back('/');break;
                case 'b':result.push_back('\b');break;
                case 'f':result.push_back('\f');break;
                case 'n':result.push_back('\n');break;
                case 'r':result.push_back('\r');break;
                case 't':result.push_back('\t');break;
                case 'u':{
                    unsigned cp=hex4();
                    if(cp>=0xd800&&cp<=0xdbff){
                        require('\\',"expected low surrogate");require('u',"expected low surrogate");
                        const unsigned low=hex4();
                        if(low<0xdc00||low>0xdfff)fail("invalid low surrogate");
                        cp=0x10000+((cp-0xd800)<<10)+(low-0xdc00);
                    }else if(cp>=0xdc00&&cp<=0xdfff)fail("unpaired low surrogate");
                    append_scalar(result,cp);break;
                }
                default:fail("invalid string escape");
            }
            start=pos_;
        }
        fail("unterminated string");
    }
    Value number(){
        const auto start=pos_;
        consume('-');
        if(consume('0')){
            if(digit())fail("leading zero in number");
        }else{
            if(!digit())fail("expected digit");
            while(digit())++pos_;
        }
        if(consume('.')){
            if(!digit())fail("expected fraction digit");
            while(digit())++pos_;
        }
        if(consume('e')||consume('E')){
            if(!consume('+'))consume('-');
            if(!digit())fail("expected exponent digit");
            while(digit())++pos_;
        }
        const auto value=parse_finite_decimal(src_.substr(start,pos_-start));
        if(!value)fail("number outside finite double range");
        return Value(*value);
    }
};
} // namespace

std::string encode(const Value& value){return Encoder{}.run(value);}
Value decode(std::string_view source){return Decoder(source).run();}

} // namespace raven::json
