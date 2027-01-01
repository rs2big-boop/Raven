#include "raven/physics/collision.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace raven::physics {
namespace {

void validate(Vector v,std::size_t n) {
    if(n<2||n>4||v.size()!=n)
        throw std::runtime_error("Physics vectors must have matching dimensions of 2, 3 or 4.");
    for(double x:v)if(!std::isfinite(x)||std::abs(x)>1e9)
        throw std::runtime_error("Physics vector components must be finite and within +/-1e9.");
}
void validate_box(Box box,std::size_t n) {
    validate(box.min,n);validate(box.max,n);
    for(std::size_t i=0;i<n;++i)if(box.min[i]>=box.max[i])
        throw std::runtime_error("Physics box requires min < max on every axis.");
}
bool overlap_unchecked(Box a,Box b) {
    for(std::size_t i=0;i<a.min.size();++i)
        if(a.max[i]<=b.min[i]||a.min[i]>=b.max[i])return false;
    return true;
}
void validate_radius(double r) {
    if(!std::isfinite(r)||r<0||r>1e9)
        throw std::runtime_error("Physics radius must be finite and in 0..1e9.");
}
}

bool aabb_overlap(Box a,Box b) {
    const auto n=a.min.size();
    validate_box(a,n);validate_box(b,n);
    return overlap_unchecked(a,b);
}

bool sphere_overlap(Vector a,double ra,Vector b,double rb) {
    const auto n=a.size();
    validate(a,n);validate(b,n);validate_radius(ra);validate_radius(rb);
    // Hypot is safe even for subnormal coordinate deltas.
    double distance=0;
    for(std::size_t i=0;i<n;++i)distance=std::hypot(distance,a[i]-b[i]);
    return distance<=ra+rb;
}

std::optional<SweepHit> sweep_aabb(Box a,Vector delta,Box b) {
    const auto n=a.min.size();
    validate_box(a,n);validate_box(b,n);validate(delta,n);
    if(overlap_unchecked(a,b)){
        // Choose a minimum translation out of b, including containment.
        // Equal distances prefer the lower axis and then negative direction.
        SweepHit hit;hit.started_overlapping=true;
        double best=std::numeric_limits<double>::infinity();
        for(std::size_t i=0;i<n;++i){
            const double negative=a.max[i]-b.min[i],positive=b.max[i]-a.min[i];
            const double dist=std::min(negative,positive);
            if(dist<best){
                best=dist;hit.normal.fill(0);hit.normal[i]=negative<=positive?-1:1;
            }
        }
        hit.penetration=best;
        return hit;
    }

    // Slab intersection in configuration space. A stationary axis must
    // already have positive overlap: moving tangentially along a touching
    // boundary does not block. Starting contacts moving away are ignored.
    double enter=-std::numeric_limits<double>::infinity();
    double exit=std::numeric_limits<double>::infinity();
    std::size_t axis=0;
    double sign=0;
    for(std::size_t i=0;i<n;++i){
        const double d=delta[i];
        if(d==0){
            if(a.max[i]<=b.min[i]||a.min[i]>=b.max[i])return std::nullopt;
            continue;
        }
        // A subnormal displacement may yield +/-infinity when divided
        // into a finite gap; interval comparisons handle this safely.
        const double t0=(b.min[i]-a.max[i])/d,t1=(b.max[i]-a.min[i])/d;
        const double first=std::min(t0,t1),last=std::max(t0,t1);
        if(first>enter){enter=first;axis=i;sign=d>0?-1:1;}
        exit=std::min(exit,last);
        if(enter>=exit)return std::nullopt;
    }
    if(!std::isfinite(enter)||enter<0||enter>1||exit<=0||sign==0)return std::nullopt;
    SweepHit hit;
    hit.time=std::max(0.0,enter);hit.normal[axis]=sign;
    return hit;
}

