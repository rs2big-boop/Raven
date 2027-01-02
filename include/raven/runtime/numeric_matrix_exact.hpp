#pragma once
#include "raven/runtime/numeric_matrix.hpp"
#include "raven/runtime/numeric_dot.hpp"

namespace raven::numeric {
// Opt-in exact binary64 products: transpose B once for contiguous dot
// products, then round each cell once. Keep the fast ordered kernel intact.
template<class Poll>
std::vector<double> matrix_multiply_exact(std::span<const double> a,std::size_t rows,std::size_t inner,
                                          std::span<const double> b,std::size_t cols,Poll poll){
    matrix_shape(rows,inner,cols);
    if(a.size()!=rows*inner||b.size()!=inner*cols)
        throw std::invalid_argument("Matrix arrays do not match the declared dimensions.");
    for(double x:a)if(!std::isfinite(x))throw std::invalid_argument("Matrix values must be finite.");
    poll();
    const auto t=matrix_transpose(b,inner,cols);
    std::vector<double> out(rows*cols);
    constexpr std::size_t block=64;
    for(std::size_t i=0;i<rows;++i){
        const auto row=a.subspan(i*inner,inner);
        for(std::size_t j=0;j<cols;++j){
            if(j%block==0)poll();
            // inner <=512, so poll at bounded cell batches rather than
            // redundantly entering the safepoint for every short dot.
            out[i*cols+j]=vector_dot(row,std::span<const double>(t).subspan(j*inner,inner),[]{});
        }
    }
    return out;
}
}
