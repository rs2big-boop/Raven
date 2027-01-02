#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <vector>

namespace raven::numeric {
inline constexpr std::size_t max_matrix_dimension=512,max_matrix_products=64u*1024u*1024u;
inline void matrix_shape(std::size_t rows,std::size_t inner,std::size_t cols){
    if(!rows||!inner||!cols||rows>max_matrix_dimension||inner>max_matrix_dimension||cols>max_matrix_dimension||
       rows*inner*cols>max_matrix_products)
        throw std::invalid_argument("Matrix dimensions must be 1..512 with at most 64M products.");
}
// Dense row-major A(rows×inner) · B(inner×cols). Each cell accumulates
// in increasing inner-index order. The i/k/j loop traverses contiguous
// rows of B and C, without repeatedly unpacking Raven values or transposing B.
template<class Poll>
std::vector<double> matrix_multiply(std::span<const double> a,std::size_t rows,std::size_t inner,
                                    std::span<const double> b,std::size_t cols,Poll poll){
    matrix_shape(rows,inner,cols);
    if(a.size()!=rows*inner||b.size()!=inner*cols)
        throw std::invalid_argument("Matrix arrays do not match the declared dimensions.");
    for(double x:a)if(!std::isfinite(x))throw std::invalid_argument("Matrix values must be finite.");
    for(double x:b)if(!std::isfinite(x))throw std::invalid_argument("Matrix values must be finite.");
    std::vector<double> out(rows*cols,0.0);
    for(std::size_t i=0;i<rows;++i){
        poll();
        double* dest=out.data()+i*cols;
        for(std::size_t k=0;k<inner;++k){
            const double x=a[i*inner+k];const double* src=b.data()+k*cols;
            for(std::size_t j=0;j<cols;++j)dest[j]+=x*src[j];
        }
        for(std::size_t j=0;j<cols;++j)
            if(!std::isfinite(dest[j]))throw std::invalid_argument("Matrix product is not finite.");
    }
    return out;
}
// Tiled transpose keeps both source and destination working sets local.
inline std::vector<double> matrix_transpose(std::span<const double> a,std::size_t rows,std::size_t cols){
    matrix_shape(rows,1,cols);
    if(a.size()!=rows*cols)throw std::invalid_argument("Matrix array does not match the declared dimensions.");
    for(double x:a)if(!std::isfinite(x))throw std::invalid_argument("Matrix values must be finite.");
    std::vector<double> out(rows*cols);
    constexpr std::size_t block=32;
    for(std::size_t ii=0;ii<rows;ii+=block)for(std::size_t jj=0;jj<cols;jj+=block)
        for(std::size_t j=jj;j<std::min(cols,jj+block);++j)
            for(std::size_t i=ii;i<std::min(rows,ii+block);++i)
                out[j*rows+i]=a[i*cols+j];
    return out;
}
inline std::vector<double> matrix_identity(std::size_t n){
    matrix_shape(n,1,n);
    std::vector<double> out(n*n,0.0);
    for(std::size_t i=0;i<n;++i)out[i*n+i]=1.0;
    return out;
}
}
