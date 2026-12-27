/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * math_linalg.cpp - Phases 4-5 statistics, SIMD-dispatched linear algebra,
 * numerical methods, and radix-2 FFT / IFFT.
 */

#include "math_arsenal.hpp"
#include "simd.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace nevaarize {
namespace stdlib {
namespace math_arsenal {

namespace {

constexpr double kTwoPi = 6.283185307179586476925286766559;

#if defined(__x86_64__) || defined(_M_X64)
__attribute__((target("avx2,fma")))
double dotAVX2(const double* a, const double* b, size_t n) {
    __m256d acc = _mm256_setzero_pd();
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        __m256d va = _mm256_loadu_pd(a + i);
        __m256d vb = _mm256_loadu_pd(b + i);
        acc = _mm256_fmadd_pd(va, vb, acc);
    }
    alignas(32) double tmp[4];
    _mm256_store_pd(tmp, acc);
    double sum = (tmp[0] + tmp[1]) + (tmp[2] + tmp[3]);
    for (; i < n; ++i) sum += a[i] * b[i];
    return sum;
}

__attribute__((target("avx512f")))
double dotAVX512(const double* a, const double* b, size_t n) {
    __m512d acc = _mm512_setzero_pd();
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        __m512d va = _mm512_loadu_pd(a + i);
        __m512d vb = _mm512_loadu_pd(b + i);
        acc = _mm512_fmadd_pd(va, vb, acc);
    }
    double sum = _mm512_reduce_add_pd(acc);
    for (; i < n; ++i) sum += a[i] * b[i];
    return sum;
}

__attribute__((target("sse2")))
double dotSSE2(const double* a, const double* b, size_t n) {
    __m128d acc = _mm_setzero_pd();
    size_t i = 0;
    for (; i + 2 <= n; i += 2) {
        __m128d va = _mm_loadu_pd(a + i);
        __m128d vb = _mm_loadu_pd(b + i);
        acc = _mm_add_pd(acc, _mm_mul_pd(va, vb));
    }
    alignas(16) double tmp[2];
    _mm_store_pd(tmp, acc);
    double sum = tmp[0] + tmp[1];
    for (; i < n; ++i) sum += a[i] * b[i];
    return sum;
}

__attribute__((target("avx2,fma")))
void matMulRowAVX2(double aik, const double* bRow, double* cRow, size_t cols) {
    __m256d va = _mm256_set1_pd(aik);
    size_t j = 0;
    for (; j + 4 <= cols; j += 4) {
        __m256d vc = _mm256_loadu_pd(cRow + j);
        __m256d vb = _mm256_loadu_pd(bRow + j);
        vc = _mm256_fmadd_pd(va, vb, vc);
        _mm256_storeu_pd(cRow + j, vc);
    }
    for (; j < cols; ++j) cRow[j] += aik * bRow[j];
}
#endif

double dotDispatch(const double* a, const double* b, size_t n) {
#if defined(__x86_64__) || defined(_M_X64)
    if (n >= 8 && hasSIMD(SIMDLevel::AVX512)) return dotAVX512(a, b, n);
    if (n >= 4 && hasSIMD(SIMDLevel::AVX2)) return dotAVX2(a, b, n);
    if (n >= 2 && hasSIMD(SIMDLevel::SSE2)) return dotSSE2(a, b, n);
#endif
    double sum = 0.0;
    for (size_t i = 0; i < n; ++i) sum += a[i] * b[i];
    return sum;
}

} // namespace

// Phase 4: Statistics
double sumVec(const std::vector<double>& v) {
    double sum = 0.0;
    double comp = 0.0; // Kahan compensation for IEEE-754 accuracy
    for (double x : v) {
        double y = x - comp;
        double t = sum + y;
        comp = (t - sum) - y;
        sum = t;
    }
    return sum;
}

double meanVec(const std::vector<double>& v) {
    if (v.empty()) return std::numeric_limits<double>::quiet_NaN();
    return sumVec(v) / static_cast<double>(v.size());
}

double varianceVec(const std::vector<double>& v) {
    if (v.empty()) return std::numeric_limits<double>::quiet_NaN();
    double m = meanVec(v);
    double acc = 0.0;
    for (double x : v) {
        double d = x - m;
        acc += d * d;
    }
    return acc / static_cast<double>(v.size());
}

