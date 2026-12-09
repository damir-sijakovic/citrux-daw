#pragma once
// The spectral effects' shared parts: a radix-2 FFT with a precomputed twiddle table (sizes up to
// 4096), and a phase wrap. Audio thread safe (Init allocates: call it from Prepare or when the size
// changes, which the effects do only on a parameter change).
#include <cmath>
#include <complex>
#include <utility>
#include <vector>

namespace daw {

// radix-2 FFT with a precomputed twiddle table (size n, a power of two up to 4096)
class SpectralFft {
public:
    void Init(int n)
    {
        if (n == n_) return;
        n_ = n;
        tw_.resize(size_t(n / 2));
        for (int k = 0; k < n / 2; ++k) tw_[size_t(k)] = std::polar(1.f, -2 * 3.14159265358979f * float(k) / float(n));
        rev_.resize(size_t(n));
        int bits = 0;
        while ((1 << bits) < n) ++bits;
        for (int i = 0; i < n; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b) r |= ((i >> b) & 1) << (bits - 1 - b);
            rev_[size_t(i)] = r;
        }
    }
    void Run(std::complex<float>* a, bool inverse) const
    {
        const int n = n_;
        for (int i = 0; i < n; ++i)
            if (i < rev_[size_t(i)]) std::swap(a[i], a[rev_[size_t(i)]]);
        for (int len = 2; len <= n; len <<= 1) {
            const int step = n / len;
            for (int i = 0; i < n; i += len)
                for (int k = 0; k < len / 2; ++k) {
                    std::complex<float> w = tw_[size_t(k * step)];
                    if (inverse) w = std::conj(w);
                    const std::complex<float> u = a[i + k], v = a[i + k + len / 2] * w;
                    a[i + k] = u + v;
                    a[i + k + len / 2] = u - v;
                }
        }
    }

private:
    int n_ = 0;
    std::vector<std::complex<float>> tw_;
    std::vector<int> rev_;
};

inline float WrapPi(float x)
{
    x = std::fmod(x + 3.14159265358979f, 2 * 3.14159265358979f);
    if (x < 0) x += 2 * 3.14159265358979f;
    return x - 3.14159265358979f;
}

} // namespace daw
