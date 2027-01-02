#include "raven/runtime/csv_codec.hpp"

#include <cmath>
#include <mutex>
#include <stdexcept>
#include <vector>
#include "raven/concurrency/container_lock.hpp"
#include "raven/runtime/json_codec.hpp"
#include "raven/runtime/memory/cycle_collector.hpp"

namespace raven::csv {
namespace {
bool is_line_end(char c) noexcept {return c=='\n'||c=='\r';}

class Decoder {
public:
    explicit Decoder(std::string_view source):source_(source){}
    Value run(){
        if(source_.size()>max_document_bytes)fail("document exceeds 64 MiB");
        Value result(std::make_shared<std::vector<Value>>());
        gc::ScopedRoot result_root(result);
        auto rows=result.as_array();
        while(pos_<source_.size()){
            // Preserve historical skipping of physically blank records,
            // but never trim data or skip a quoted empty field.
            if(is_line_end(source_[pos_])){advance_line();continue;}
            Value row(std::make_shared<std::vector<Value>>());
            gc::ScopedRoot row_root(row);
            auto fields=row.as_array();
            for(;;){
                if(count_==max_fields)fail("document exceeds one million fields");
                fields->emplace_back(field());++count_;
                if(pos_==source_.size())break;
                if(source_[pos_]==','){++pos_;continue;}
                if(is_line_end(source_[pos_])){advance_line();break;}
                fail("expected comma or record end");
            }
            rows->push_back(std::move(row));
        }
        return result;
    }
private:
    std::string_view source_;
    std::size_t pos_=0,count_=0;
    [[noreturn]] void fail(const char* reason) const {
        throw std::runtime_error("parse_csv(): "+std::string(reason)+" at byte "+std::to_string(pos_));
    }
    void advance_line(){
        if(source_[pos_++]=='\r'&&pos_<source_.size()&&source_[pos_]=='\n')++pos_;
    }
    std::string field(){
        if(pos_==source_.size())return {};
        if(source_[pos_]=='"'){
            ++pos_;
            std::string text;
            for(;;){
                const auto quote=source_.find('"',pos_);
                if(quote==std::string_view::npos){pos_=source_.size();fail("unterminated quoted field");}
                text.append(source_.substr(pos_,quote-pos_));
                pos_=quote+1;
                if(pos_<source_.size()&&source_[pos_]=='"'){text.push_back('"');++pos_;continue;}
                if(pos_<source_.size()&&source_[pos_]!=','&&!is_line_end(source_[pos_]))
                    fail("unexpected data after closing quote");
                return text;
            }
        }
        const auto start=pos_;
        const auto stop=source_.find_first_of(",\"\r\n",pos_);
        pos_=stop==std::string_view::npos?source_.size():stop;
        if(pos_<source_.size()&&source_[pos_]=='"')fail("unexpected quote in unquoted field");
        return std::string(source_.substr(start,pos_-start));
    }
};

class Encoder {
public:
    std::string run(const Value& records){
        if(!records.is_array()||!records.as_array())fail("expected an array of records");
        const auto rows_ptr=records.as_array();
        std::vector<Value> rows;
        {
            std::lock_guard lock(concurrency::ContainerLock::get_mutex(rows_ptr.get()));
            if(rows_ptr->size()>max_fields)fail("document exceeds one million fields");
            rows=*rows_ptr;
        }
        gc::ScopedRoots rows_roots;for(const auto& row:rows)rows_roots.add(row);
        for(std::size_t i=0;i<rows.size();++i){
            if(i)append("\n");
            const auto& row=rows[i];
            if(!row.is_array()||!row.as_array())fail("each record must be an array");
            const auto row_ptr=row.as_array();
            std::vector<Value> fields;
            {
                std::lock_guard lock(concurrency::ContainerLock::get_mutex(row_ptr.get()));
                if(row_ptr->empty())fail("a record must contain at least one field");
                if(row_ptr->size()>max_fields-count_)fail("document exceeds one million fields");
                fields=*row_ptr;
            }
            gc::ScopedRoots field_roots;for(const auto& value:fields)field_roots.add(value);
            count_+=fields.size();
            for(std::size_t j=0;j<fields.size();++j){
                if(j)append(",");
                const auto& value=fields[j];
                if(value.is_string())quote(value.as_string(),fields.size()==1);
                else if(value.is_nil())quote("nil",false);
                else if(value.is_bool()||(value.is_number()&&std::isfinite(value.as_number())))
                    quote(json::encode(value),false);
                else fail("fields must be strings, finite numbers, booleans or nil");
            }
        }
        return std::move(output_);
    }
private:
    std::string output_;
    std::size_t count_=0;
    [[noreturn]] static void fail(const char* reason){
        throw std::runtime_error("to_csv(): "+std::string(reason));
    }
    void append(std::string_view text){
        if(text.size()>max_document_bytes-output_.size())fail("document exceeds 64 MiB");
        output_.append(text);
    }
    void quote(std::string_view text,bool single){
        if(text.find_first_of(",\"\r\n")==std::string_view::npos&&(!single||!text.empty())){
            append(text);return;
        }
        append("\"");
        std::size_t start=0;
        for(;;){
            const auto quote=text.find('"',start);
            if(quote==std::string_view::npos){append(text.substr(start));break;}
            append(text.substr(start,quote-start));append("\"\"");start=quote+1;
        }
        append("\"");
    }
};
} // namespace

Value decode(std::string_view source){return Decoder(source).run();}
std::string encode(const Value& records){return Encoder{}.run(records);}
} // namespace raven::csv