std::optional<SweepHit> sweep_sphere(Vector a,double ra,Vector delta,Vector b,double rb){
    const auto n=a.size();
    validate(a,n);validate(b,n);validate(delta,n);validate_radius(ra);validate_radius(rb);
    const double radius=ra+rb;
    if(radius==0)return std::nullopt; // no interior to enter
    std::array<double,4> offset{},direction{};
    double distance=0,max_speed=0;
    for(std::size_t i=0;i<n;++i){
        offset[i]=a[i]-b[i];
        distance=std::hypot(distance,offset[i]);
        max_speed=std::max(max_speed,std::abs(delta[i]));
    }
    auto normalize=[n](std::array<double,4>& normal){
        double largest=0;
        for(std::size_t i=0;i<n;++i)largest=std::max(largest,std::abs(normal[i]));
        if(largest==0)return false;
        double length=0;
        for(std::size_t i=0;i<n;++i){normal[i]/=largest;length+=normal[i]*normal[i];}
        length=std::sqrt(length);
        for(std::size_t i=0;i<n;++i)normal[i]/=length;
        return true;
    };
    if(distance<radius){
        SweepHit hit;hit.started_overlapping=true;hit.penetration=radius-distance;hit.normal=offset;
        if(!normalize(hit.normal))hit.normal[0]=-1; // deterministic coincident centers
        return hit;
    }
    if(max_speed==0)return std::nullopt;
    // Normalize a scaled motion to avoid squaring very small displacements.
    double norm=0;
    for(std::size_t i=0;i<n;++i){direction[i]=delta[i]/max_speed;norm+=direction[i]*direction[i];}
    norm=std::sqrt(norm);
    double toward=0;
    for(std::size_t i=0;i<n;++i){
        direction[i]/=norm;toward=std::fma(-offset[i],direction[i],toward);
    }
    if(toward<=0)return std::nullopt; // moving away or tangentially
    if(distance==radius){
        SweepHit hit;hit.normal=offset;normalize(hit.normal);
        return hit;
    }
    // Distance to the infinite motion line from wedge products. Avoid
    // subtracting squared large distances near a small obstacle.
    std::array<double,4> perpendicular{};
    double perpendicular_length=0;
    for(std::size_t i=0;i<n;++i)for(std::size_t j=i+1;j<n;++j){
        const double wedge=offset[i]*direction[j]-offset[j]*direction[i];
        perpendicular_length=std::hypot(perpendicular_length,wedge);
        perpendicular[i]=std::fma(wedge,direction[j],perpendicular[i]);
        perpendicular[j]=std::fma(-wedge,direction[i],perpendicular[j]);
    }
    if(perpendicular_length>=radius)return std::nullopt; // pure graze
    const double half_chord=std::sqrt(radius-perpendicular_length)*std::sqrt(radius+perpendicular_length);
    // Rationalize the entry root to avoid subtracting nearly equal large
    // longitudinal distances when starting just outside contact.
    const double entry=((distance-radius)/(toward+half_chord))*(distance+radius);
    double time=(entry/max_speed)/norm;
    if(!std::isfinite(time)||time<0)return std::nullopt;
    if(time>1){
        // A rounded root just outside the interval is still an endpoint hit
        // if the actual final center is on or inside the expanded ball.
        double end_distance=0;
        for(std::size_t i=0;i<n;++i)end_distance=std::hypot(end_distance,offset[i]+delta[i]);
        if(end_distance>radius)return std::nullopt;
        time=1;
    }
    SweepHit hit;hit.time=time;
    for(std::size_t i=0;i<n;++i)hit.normal[i]=std::fma(-half_chord,direction[i],perpendicular[i]);
    if(!normalize(hit.normal)){
        // Underflow at the smallest representable positive radius.
        for(std::size_t i=0;i<n;++i)hit.normal[i]=-direction[i];
    }
    return hit;
}

std::vector<double> bounce(Vector velocity,Vector normal,double restitution) {
    const auto n=velocity.size();
    validate(velocity,n);validate(normal,n);
    if(!std::isfinite(restitution)||restitution<0||restitution>1)
        throw std::runtime_error("Physics restitution must be in 0..1.");
    // Scale before normalization so even tiny nonzero normals work.
    double max_component=0;
    for(double v:normal)max_component=std::max(max_component,std::abs(v));
    if(max_component==0)throw std::runtime_error("Physics contact normal must be nonzero.");
    std::array<double,4> unit{};
    double norm=0;
    for(std::size_t i=0;i<n;++i){unit[i]=normal[i]/max_component;norm+=unit[i]*unit[i];}
    norm=std::sqrt(norm);
    double inward=0;
    for(std::size_t i=0;i<n;++i){unit[i]/=norm;inward+=velocity[i]*unit[i];}
    std::vector<double> result(velocity.begin(),velocity.end());
    if(inward<0)for(std::size_t i=0;i<n;++i)result[i]-=(1+restitution)*inward*unit[i];
    return result;
}

} // namespace raven::physics
