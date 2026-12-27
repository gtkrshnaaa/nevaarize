# Standard Library: `math`

The `math` module provides a zero-dependency, high-performance mathematical arsenal following strict IEEE-754 semantics with runtime SSE2/AVX2/AVX-512 dispatch for linear algebra kernels.

```nva
import stdlib math as m
```

## Constants

- `m.PI` / `m.Pi`: Ratio of circle circumference to diameter (`3.14159265358979323846`).
- `m.Tau`: `2 * pi` (`6.28318530717958647692`).
- `m.E`: Euler's number (`2.71828182845904523536`).
- `m.Ln2`, `m.Ln10`, `m.Sqrt2`: Standard logarithmic and root constants.
- `m.Inf`, `m.NaN`, `m.Eps`: IEEE-754 positive infinity, quiet NaN, and machine epsilon.

## Function Reference

### Elementary, Core Numerics, and IEEE-754 Predicates
- `m.Abs(x)`, `m.Sqrt(x)`, `m.Cbrt(x)`, `m.Pow(base, exponent)`, `m.Hypot(x, y)`.
- `m.Exp(x)`, `m.Exp2(x)`, `m.Expm1(x)`, `m.Log(x)`, `m.Log2(x)`, `m.Log10(x)`, `m.Log1p(x)`.
- `m.Fma(a, b, c)`: Fused multiply-add `a * b + c`.
- `m.Floor(x)`, `m.Ceil(x)`, `m.Round(x)`, `m.Trunc(x)`.
- `m.Sign(x)`, `m.Clamp(x, lo, hi)`, `m.Lerp(a, b, t)`, `m.CopySign(x, y)`.
- `m.IsNaN(x)`, `m.IsInf(x)`, `m.IsFinite(x)`: Return `bool`.
- `m.Min(a, b)`, `m.Max(a, b)`.

### Trigonometric, Hyperbolic, and Special Functions
- `m.Sin(x)`, `m.Cos(x)`, `m.Tan(x)`, `m.Asin(x)`, `m.Acos(x)`, `m.Atan(x)`, `m.Atan2(y, x)`.
- `m.Sinh(x)`, `m.Cosh(x)`, `m.Tanh(x)`, `m.Asinh(x)`, `m.Acosh(x)`, `m.Atanh(x)`.
- `m.Erf(x)`, `m.Erfc(x)`, `m.Gamma(x)`, `m.Lgamma(x)`, `m.Beta(a, b)`.

### Number Theory, Combinatorics, and Bit Ops
- `m.Gcd(a, b)`, `m.Lcm(a, b)`.
- `m.ModPow(base, exp, mod)`, `m.ModInv(a, mod)`.
- `m.IsPrime(n)` (deterministic 64-bit Miller-Rabin), `m.NextPrime(n)`.
- `m.Factorial(n)` (`0 <= n <= 20`), `m.Perm(n, k)`, `m.Comb(n, k)`.
- `m.Popcnt(x)`, `m.Clz(x)`, `m.Ctz(x)`.

### Statistics and SIMD Linear Algebra
- Statistics over numeric arrays: `m.Sum(v)`, `m.Mean(v)`, `m.Variance(v)`, `m.StdDev(v)`, `m.Median(v)`, `m.Quantile(v, q)`, `m.Covariance(a, b)`, `m.Correlation(a, b)`.
- Linear algebra (runtime SSE2/AVX2/AVX-512 dispatch): `m.Dot(a, b)`, `m.Norm(a)`, `m.Normalize(a)`, `m.Cross(a, b)`, `m.MatMul(a, b)`, `m.MatTranspose(a)`, `m.Det(a)`, `m.Solve(a, b)`.

### Numerical Methods and FFT
- `m.Integrate(ys, a, b)`: Composite Simpson quadrature over evenly spaced samples `ys` on `[a, b]`.
- `m.Diff(fPlus, fMinus, h)`: Central finite difference `(fPlus - fMinus) / (2 * h)`.
- `m.Root(xs, ys)`: Root localization across a sign-change bracket from sample arrays.
- `m.Fft(re, im)` / `m.Ifft(re, im)`: Radix-2 forward/inverse transform returning map `{"re": [...], "im": [...]}` for power-of-2 lengths.

### Randomization
- `m.Seed(seed)`: Seeds the deterministic per-thread xorshift PRNG state (`0` maps to default non-zero state).
- `m.Random()`: Uniform float in `[0.0, 1.0)`.
- `m.RandomInt(min, max)`: Inclusive integer in `[min, max]`; reversed bounds are normalized.
- `m.Sqrt(-1.0)` follows IEEE-754 semantics and returns NaN rather than silently returning `0.0`.
