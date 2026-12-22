// FFT helpers on top of FFTW (double precision). Plans are created once per size and cached;
// executing them is thread safe, so analysis can run on worker threads.
#pragma once

#include <complex>
#include <cstddef>
#include <vector>

namespace eqm {

using cplx = std::complex<double>;

// Real-to-complex FFT of x (zero padded or truncated to n samples). Returns n/2+1 bins, unscaled.
std::vector<cplx> rfft(const double* x, size_t xlen, size_t n);
inline std::vector<cplx> rfft(const std::vector<double>& x, size_t n) { return rfft(x.data(), x.size(), n); }

// Inverse of rfft: n/2+1 bins -> n real samples, scaled by 1/n so irfft(rfft(x)) == x.
std::vector<double> irfft(const std::vector<cplx>& X, size_t n);

// In-place complex FFT. The inverse is scaled by 1/n.
void fft(std::vector<cplx>& x, bool inverse);

size_t nextPow2(size_t n);
// Smallest 2^a 3^b 5^c >= n (fast FFTW sizes).
size_t goodFftSize(size_t n);

// Linear convolution of a and b via FFT.
std::vector<double> convolve(const std::vector<double>& a, const std::vector<double>& b);

// Analytic-signal envelope |x + j H{x}| (Hilbert transform via FFT).
std::vector<double> envelope(const std::vector<double>& x);

}  // namespace eqm
