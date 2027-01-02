#include "raven/graphics/obj.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <locale>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace raven::graphics {
namespace {
constexpr std::size_t max_bytes=16u*1024u*1024u;
constexpr std::size_t max_line=16384;
constexpr std::size_t max_polygon=64;
constexpr double epsilon=1e-12;

[[noreturn]] void fail(std::size_t line,const char* message) {
    throw std::runtime_error("OBJ line "+std::to_string(line)+": "+message);
}
bool whitespace(char c){return c==' '||c=='\t'||c=='\r'||c=='\v'||c=='\f';}
std::vector<std::string_view> split(std::string_view line) {
    std::vector<std::string_view> result;
    line=line.substr(0,line.find('#'));
    while(!line.empty()){
        while(!line.empty()&&whitespace(line.front()))line.remove_prefix(1);
        if(line.empty())break;
        std::size_t n=0;
        while(n<line.size()&&!whitespace(line[n]))++n;
        result.push_back(line.substr(0,n));line.remove_prefix(n);
    }
    return result;
}
double number(std::string_view token,std::size_t line) {
    if(token.empty()||token.size()>128)fail(line,"invalid numeric field");
    // Classic locale avoids relying on the host locale or floating-point
    // from_chars availability across the supported C++ standard libraries.
    std::istringstream in{std::string(token)};
    in.imbue(std::locale::classic());
    double value=0;
    if(!(in>>value)||in.peek()!=std::char_traits<char>::eof()||!std::isfinite(value))
        fail(line,"invalid or non-finite numeric field");
    return value;
}
void bounded(double x,std::size_t line){
    if(!std::isfinite(x)||std::abs(x)>1e9)fail(line,"coordinate outside +/-1e9");
}
std::size_t index(std::string_view token,std::size_t count,std::size_t line) {
    if(!token.empty()&&token.front()=='+'){
        token.remove_prefix(1);
        if(token.empty()||token.front()<'0'||token.front()>'9')fail(line,"invalid face index");
    }
    if(token.empty())fail(line,"missing or invalid face index");
    int value=0;
    auto [end,ec]=std::from_chars(token.data(),token.data()+token.size(),value);
    if(ec!=std::errc{}||end!=token.data()+token.size()||value==0)
        fail(line,"invalid face index");
    const auto signed_count=static_cast<std::int64_t>(count);
    const std::int64_t resolved=value>0?static_cast<std::int64_t>(value)-1:signed_count+value;
    if(resolved<0||resolved>=signed_count)fail(line,"face index out of bounds or forward reference");
    return static_cast<std::size_t>(resolved);
}
struct Corner { std::size_t vertex, uv=missing_uv; };
Corner corner(std::string_view token,std::size_t vertices,std::size_t uv,std::size_t normals,std::size_t line) {
    const auto first=token.find('/');
    if(first==std::string_view::npos)return {index(token,vertices,line)};
    Corner result{index(token.substr(0,first),vertices,line)};
    const auto rest=token.substr(first+1);
    const auto second=rest.find('/');
    if(second==std::string_view::npos){result.uv=index(rest,uv,line);return result;}
    const auto tex=rest.substr(0,second);
    if(!tex.empty())result.uv=index(tex,uv,line);
    (void)index(rest.substr(second+1),normals,line);
    return result;
}
Vec3 sub(Vec3 a,Vec3 b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
Vec3 cross(Vec3 a,Vec3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
double dot(Vec3 a,Vec3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
double turn(Vec2 a,Vec2 b,Vec2 c){return (b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);}
bool on_segment(Vec2 a,Vec2 b,Vec2 p){
    return std::abs(turn(a,b,p))<=epsilon &&
        p.x>=std::min(a.x,b.x)-epsilon&&p.x<=std::max(a.x,b.x)+epsilon&&
        p.y>=std::min(a.y,b.y)-epsilon&&p.y<=std::max(a.y,b.y)+epsilon;
}
bool intersects(Vec2 a,Vec2 b,Vec2 c,Vec2 d){
    const double x=turn(a,b,c),y=turn(a,b,d),z=turn(c,d,a),w=turn(c,d,b);
    if(((x>epsilon&&y< -epsilon)||(x< -epsilon&&y>epsilon))&&
       ((z>epsilon&&w< -epsilon)||(z< -epsilon&&w>epsilon)))return true;
    return on_segment(a,b,c)||on_segment(a,b,d)||on_segment(c,d,a)||on_segment(c,d,b);
}

void triangulate(ObjMesh& mesh,const std::vector<Corner>& ids,Color color,std::size_t line) {
    const std::size_t n=ids.size();
    if(mesh.faces.size()+n-2>max_mesh_faces)fail(line,"triangle capacity exceeded");
    // Work in a translated, normalized coordinate system, keeping the
    // predicates well-scaled even when coordinates are large or tiny.
    std::vector<Vec3> local;local.reserve(n);
    double extent=0;
    for(auto id:ids){
        const auto p=sub(mesh.vertices[id.vertex],mesh.vertices[ids.front().vertex]);
        extent=std::max({extent,std::abs(p.x),std::abs(p.y),std::abs(p.z)});
        local.push_back(p);
    }
    if(extent==0)fail(line,"degenerate face");
    for(auto& p:local)p={p.x/extent,p.y/extent,p.z/extent};
    Vec3 normal{0,0,0};
    for(std::size_t i=0;i<n;++i){
        const auto c=cross(local[i],local[(i+1)%n]);
        normal={normal.x+c.x,normal.y+c.y,normal.z+c.z};
    }
    const double norm=std::hypot(normal.x,normal.y,normal.z);
    if(norm<=epsilon)fail(line,"degenerate or self-intersecting face");
    normal={normal.x/norm,normal.y/norm,normal.z/norm};
    std::vector<Vec2> points;points.reserve(n);
    for(auto p:local){
        if(std::abs(dot(p,normal))>1e-8)fail(line,"non-planar polygon; triangulate before export");
        if(std::abs(normal.x)>=std::max(std::abs(normal.y),std::abs(normal.z)))points.push_back({p.y,p.z});
        else if(std::abs(normal.y)>=std::abs(normal.z))points.push_back({p.x,p.z});
        else points.push_back({p.x,p.y});
    }
    double area=0;
    for(std::size_t i=0;i<n;++i){
        const auto a=points[i],b=points[(i+1)%n];
        if(std::hypot(a.x-b.x,a.y-b.y)<=epsilon)fail(line,"duplicate adjacent face vertex");
        area+=a.x*b.y-a.y*b.x;
        for(std::size_t j=i+1;j<n;++j){
            if(j==i+1||(i==0&&j==n-1))continue;
            if(intersects(a,b,points[j],points[(j+1)%n]))fail(line,"self-intersecting polygon");
        }
    }
    if(std::abs(area)<=epsilon)fail(line,"zero-area polygon");
    const double sign=area>0?1:-1;
    auto emit=[&](std::size_t a,std::size_t b,std::size_t c){
        const std::array<std::size_t,3> indices{ids[a].vertex,ids[b].vertex,ids[c].vertex};
        mesh.faces.push_back({indices,color});
        mesh.uv_faces.push_back({indices,{ids[a].uv,ids[b].uv,ids[c].uv},color});
    };
    std::vector<std::size_t> remaining(n);std::iota(remaining.begin(),remaining.end(),0);
    while(remaining.size()>3){
        bool found=false;
        for(std::size_t i=0;i<remaining.size();++i){
            const auto prev=remaining[(i+remaining.size()-1)%remaining.size()],cur=remaining[i],
                       next=remaining[(i+1)%remaining.size()];
            if(sign*turn(points[prev],points[cur],points[next])<=epsilon)continue;
            bool occupied=false;
            for(auto other:remaining){
                if(other==prev||other==cur||other==next)continue;
                const auto p=points[other];
                if(sign*turn(points[prev],points[cur],p)>=-epsilon&&
                   sign*turn(points[cur],points[next],p)>=-epsilon&&
                   sign*turn(points[next],points[prev],p)>=-epsilon){occupied=true;break;}
            }
            if(occupied)continue;
            emit(prev,cur,next);
            remaining.erase(remaining.begin()+static_cast<std::ptrdiff_t>(i));
            found=true;break;
        }
        if(!found)fail(line,"cannot triangulate degenerate polygon");
    }
    if(sign*turn(points[remaining[0]],points[remaining[1]],points[remaining[2]])<=epsilon)
        fail(line,"degenerate final triangle");
    emit(remaining[0],remaining[1],remaining[2]);
}

} // namespace

ObjMesh parse_obj(std::string_view source,Color color) {
    if(source.size()>max_bytes)throw std::runtime_error("OBJ exceeds 16 MiB input limit.");
    if(source.starts_with("\xef\xbb\xbf"))source.remove_prefix(3);
    ObjMesh mesh;
    std::size_t line_no=0,normals=0;
    while(!source.empty()){
        ++line_no;
        const auto newline=source.find('\n');
        auto line=source.substr(0,newline);
        if(line.size()>max_line)fail(line_no,"line too long");
        if(line.find('\0')!=std::string_view::npos)fail(line_no,"unexpected NUL byte");
        if(newline==std::string_view::npos)source={};else source.remove_prefix(newline+1);
        auto fields=split(line);
        if(fields.empty())continue;
        const auto kind=fields[0];
        if(kind=="v"){
            if(fields.size()!=4&&fields.size()!=5)fail(line_no,"vertex expects x y z [w]");
            if(mesh.vertices.size()>=max_mesh_vertices)fail(line_no,"vertex capacity exceeded");
            Vec3 p{number(fields[1],line_no),number(fields[2],line_no),number(fields[3],line_no)};
            if(fields.size()==5){
                const double w=number(fields[4],line_no);if(w==0)fail(line_no,"homogeneous w must not be zero");
                p={p.x/w,p.y/w,p.z/w};
            }
            bounded(p.x,line_no);bounded(p.y,line_no);bounded(p.z,line_no);
            mesh.vertices.push_back(p);
        }else if(kind=="vt"){
            if(fields.size()<2||fields.size()>4)fail(line_no,"invalid texture coordinate count");
            if(mesh.uvs.size()>=max_mesh_vertices)fail(line_no,"texture coordinate capacity exceeded");
            const double u=number(fields[1],line_no),v=fields.size()>=3?number(fields[2],line_no):0.;
            bounded(u,line_no);bounded(v,line_no);bounded(1-v,line_no);
            if(fields.size()==4)bounded(number(fields[3],line_no),line_no);
            // Wavefront UV origin is lower-left; the rasterizer samples from
            // upper-left, so convert once during import.
            mesh.uvs.push_back({u,1-v});
        }else if(kind=="vn"){
            if(fields.size()!=4)fail(line_no,"invalid normal coordinate count");
            if(normals>=max_mesh_vertices)fail(line_no,"normal capacity exceeded");
            for(std::size_t i=1;i<fields.size();++i)bounded(number(fields[i],line_no),line_no);
            ++normals;
        }else if(kind=="f"){
            if(fields.size()<4||fields.size()>max_polygon+1)fail(line_no,"face requires 3..64 corners");
            std::vector<Corner> ids;ids.reserve(fields.size()-1);
            for(std::size_t i=1;i<fields.size();++i)ids.push_back(corner(fields[i],mesh.vertices.size(),mesh.uvs.size(),normals,line_no));
            triangulate(mesh,ids,color,line_no);
        }else if(kind=="o"||kind=="g"||kind=="s"||kind=="usemtl"||kind=="mtllib"){
            // Metadata is ignored. In particular mtllib is NEVER opened.
        }else fail(line_no,"unsupported OBJ record");
    }
    if(mesh.vertices.empty()||mesh.faces.empty())throw std::runtime_error("OBJ contains no drawable faces.");
    return mesh;
}
ObjMesh load_obj(const std::string& path,Color color) {
    if(path.find('\0')!=std::string::npos)throw std::runtime_error("OBJ path contains NUL.");
    std::ifstream in(path,std::ios::binary);
    if(!in)throw std::runtime_error("Cannot open OBJ file.");
    std::string bytes;std::array<char,8192> chunk{};
    while(in.read(chunk.data(),static_cast<std::streamsize>(chunk.size()))||in.gcount()!=0){
        const auto n=static_cast<std::size_t>(in.gcount());
        if(n>max_bytes-bytes.size())throw std::runtime_error("OBJ exceeds 16 MiB input limit.");
        bytes.append(chunk.data(),n);
    }
    if(in.bad()||!in.eof())throw std::runtime_error("Cannot read OBJ file.");
    return parse_obj(bytes,color);
}
} // namespace raven::graphics
