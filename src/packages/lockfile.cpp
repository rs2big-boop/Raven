#include "raven/packages/lockfile.hpp"
#include "file_transaction.hpp"
#include <fstream>
#include <sstream>
#include <algorithm>
#include <unordered_set>

namespace raven::packages {
namespace {
bool field_valid(const std::string& field,bool empty_ok=false) {
    if(field.empty())return empty_ok;
    if(field.front()==' '||field.back()==' '||field.front()=='\t'||field.back()=='\t')return false;
    return std::none_of(field.begin(),field.end(),[](unsigned char c){return c<32||c==127;});
}
bool package_valid(const LockedPackage& p){
    return field_valid(p.name)&&field_valid(p.version)&&field_valid(p.source)&&field_valid(p.hash,true);
}
}
bool Lockfile::write(const std::string& filepath,const std::vector<LockedPackage>& packages) {
    std::unordered_set<std::string> names;
    std::vector<const LockedPackage*> sorted;
    sorted.reserve(packages.size());
    for(const auto& p:packages){
        if(!package_valid(p)||!names.insert(p.name).second)return false;
        sorted.push_back(&p);
    }
    std::sort(sorted.begin(),sorted.end(),[](auto a,auto b){return a->name<b->name;});
    std::ostringstream out;
    out<<"# Raven Lockfile (auto-generated, do not edit manually)\n\n";
    for(const auto* p:sorted){
        out<<"package "<<p->name<<"\n  version: "<<p->version<<"\n  source: "<<p->source<<"\n";
        if(!p->hash.empty())out<<"  hash: "<<p->hash<<"\n";
        out<<"\n";
    }
    if(!out||out.tellp()>4*1024*1024)return false;
    return detail::write_file(filepath,out.str());
}
bool Lockfile::read_checked(const std::string& filepath,std::vector<LockedPackage>& packages){
    packages.clear();
    std::ifstream in(filepath,std::ios::binary);
    if(!in)return false;
    in.seekg(0,std::ios::end);
    const auto size=in.tellg();
    if(size<0||size>4*1024*1024)return false;
    in.seekg(0);
    std::vector<LockedPackage> parsed;
    std::unordered_set<std::string> names;
    LockedPackage current;
    bool active=false;
    auto finish=[&]{
        if(!active)return true;
        if(!package_valid(current)||!names.insert(current.name).second)return false;
        parsed.push_back(std::move(current));
        current={};
        return true;
    };
    std::string line;
    while(std::getline(in,line)){
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        auto start=line.find_first_not_of(" \t");
        if(start==std::string::npos||line[start]=='#')continue;
        line.erase(0,start);
        if(line.rfind("package ",0)==0){
            if(!finish())return false;
            active=true;current.name=line.substr(8);continue;
        }
        if(!active)return false;
        auto colon=line.find(':');
        if(colon==std::string::npos)return false;
        const auto key=line.substr(0,colon);
        auto value_start=line.find_first_not_of(" \t",colon+1);
        const auto value=value_start==std::string::npos?std::string{}:line.substr(value_start);
        std::string* field=nullptr;
        if(key=="version")field=&current.version;
        else if(key=="source"||key=="repo")field=&current.source; // legacy CLI spelling
        else if(key=="hash")field=&current.hash;
        else if(key=="resolved"||key=="locked_at")continue; // legacy, not authoritative
        else return false;
        if(!field->empty()||!field_valid(value))return false;
        *field=value;
    }
    if(in.bad()||!in.eof()||!finish())return false;
    packages.swap(parsed);
    return true;
}
std::vector<LockedPackage> Lockfile::read(const std::string& filepath){
    std::vector<LockedPackage> packages;
    read_checked(filepath,packages);
    return packages;
}
bool Lockfile::exists(const std::string& filepath){
    std::ifstream in(filepath);
    return in.good();
}
}
