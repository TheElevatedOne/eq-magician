#include "fft.hpp"

#include <fftw3.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>

namespace eqm {

namespace {

enum class Kind { R2C, C2R, Fwd, Inv };

std::mutex gPlanMutex;
std::map<std::pair<Kind, size_t>, fftw_plan> gPlans;

// Plans are made on scratch buffers allocated with fftw_malloc; executing with other fftw_malloc'd
// buffers (new-array execute) is allowed because they share the same alignment.
fftw_plan plan(Kind kind, size_t n) {
    std::lock_guard<std::mutex> lock(gPlanMutex);
    auto key = std::make_pair(kind, n);
    auto it = gPlans.find(key);
    if (it != gPlans.end()) return it->second;
    int ni = int(n);
    fftw_plan p = nullptr;
    switch (kind) {
        case Kind::R2C: {
            double* in = fftw_alloc_real(n);
            fftw_complex* out = fftw_alloc_complex(n / 2 + 1);
            p = fftw_plan_dft_r2c_1d(ni, in, out, FFTW_ESTIMATE | FFTW_DESTROY_INPUT);
            fftw_free(in);
            fftw_free(out);
            break;
        }
        case Kind::C2R: {
            fftw_complex* in = fftw_alloc_complex(n / 2 + 1);
            double* out = fftw_alloc_real(n);
            p = fftw_plan_dft_c2r_1d(ni, in, out, FFTW_ESTIMATE | FFTW_DESTROY_INPUT);
            fftw_free(in);
            fftw_free(out);
            break;
        }
        case Kind::Fwd:
        case Kind::Inv: {
            fftw_complex* a = fftw_alloc_complex(n);
            fftw_complex* b = fftw_alloc_complex(n);
            p = fftw_plan_dft_1d(ni, a, b, kind == Kind::Fwd ? FFTW_FORWARD : FFTW_BACKWARD, FFTW_ESTIMATE);
            fftw_free(a);
            fftw_free(b);
            break;
        }
    }
    gPlans[key] = p;
    return p;
}

}  // namespace

std::vector<cplx> rfft(const double* x, size_t xlen, size_t n) {
    std::vector<cplx> out(n / 2 + 1);
    if (n == 0) return out;
    double* in = fftw_alloc_real(n);
    fftw_complex* o = fftw_alloc_complex(n / 2 + 1);
    size_t m = std::min(xlen, n);
    if (m) std::memcpy(in, x, m * sizeof(double));
    if (m < n) std::memset(in + m, 0, (n - m) * sizeof(double));
    fftw_execute_dft_r2c(plan(Kind::R2C, n), in, o);
    std::memcpy(static_cast<void*>(out.data()), o, (n / 2 + 1) * sizeof(fftw_complex));
    fftw_free(in);
    fftw_free(o);
    return out;
}

std::vector<double> irfft(const std::vector<cplx>& X, size_t n) {
    std::vector<double> out(n);
    if (n == 0) return out;
    fftw_complex* in = fftw_alloc_complex(n / 2 + 1);
    double* o = fftw_alloc_real(n);
    size_t m = std::min(X.size(), n / 2 + 1);
    std::memcpy(in, X.data(), m * sizeof(fftw_complex));
    if (m < n / 2 + 1) std::memset(in + m, 0, (n / 2 + 1 - m) * sizeof(fftw_complex));
    fftw_execute_dft_c2r(plan(Kind::C2R, n), in, o);
    double s = 1.0 / double(n);
    for (size_t i = 0; i < n; i++) out[i] = o[i] * s;
    fftw_free(in);
    fftw_free(o);
    return out;
}

void fft(std::vector<cplx>& x, bool inverse) {
    size_t n = x.size();
    if (n == 0) return;
    fftw_complex* a = fftw_alloc_complex(n);
    fftw_complex* b = fftw_alloc_complex(n);
    std::memcpy(a, x.data(), n * sizeof(fftw_complex));
    fftw_execute_dft(plan(inverse ? Kind::Inv : Kind::Fwd, n), a, b);
    std::memcpy(static_cast<void*>(x.data()), b, n * sizeof(fftw_complex));
    if (inverse) {
        double s = 1.0 / double(n);
        for (auto& v : x) v *= s;
    }
    fftw_free(a);
    fftw_free(b);
}

size_t nextPow2(size_t n) {
    size_t p = 1;
    while (p < n) p <<= 1;
    return p;
}

size_t goodFftSize(size_t n) {
    if (n <= 1) return 1;
    size_t best = nextPow2(n);
    for (size_t a = 1; a < best; a *= 2)
        for (size_t b = a; b < best; b *= 3)
            for (size_t c = b; c < best; c *= 5)
                if (c >= n && c < best) best = c;
    return best;
}

std::vector<double> convolve(const std::vector<double>& a, const std::vector<double>& b) {
    if (a.empty() || b.empty()) return {};
    size_t len = a.size() + b.size() - 1;
    size_t n = goodFftSize(len);
    auto A = rfft(a, n);
    auto B = rfft(b, n);
    for (size_t i = 0; i < A.size(); i++) A[i] *= B[i];
    auto y = irfft(A, n);
    y.resize(len);
    return y;
}

std::vector<double> envelope(const std::vector<double>& x) {
    size_t n = goodFftSize(x.size());
    std::vector<cplx> X(n);
    for (size_t i = 0; i < x.size(); i++) X[i] = x[i];
    fft(X, false);
    // Analytic signal: keep DC and Nyquist, double positive frequencies, zero negative ones.
    for (size_t k = 1; k < (n + 1) / 2; k++) X[k] *= 2.0;
    for (size_t k = n / 2 + 1; k < n; k++) X[k] = 0.0;
    fft(X, true);
    std::vector<double> e(x.size());
    for (size_t i = 0; i < x.size(); i++) e[i] = std::abs(X[i]);
    return e;
}

}  // namespace eqm
