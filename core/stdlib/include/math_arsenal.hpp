/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * math_arsenal.hpp - Shared zero-dependency C++26 math kernels for stdlib math.
 */

#ifndef NEVAARIZE_STDLIB_MATH_ARSENAL_HPP
#define NEVAARIZE_STDLIB_MATH_ARSENAL_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace nevaarize {
namespace stdlib {
namespace math_arsenal {

// Phase 1: Constants
bool lookupConstant(const std::string& lowerName, double& outValue);

// Phase 1: Core numerics and IEEE-754 predicates
double log2Val(double x);
double exp2Val(double x);
double expm1Val(double x);
double log1pVal(double x);
double cbrtVal(double x);
double hypotVal(double x, double y);
double fmaVal(double a, double b, double c);
double truncVal(double x);
double signVal(double x);
double clampVal(double x, double lo, double hi);
double lerpVal(double a, double b, double t);
double copySignVal(double x, double y);
bool isNaNVal(double x);
bool isInfVal(double x);
bool isFiniteVal(double x);

// Phase 2: Hyperbolic and special functions
double sinhVal(double x);
double coshVal(double x);
double tanhVal(double x);
double asinhVal(double x);
double acoshVal(double x);
double atanhVal(double x);
double erfVal(double x);
double erfcVal(double x);
double gammaVal(double x);
double lgammaVal(double x);
double betaVal(double a, double b);

// Phase 3: Number theory, combinatorics, and hardware bit ops
int64_t gcdVal(int64_t a, int64_t b);
int64_t lcmVal(int64_t a, int64_t b);
int64_t modPowVal(int64_t base, int64_t exp, int64_t mod);
int64_t modInvVal(int64_t a, int64_t mod);
bool isPrimeVal(int64_t n);
int64_t nextPrimeVal(int64_t n);
int64_t factorialVal(int64_t n);
int64_t permVal(int64_t n, int64_t k);
int64_t combVal(int64_t n, int64_t k);
int64_t popcntVal(uint64_t x);
int64_t clzVal(uint64_t x);
int64_t ctzVal(uint64_t x);

// Phase 4: Statistics and SIMD-dispatched linear algebra
double sumVec(const std::vector<double>& v);
double meanVec(const std::vector<double>& v);
double varianceVec(const std::vector<double>& v);
double stdDevVec(const std::vector<double>& v);
double medianVec(std::vector<double> v);
double quantileVec(std::vector<double> v, double q);
double covarianceVec(const std::vector<double>& a, const std::vector<double>& b);
double correlationVec(const std::vector<double>& a, const std::vector<double>& b);

double dotVec(const std::vector<double>& a, const std::vector<double>& b);
double normVec(const std::vector<double>& a);
std::vector<double> normalizeVec(const std::vector<double>& a);
std::vector<double> crossVec3(const std::vector<double>& a, const std::vector<double>& b);
std::vector<std::vector<double>> matMul(const std::vector<std::vector<double>>& a,
                                        const std::vector<std::vector<double>>& b);
std::vector<std::vector<double>> matTranspose(const std::vector<std::vector<double>>& a);
double matDet(std::vector<std::vector<double>> a);
std::vector<double> matSolve(std::vector<std::vector<double>> a, std::vector<double> b);

// Phase 5: Numerical methods and radix-2 FFT / IFFT
struct ComplexPair {
    std::vector<double> re;
    std::vector<double> im;
};

double simpsonIntegrate(const std::vector<double>& ys, double a, double b);
double centralDiff(double fPlus, double fMinus, double h);
double brentRootFromSamples(const std::vector<double>& xs, const std::vector<double>& ys);
ComplexPair fftTransform(const std::vector<double>& re, const std::vector<double>& im, bool inverse);

} // namespace math_arsenal
} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_MATH_ARSENAL_HPP