double stdDevVec(const std::vector<double>& v) {
    return std::sqrt(varianceVec(v));
}

double medianVec(std::vector<double> v) {
    if (v.empty()) return std::numeric_limits<double>::quiet_NaN();
    size_t mid = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<ptrdiff_t>(mid), v.end());
    double hi = v[mid];
    if ((v.size() & 1U) == 1) return hi;
    double lo = *std::max_element(v.begin(), v.begin() + static_cast<ptrdiff_t>(mid));
    return 0.5 * (lo + hi);
}

double quantileVec(std::vector<double> v, double q) {
    if (v.empty() || std::isnan(q)) return std::numeric_limits<double>::quiet_NaN();
    q = clampVal(q, 0.0, 1.0);
    std::sort(v.begin(), v.end());
    double pos = q * static_cast<double>(v.size() - 1);
    size_t lo = static_cast<size_t>(std::floor(pos));
    size_t hi = static_cast<size_t>(std::ceil(pos));
    double frac = pos - static_cast<double>(lo);
    return lerpVal(v[lo], v[hi], frac);
}

double covarianceVec(const std::vector<double>& a, const std::vector<double>& b) {
    if (a.empty() || a.size() != b.size()) return std::numeric_limits<double>::quiet_NaN();
    double ma = meanVec(a);
    double mb = meanVec(b);
    double acc = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        acc += (a[i] - ma) * (b[i] - mb);
    }
    return acc / static_cast<double>(a.size());
}

double correlationVec(const std::vector<double>& a, const std::vector<double>& b) {
    if (a.empty() || a.size() != b.size()) return std::numeric_limits<double>::quiet_NaN();
    double sa = stdDevVec(a);
    double sb = stdDevVec(b);
    if (sa == 0.0 || sb == 0.0) return std::numeric_limits<double>::quiet_NaN();
    return covarianceVec(a, b) / (sa * sb);
}

// Phase 4: Linear algebra
double dotVec(const std::vector<double>& a, const std::vector<double>& b) {
    if (a.size() != b.size()) return std::numeric_limits<double>::quiet_NaN();
    if (a.empty()) return 0.0;
    return dotDispatch(a.data(), b.data(), a.size());
}

double normVec(const std::vector<double>& a) {
    if (a.empty()) return 0.0;
    return std::sqrt(dotDispatch(a.data(), a.data(), a.size()));
}

std::vector<double> normalizeVec(const std::vector<double>& a) {
    double n = normVec(a);
    std::vector<double> out(a.size(), 0.0);
    if (n == 0.0 || !std::isfinite(n)) return out;
    double inv = 1.0 / n;
    for (size_t i = 0; i < a.size(); ++i) out[i] = a[i] * inv;
    return out;
}

std::vector<double> crossVec3(const std::vector<double>& a, const std::vector<double>& b) {
    if (a.size() != 3 || b.size() != 3) return {};
    return {
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0]
    };
}

std::vector<std::vector<double>> matMul(const std::vector<std::vector<double>>& a,
                                        const std::vector<std::vector<double>>& b) {
    if (a.empty() || b.empty()) return {};
    size_t m = a.size();
    size_t k = a[0].size();
    size_t n = b[0].size();
    if (k == 0 || n == 0 || b.size() != k) return {};
    for (const auto& row : a) {
        if (row.size() != k) return {};
    }
    for (const auto& row : b) {
        if (row.size() != n) return {};
    }
    std::vector<std::vector<double>> c(m, std::vector<double>(n, 0.0));
#if defined(__x86_64__) || defined(_M_X64)
    bool useAvx2 = (n >= 4) && hasSIMD(SIMDLevel::AVX2);
#endif
    for (size_t i = 0; i < m; ++i) {
        for (size_t p = 0; p < k; ++p) {
            double aip = a[i][p];
#if defined(__x86_64__) || defined(_M_X64)
            if (useAvx2) {
                matMulRowAVX2(aip, b[p].data(), c[i].data(), n);
                continue;
            }
#endif
            for (size_t j = 0; j < n; ++j) c[i][j] += aip * b[p][j];
        }
    }
    return c;
}

