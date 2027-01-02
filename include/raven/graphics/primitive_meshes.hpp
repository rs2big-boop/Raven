#pragma once
#include "raven/graphics/engine.hpp"
#include <cmath>
#include <numbers>
#include <stdexcept>
namespace raven::graphics::primitives {
template<class Point> struct Geometry {std::vector<Point> vertices;std::vector<MeshFace> faces;};
inline void extent(double v){
    if(!std::isfinite(v)||v<1e-6||v>1e9)throw std::runtime_error("Primitive extents must be finite in 1e-6..1e9.");
}
inline Geometry<Vec3> box(Vec3 h,Color color){
    extent(h.x);extent(h.y);extent(h.z);Geometry<Vec3> g;
    g.vertices.reserve(8);g.faces.reserve(12);
    for(std::size_t i=0;i<8;++i)g.vertices.push_back({i&1?h.x:-h.x,i&2?h.y:-h.y,i&4?h.z:-h.z});
    for(unsigned axis=0;axis<3;++axis){
        const auto u=std::size_t{1}<<((axis+1)%3),v=std::size_t{1}<<((axis+2)%3);
        for(unsigned sign=0;sign<2;++sign){
            const auto a=static_cast<std::size_t>(sign)<<axis,b=a|u,c=b|v,d=a|v;
            if(sign){g.faces.push_back({{a,b,c},color});g.faces.push_back({{a,c,d},color});}
            else{g.faces.push_back({{a,c,b},color});g.faces.push_back({{a,d,c},color});}
        }
    }
    return g;
}
inline Geometry<Vec3> sphere(double radius,unsigned segments,unsigned stacks,Color color){
    extent(radius);
    if(segments<3||segments>128||stacks<2||stacks>128)throw std::runtime_error("Sphere segments must be 3..128 and stacks 2..128.");
    Geometry<Vec3> g;g.vertices.reserve(2+static_cast<std::size_t>(segments)*(stacks-1));g.faces.reserve(2*static_cast<std::size_t>(segments)*(stacks-1));
    g.vertices.push_back({0,radius,0});
    for(unsigned j=1;j<stacks;++j){
        const auto theta=std::numbers::pi_v<double>*j/stacks;
        const auto ring=radius*std::sin(theta),y=radius*std::cos(theta);
        for(unsigned i=0;i<segments;++i){
            const auto phi=2*std::numbers::pi_v<double>*i/segments;
            g.vertices.push_back({ring*std::cos(phi),y,ring*std::sin(phi)});
        }
    }
    const auto south=g.vertices.size();g.vertices.push_back({0,-radius,0});
    const auto ring_index=[=](unsigned row,unsigned i){return 1+static_cast<std::size_t>(row)*segments+i;};
    for(unsigned i=0;i<segments;++i){
        const auto next=(i+1)%segments;
        g.faces.push_back({{0,ring_index(0,next),ring_index(0,i)},color});
        for(unsigned row=0;row+1<stacks-1;++row){
            const auto a=ring_index(row,i),b=ring_index(row,next),c=ring_index(row+1,i),d=ring_index(row+1,next);
            g.faces.push_back({{a,b,c},color});g.faces.push_back({{b,d,c},color});
        }
        g.faces.push_back({{south,ring_index(stacks-2,i),ring_index(stacks-2,next)},color});
    }
    return g;
}
inline Geometry<Vec3> frustum(double bottom,double top,double half_height,unsigned segments,Color color){
    extent(half_height);if(bottom!=0)extent(bottom);if(top!=0)extent(top);
    if(bottom==0&&top==0)throw std::runtime_error("Frustum needs a positive radius.");
    if(segments<3||segments>128)throw std::runtime_error("Frustum segments must be 3..128.");
    Geometry<Vec3> g;g.vertices.reserve(2*segments+2);g.faces.reserve(4*segments);
    const auto add_ring=[&](double radius,double y){
        const auto first=g.vertices.size();
        if(radius==0)g.vertices.push_back({0,y,0});
        else for(unsigned i=0;i<segments;++i){const auto phi=2*std::numbers::pi_v<double>*i/segments;g.vertices.push_back({radius*std::cos(phi),y,radius*std::sin(phi)});}
        return first;
    };
    const auto upper=add_ring(top,half_height),lower=add_ring(bottom,-half_height);
    const auto top_center=g.vertices.size();if(top>0)g.vertices.push_back({0,half_height,0});
    const auto bottom_center=g.vertices.size();if(bottom>0)g.vertices.push_back({0,-half_height,0});
    for(unsigned i=0;i<segments;++i){
        const auto j=(i+1)%segments;
        if(top>0)g.faces.push_back({{top_center,upper+j,upper+i},color});
        if(bottom>0)g.faces.push_back({{bottom_center,lower+i,lower+j},color});
        if(top==0)g.faces.push_back({{upper,lower+j,lower+i},color});
        else if(bottom==0)g.faces.push_back({{lower,upper+i,upper+j},color});
        else {g.faces.push_back({{upper+i,upper+j,lower+i},color});g.faces.push_back({{upper+j,lower+j,lower+i},color});}
    }
    return g;
}
inline Geometry<Vec4> simplex(double radius,Color color){
    extent(radius);Geometry<Vec4> g;g.vertices.reserve(5);g.faces.reserve(10);
    const auto q=radius*std::sqrt(5.0)/4,w=-radius/4;
    g.vertices={{q,q,q,w},{q,-q,-q,w},{-q,q,-q,w},{-q,-q,q,w},{0,0,0,radius}};
    for(std::size_t a=0;a<5;++a)for(std::size_t b=a+1;b<5;++b)for(std::size_t c=b+1;c<5;++c)
        g.faces.push_back({{a,b,c},color});
    return g;
}
inline Geometry<Vec4> cross_polytope(double radius,Color color){
    extent(radius);Geometry<Vec4> g;g.vertices.reserve(8);g.faces.reserve(32);
    g.vertices={{-radius,0,0,0},{radius,0,0,0},{0,-radius,0,0},{0,radius,0,0},
                {0,0,-radius,0},{0,0,radius,0},{0,0,0,-radius},{0,0,0,radius}};
    for(std::size_t a=0;a<4;++a)for(std::size_t b=a+1;b<4;++b)for(std::size_t c=b+1;c<4;++c)
        for(std::size_t sign=0;sign<8;++sign)
            g.faces.push_back({{2*a+(sign&1),2*b+((sign>>1)&1),2*c+((sign>>2)&1)},color});
    return g;
}
inline Geometry<Vec3> heightfield(unsigned columns,unsigned rows,double spacing,std::span<const double> heights,Color color){
    if(columns<2||columns>128||rows<2||rows>128)throw std::runtime_error("Heightfield columns and rows must be 2..128.");
    extent(spacing);
    const auto n=static_cast<std::size_t>(columns)*rows;
    const auto hx=spacing*(columns-1)/2,hz=spacing*(rows-1)/2;
    if(hx>1e9||hz>1e9||heights.size()!=n)throw std::runtime_error("Heightfield dimensions, span or sample count invalid.");
    for(double h:heights)if(!std::isfinite(h)||std::abs(h)>1e9)throw std::runtime_error("Heightfield heights must be finite and within +/-1e9.");
    Geometry<Vec3> g;g.vertices.reserve(n);g.faces.reserve(2*static_cast<std::size_t>(columns-1)*(rows-1));
    const auto idx=[=](unsigned x,unsigned z){return static_cast<std::size_t>(z)*columns+x;};
    for(unsigned z=0;z<rows;++z)for(unsigned x=0;x<columns;++x)
        g.vertices.push_back({spacing*x-hx,heights[idx(x,z)],spacing*z-hz});
    for(unsigned z=0;z+1<rows;++z)for(unsigned x=0;x+1<columns;++x){
        const auto a=idx(x,z),b=idx(x+1,z),c=idx(x,z+1),d=idx(x+1,z+1);
        // Consistent upward winding and alternating diagonals.
        if((x+z)&1u){g.faces.push_back({{a,c,b},color});g.faces.push_back({{b,c,d},color});}
        else{g.faces.push_back({{a,c,d},color});g.faces.push_back({{a,d,b},color});}
    }
    return g;
}
inline Geometry<Vec3> torus(double major,double minor,unsigned segments,unsigned rings,Color color){
    extent(major);extent(minor);
    if(major<=minor||major+minor>1e9)throw std::runtime_error("Torus requires major radius greater than minor radius and total radius at most 1e9.");
    if(segments<3||segments>128||rings<3||rings>128)throw std::runtime_error("Torus segments and rings must be 3..128.");
    Geometry<Vec3> g;g.vertices.reserve(static_cast<std::size_t>(segments)*rings);g.faces.reserve(2*static_cast<std::size_t>(segments)*rings);
    for(unsigned i=0;i<segments;++i){
        const auto u=2*std::numbers::pi_v<double>*i/segments,cu=std::cos(u),su=std::sin(u);
        for(unsigned j=0;j<rings;++j){
            const auto v=2*std::numbers::pi_v<double>*j/rings;
            const auto radial=major+minor*std::cos(v);
            g.vertices.push_back({radial*cu,minor*std::sin(v),radial*su});
        }
    }
    const auto idx=[=](unsigned i,unsigned j){return static_cast<std::size_t>(i)*rings+j;};
    for(unsigned i=0;i<segments;++i)for(unsigned j=0;j<rings;++j){
        const auto ni=(i+1)%segments,nj=(j+1)%rings;
        const auto a=idx(i,j),b=idx(i,nj),c=idx(ni,nj),d=idx(ni,j);
        g.faces.push_back({{a,b,c},color});g.faces.push_back({{a,c,d},color});
    }
    return g;
}
inline Geometry<Vec4> duoprism(double radius_a,double radius_b,unsigned sides_a,unsigned sides_b,Color color){
    extent(radius_a);extent(radius_b);
    if(sides_a<3||sides_a>64||sides_b<3||sides_b>64)throw std::runtime_error("Duoprism sides must be 3..64.");
    Geometry<Vec4> g;g.vertices.reserve(static_cast<std::size_t>(sides_a)*sides_b);
    g.faces.reserve(4*static_cast<std::size_t>(sides_a)*sides_b-2*(sides_a+sides_b));
    for(unsigned i=0;i<sides_a;++i){
        const auto a=2*std::numbers::pi_v<double>*i/sides_a,ax=radius_a*std::cos(a),ay=radius_a*std::sin(a);
        for(unsigned j=0;j<sides_b;++j){
            const auto b=2*std::numbers::pi_v<double>*j/sides_b;
            g.vertices.push_back({ax,ay,radius_b*std::cos(b),radius_b*std::sin(b)});
        }
    }
    const auto idx=[=](unsigned i,unsigned j){return static_cast<std::size_t>(i)*sides_b+j;};
    // Polygonal faces from one factor at fixed vertices of the other.
    for(unsigned j=0;j<sides_b;++j)for(unsigned i=1;i+1<sides_a;++i)
        g.faces.push_back({{idx(0,j),idx(i,j),idx(i+1,j)},color});
    for(unsigned i=0;i<sides_a;++i)for(unsigned j=1;j+1<sides_b;++j)
        g.faces.push_back({{idx(i,0),idx(i,j),idx(i,j+1)},color});
    // One square per pair of factor edges.
    for(unsigned i=0;i<sides_a;++i)for(unsigned j=0;j<sides_b;++j){
        const auto ni=(i+1)%sides_a,nj=(j+1)%sides_b;
        const auto a=idx(i,j),b=idx(ni,j),c=idx(ni,nj),d=idx(i,nj);
        g.faces.push_back({{a,b,c},color});g.faces.push_back({{a,c,d},color});
    }
    return g;
}
inline Geometry<Vec4> tesseract(Vec4 h,Color color){
    extent(h.x);extent(h.y);extent(h.z);extent(h.w);Geometry<Vec4> g;g.vertices.reserve(16);g.faces.reserve(48);
    for(std::size_t i=0;i<16;++i)g.vertices.push_back({i&1?h.x:-h.x,i&2?h.y:-h.y,i&4?h.z:-h.z,i&8?h.w:-h.w});
    // Six pairs of varying axes, four fixed sign combinations each.
    // Exactly one triangulation of each square 2-face.
    for(unsigned a=0;a<4;++a)for(unsigned b=a+1;b<4;++b){
        const auto u=std::size_t{1}<<a,v=std::size_t{1}<<b;
        for(std::size_t base=0;base<16;++base)if(!(base&(u|v))){
            g.faces.push_back({{base,base|u,base|u|v},color});
            g.faces.push_back({{base,base|u|v,base|v},color});
        }
    }
    return g;
}
}
