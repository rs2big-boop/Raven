#pragma once
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace raven::numeric {
inline void finite_interpolation(double a,double b,double x){
    if(!std::isfinite(a)||!std::isfinite(b)||!std::isfinite(x))
        throw std::invalid_argument("Interpolation requires finite numbers.");
}
inline double lerp(double a,double b,double t){
    finite_interpolation(a,b,t);return std::lerp(a,b,t);
}
inline double inverse_lerp(double a,double b,double x){
    finite_interpolation(a,b,x);
    if(a==b)throw std::invalid_argument("Inverse interpolation requires distinct endpoints.");
    if(x==a)return 0;
    if(x==b)return 1;
    const double d=b-a,n=x-a;
    if(std::isfinite(d)){
        if(std::isfinite(n))return n/d;
        // Finite opposite-sign numerator overflow: divide its terms
        // first. Their signs are opposed, so no inf-inf cancellation.
        return x/d-a/d;
    }
    // Overflowing denominator implies opposite very large endpoints;
    // normalize before subtraction to retain a finite span.
    const double scale=std::max(std::abs(a),std::abs(b));
    return (x/scale-a/scale)/(b/scale-a/scale);
}
inline double smoothstep(double a,double b,double x){
    finite_interpolation(a,b,x);
    if(a==b)throw std::invalid_argument("Smoothstep requires distinct endpoints.");
    const double t=std::clamp(inverse_lerp(a,b,x),0.0,1.0);
    return t*t*(3.0-2.0*t);
}
}