std::vector<std::vector<double>> matTranspose(const std::vector<std::vector<double>>& a) {
    if (a.empty()) return {};
    size_t rows = a.size();
    size_t cols = a[0].size();
    for (const auto& row : a) {
        if (row.size() != cols) return {};
    }
    std::vector<std::vector<double>> out(cols, std::vector<double>(rows, 0.0));
    for (size_t i = 0; i < rows; ++i) {
        for (size_t j = 0; j < cols; ++j) {
            out[j][i] = a[i][j];
        }
    }
    return out;
}

double matDet(std::vector<std::vector<double>> a) {
    size_t n = a.size();
    if (n == 0) return 1.0;
    for (const auto& row : a) {
        if (row.size() != n) return std::numeric_limits<double>::quiet_NaN();
    }
    double det = 1.0;
    for (size_t i = 0; i < n; ++i) {
        size_t pivot = i;
        double maxAbs = std::abs(a[i][i]);
        for (size_t r = i + 1; r < n; ++r) {
            double v = std::abs(a[r][i]);
            if (v > maxAbs) {
                maxAbs = v;
                pivot = r;
            }
        }
        if (maxAbs < 1e-15) return 0.0;
        if (pivot != i) {
            std::swap(a[pivot], a[i]);
            det = -det;
        }
        double diag = a[i][i];
        det *= diag;
        for (size_t r = i + 1; r < n; ++r) {
            double factor = a[r][i] / diag;
            for (size_t c = i + 1; c < n; ++c) {
                a[r][c] -= factor * a[i][c];
            }
        }
    }
    return det;
}

std::vector<double> matSolve(std::vector<std::vector<double>> a, std::vector<double> b) {
    size_t n = a.size();
    if (n == 0 || b.size() != n) return {};
    for (const auto& row : a) {
        if (row.size() != n) return {};
    }
    for (size_t i = 0; i < n; ++i) {
        size_t pivot = i;
        double maxAbs = std::abs(a[i][i]);
        for (size_t r = i + 1; r < n; ++r) {
            double v = std::abs(a[r][i]);
            if (v > maxAbs) {
                maxAbs = v;
                pivot = r;
            }
        }
        if (maxAbs < 1e-15) return {};
        if (pivot != i) {
            std::swap(a[pivot], a[i]);
            std::swap(b[pivot], b[i]);
        }
        double diag = a[i][i];
        for (size_t r = i + 1; r < n; ++r) {
            double factor = a[r][i] / diag;
            a[r][i] = 0.0;
            for (size_t c = i + 1; c < n; ++c) {
                a[r][c] -= factor * a[i][c];
            }
            b[r] -= factor * b[i];
        }
    }
    std::vector<double> x(n, 0.0);
    for (size_t i = n; i-- > 0;) {
        double sum = b[i];
        for (size_t c = i + 1; c < n; ++c) sum -= a[i][c] * x[c];
        x[i] = sum / a[i][i];
    }
    return x;
}

// Phase 5: Numerical methods and radix-2 FFT / IFFT
double simpsonIntegrate(const std::vector<double>& ys, double a, double b) {
    size_t n = ys.size();
    if (n < 2) return 0.0;
    if (n == 2) return 0.5 * (ys[0] + ys[1]) * (b - a);
    double h = (b - a) / static_cast<double>(n - 1);
    auto simpsonRange = [&](size_t step) -> double {
        size_t m = (n - 1) / step;
        double hh = h * static_cast<double>(step);
        double s = ys[0] + ys[m * step];
        for (size_t i = 1; i < m; ++i) {
            s += ((i & 1U) == 1 ? 4.0 : 2.0) * ys[i * step];
        }
        return s * (hh / 3.0);
    };
    if ((n & 1U) == 1) {
        double s1 = simpsonRange(1);
        // Apply Richardson extrapolation (O(h^4) -> O(h^6)) when divisible by 4.
        if (n >= 5 && ((n - 1) % 4) == 0) {
            double s2 = simpsonRange(2);
            return (16.0 * s1 - s2) / 15.0;
        }
        return s1;
    }
    // Simpson's 1/3 on first n-2 intervals + trapezoidal on last interval
    double sum = ys[0] + ys[n - 2];
    for (size_t i = 1; i + 2 < n; ++i) {
        sum += ((i & 1U) == 1 ? 4.0 : 2.0) * ys[i];
    }
    return sum * (h / 3.0) + 0.5 * (ys[n - 2] + ys[n - 1]) * h;
}

double centralDiff(double fPlus, double fMinus, double h) {
    if (h == 0.0) return std::numeric_limits<double>::quiet_NaN();
    return (fPlus - fMinus) / (2.0 * h);
}

double brentRootFromSamples(const std::vector<double>& xs, const std::vector<double>& ys) {
    if (xs.size() < 2 || xs.size() != ys.size()) return std::numeric_limits<double>::quiet_NaN();
    for (size_t i = 0; i < xs.size(); ++i) {
        if (ys[i] == 0.0) return xs[i];
    }
    for (size_t i = 0; i + 1 < xs.size(); ++i) {
        double x0 = xs[i];
        double x1 = xs[i + 1];
        double y0 = ys[i];
        double y1 = ys[i + 1];
        if ((y0 < 0.0 && y1 > 0.0) || (y0 > 0.0 && y1 < 0.0)) {
            // Try Brent inverse quadratic interpolation when a 3rd distinct sample exists.
            if (i + 2 < xs.size()) {
                double x2 = xs[i + 2];
                double y2 = ys[i + 2];
                if (y0 != y1 && y1 != y2 && y0 != y2) {
                    double r = (x0 * y1 * y2) / ((y0 - y1) * (y0 - y2)) +
                               (x1 * y0 * y2) / ((y1 - y0) * (y1 - y2)) +
                               (x2 * y0 * y1) / ((y2 - y0) * (y2 - y1));
                    double lo = std::min(x0, x1);
                    double hi = std::max(x0, x1);
                    if (std::isfinite(r) && r >= lo && r <= hi) return r;
                }
            }
            double t = -y0 / (y1 - y0);
            return lerpVal(x0, x1, t);
        }
    }
    return std::numeric_limits<double>::quiet_NaN();
}

ComplexPair fftTransform(const std::vector<double>& reIn, const std::vector<double>& imIn, bool inverse) {
    size_t n = reIn.size();
    ComplexPair out;
    if (n == 0 || imIn.size() != n || (n & (n - 1U)) != 0) return out;
    out.re = reIn;
    out.im = imIn;

    // Bit-reversal permutation
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1U;
        for (; j & bit; bit >>= 1U) j ^= bit;
        j ^= bit;
        if (i < j) {
            std::swap(out.re[i], out.re[j]);
            std::swap(out.im[i], out.im[j]);
        }
    }

    double sign = inverse ? 1.0 : -1.0;
    for (size_t len = 2; len <= n; len <<= 1U) {
        double ang = sign * (kTwoPi / static_cast<double>(len));
        double wLenRe = std::cos(ang);
        double wLenIm = std::sin(ang);
        size_t half = len >> 1U;
        for (size_t i = 0; i < n; i += len) {
            double wRe = 1.0;
            double wIm = 0.0;
            for (size_t j = 0; j < half; ++j) {
                double uRe = out.re[i + j];
                double uIm = out.im[i + j];
                double vRe = out.re[i + j + half] * wRe - out.im[i + j + half] * wIm;
                double vIm = out.re[i + j + half] * wIm + out.im[i + j + half] * wRe;
                out.re[i + j] = uRe + vRe;
                out.im[i + j] = uIm + vIm;
                out.re[i + j + half] = uRe - vRe;
                out.im[i + j + half] = uIm - vIm;
                double nextWRe = wRe * wLenRe - wIm * wLenIm;
                wIm = wRe * wLenIm + wIm * wLenRe;
                wRe = nextWRe;
            }
        }
    }

    if (inverse) {
        double invN = 1.0 / static_cast<double>(n);
        for (size_t i = 0; i < n; ++i) {
            out.re[i] *= invN;
            out.im[i] *= invN;
        }
    }
    return out;
}

} // namespace math_arsenal
} // namespace stdlib
} // namespace nevaarize
