#pragma once

#include "math_global.hpp"

#include <cmath>
#include <limits>
#include <type_traits>

#include "Types.hpp"

VN_MATH_NS_BEGIN

constexpr double PI         = 3.14159265358979323846;
constexpr double PI_TWO     = 2.0 * PI;
constexpr double PI_HALF    = PI / 2.0;
constexpr double PI_QUARTER = PI / 4.0;

constexpr double E      = 2.71828182845904523536;  // e
constexpr double LOG2E  = 1.44269504088896340736;  // log2(e)
constexpr double LOG10E = 0.434294481903251827651; // log10(e)
constexpr double LN2    = 0.693147180559945309417; // ln(2)
constexpr double LN10   = 2.30258509299404568402;  // ln(10)

constexpr float  EPSF = 1e-6f;
constexpr double EPSD = 1e-8;

template <typename S>
constexpr S EPS()
{
    return S(0);
}

template <>
constexpr float EPS<float>()
{
    return EPSF;
}

template <>
constexpr double EPS<double>()
{
    return EPSD;
}

constexpr double RAD_TO_DEG = 180.0 / PI;
constexpr double DEG_TO_RAD = PI / 180.0;

/*
 * Common cases that produce NaN (Not a Number):
 * 1. 0.0 / 0.0: undefined division result
 * 2. Inf / Inf: division of infinities has no defined result
 * 3. Inf - Inf: subtraction of infinities produces an undefined result
 * 4. sqrt(negative number): no real-valued result exists
 * 5. asin/acos input outside the range [-1, 1]
 * 6. NaN propagation: operations involving NaN usually result in NaN
 * 7. Floating-point errors may cause acos/asin input to slightly exceed the valid range; clamp the value before use
 */

/**
 * @brief Check whether a scalar value is finite.
 *
 * - Floating point: false for NaN and ±Inf.
 * - Integral: always true.
 *
 * @param val Scalar value to inspect.
 * @return True when the value contains no NaN or infinity.
 */
template <Real T>
constexpr bool isFinite(T val)
{
    if constexpr (FP<T>) {
        // std::isnan / std::isinf become constexpr with P0533 (C++23) and are not usable in constant
        // evaluation in this C++20 build (MSVC gates them on C++23). Compare against the finite range instead:
        // NaN fails both comparisons and ±Inf exceeds it, which keeps constant evaluation portable.
        constexpr T max = std::numeric_limits<T>::max();
        return val >= -max && val <= max;
    }
    else {
        (void)val;
        return true;
    }
}

/**
 * @brief Check whether two values are equal within an absolute tolerance.
 *
 * @details
 * - The comparison is inclusive: a difference exactly equal to @p eps counts as equal.
 * - For floating point, NaN and ±Inf inputs are never equal. An infinite @p eps makes every finite pair equal;
 *   a NaN @p eps reduces the answer to exact equality.
 * - @p eps is treated as a magnitude; negative tolerances use their absolute value.
 * - Integral subtraction uses an unsigned magnitude so opposite-sign operands cannot overflow.
 *
 * @param a First value.
 * @param b Second value.
 * @param eps Absolute tolerance.
 * @return True when the two values differ by no more than @p eps.
 */
template <Real T>
constexpr bool isEqual(T a, T b, T eps)
{
    if constexpr (FP<T>) {
        if (std::isnan(a) || std::isnan(b) || std::isinf(a) || std::isinf(b))
            return false;
        if (std::isinf(eps))
            return true;
        if (std::isnan(eps))
            return a == b;

        eps = std::abs(eps);
        return (a >= b) ? (a - b <= eps) : (b - a <= eps);
    }
    else {
        using U = std::make_unsigned_t<T>;
        const U tolerance = (std::is_signed_v<T> && eps < T(0)) ? U(0) - static_cast<U>(eps) : static_cast<U>(eps);

        if (a >= b)
            return static_cast<U>(a) - static_cast<U>(b) <= tolerance;
        return static_cast<U>(b) - static_cast<U>(a) <= tolerance;
    }
}

/**
 * @brief Check whether a value is zero within an absolute tolerance.
 *
 * Same floating-point edge rules and tolerance boundary as isEqual(val, 0, eps).
 *
 * @param val Value to inspect.
 * @param eps Absolute tolerance.
 * @return True when @p val is within @p eps of zero.
 */
template <Real T>
constexpr bool isZero(T val, T eps)
{
    return isEqual(val, T(0), eps);
}

/**
 * @brief Safe multiplication.
 *
 * - For floating point types: normal multiplication.
 * - For integer types: promoted to double first, then multiplied.
 */
template <Real T>
constexpr TypeF<T> safeMultiply(T first, T second)
{
    if constexpr (FP<T>) {
        return first * second;
    }
    else {
        using ft = TypeF<T>;

        return static_cast<ft>(first) * static_cast<ft>(second);
    }
}

/**
 * @brief Safe calculation of vector length squared.
 *
 * - For floating point types: normal calculation.
 * - For integer types: promoted to double first, then calculated.
 */
template <Arithmetic T, Arithmetic... Rest>
    requires((std::is_same_v<T, Rest> && ...))
constexpr TypeF<T> safeLengthSquared(T first, Rest... rest)
{
    if constexpr (FP<T>) {
        return first * first + (... + (rest * rest));
    }
    else {
        using ft = TypeF<T>;
        auto sum = static_cast<ft>(first) * static_cast<ft>(first);
        ((sum += static_cast<ft>(rest) * static_cast<ft>(rest)), ...);
        return sum;
    }
}

/**
 * @brief Safe calculation of vector length.
 *
 * - For floating point types: sums squares directly when that is finite and normal; otherwise scales by the
 *   largest component so huge or tiny components neither overflow nor underflow the squared sum.
 * - A non-finite component returns quiet NaN when any component is NaN, and infinity otherwise, regardless of
 *   component order.
 * - For integer types: promoted to double first, then calculated.
 */
template <Arithmetic T, Arithmetic... Rest>
    requires((std::is_same_v<T, Rest> && ...))
constexpr TypeF<T> safeLength(T first, Rest... rest)
{
    if constexpr (FP<T>) {
        using ft = TypeF<T>;
        const ft values[] = { static_cast<ft>(first), static_cast<ft>(rest)... };

        ft sum = ft(0);
        for (ft value : values)
            sum += value * value;
        if (math::isFinite(sum) && sum >= std::numeric_limits<ft>::min())
            return std::sqrt(sum);

        ft   scale   = ft(0);
        bool has_inf = false;
        for (ft value : values) {
            if (std::isnan(value))
                return std::numeric_limits<ft>::quiet_NaN();
            if (std::isinf(value)) {
                has_inf = true;
                continue;
            }
            const ft magnitude = (value < ft(0)) ? -value : value;
            if (magnitude > scale)
                scale = magnitude;
        }
        if (has_inf)
            return std::numeric_limits<ft>::infinity();
        if (scale == ft(0))
            return ft(0);

        ft scaled_sum = ft(0);
        for (ft value : values) {
            const ft scaled = value / scale;
            scaled_sum += scaled * scaled;
        }
        return scale * std::sqrt(scaled_sum);
    }
    else {
        return std::sqrt(safeLengthSquared(first, rest...));
    }
}

/**
 * @brief Arithmetic addition.
 *
 * - For boolean type: `+` treated as logical OR.
 * - For other types: normal addition.
 */
template <Arithmetic T>
constexpr T arithmeticAdd(T left, T right)
{
    if constexpr (std::is_same_v<T, bool>) {
        return left || right;
    }
    else {
        return left + right;
    }
}

/**
 * @brief Arithmetic subtraction.
 *
 * - For boolean type: `-` treated as left AND (NOT right).
 * - For other types: normal subtraction.
 */
template <Arithmetic T>
constexpr T arithmeticSub(T left, T right)
{
    if constexpr (std::is_same_v<T, bool>) {
        return left && !right;
    }
    else {
        return left - right;
    }
}

/**
 * @brief Arithmetic multiplication.
 *
 * - For boolean type: `*` treated as logical AND.
 * - For other types: normal multiplication.
 */
template <Arithmetic T>
constexpr T arithmeticMultiply(T left, T right)
{
    if constexpr (std::is_same_v<T, bool>) {
        return left && right;
    }
    else {
        return left * right;
    }
}

/**
 * @brief Arithmetic division.
 *
 * - For boolean type: `/` treated as logical AND.
 * - For other types: normal division.
 */
template <Arithmetic T>
constexpr T arithmeticDivision(T left, T right)
{
    if constexpr (std::is_same_v<T, bool>) {
        return left && right;
    }
    else {
        return left / right;
    }
}

/**
 * @brief Arithmetic negation.
 *
 * - For boolean type: `-` treated as logical NOT.
 * - For other types: normal negation.
 */
template <Arithmetic T>
constexpr T arithmeticNagate(T left)
{
    if constexpr (std::is_same_v<T, bool>) {
        return !left;
    }
    else {
        return -left;
    }
}

/**
 * @brief Normalize an angle to [-π, π].
 *
 * Non-finite input returns quiet NaN, including during constant evaluation.
 */
template <FP T>
constexpr T normalizeAngle(T angle)
{
    constexpr T pi     = static_cast<T>(PI);
    constexpr T two_pi = static_cast<T>(PI_TWO);

    if (!math::isFinite(angle))
        return std::numeric_limits<T>::quiet_NaN();

    if (angle >= -pi && angle <= pi)
        return angle;

    // Keep compile-time evaluation usable while avoiding an angle-proportional runtime loop.
    if (std::is_constant_evaluated()) {
        while (angle > pi)
            angle -= two_pi;
        while (angle < -pi)
            angle += two_pi;
        return angle;
    }

    // A T-precision 2π constant accumulates roughly |angle| * epsilon phase error in fmod. Reduce in double
    // for float so the remainder keeps float precision across the useful range; once that bound could exceed
    // EPS<T>(), use the library's high-precision sin/cos argument reduction instead.
    using reduce_t                     = std::conditional_t<std::is_same_v<T, float>, double, T>;
    constexpr reduce_t kMaxModuloAngle = static_cast<reduce_t>(EPS<T>()) / std::numeric_limits<reduce_t>::epsilon();
    constexpr reduce_t wide_two_pi     = static_cast<reduce_t>(PI_TWO);

    const reduce_t wide_angle = static_cast<reduce_t>(angle);
    if (std::abs(wide_angle) > kMaxModuloAngle) {
        T reduced = std::atan2(std::sin(angle), std::cos(angle));
        if (!math::isFinite(reduced))
            return std::numeric_limits<T>::quiet_NaN();
        if (reduced < -pi)
            reduced = -pi;
        else if (reduced > pi)
            reduced = pi;
        return reduced;
    }

    T reduced = static_cast<T>(std::fmod(wide_angle, wide_two_pi));
    if (reduced > pi)
        reduced -= two_pi;
    else if (reduced < -pi)
        reduced += two_pi;
    return reduced;
}

/**
 * @brief Normalize an angle to [0, 2π).
 *
 * Non-finite input returns quiet NaN, including during constant evaluation.
 */
template <FP T>
constexpr T normalizeAnglePositive(T angle)
{
    constexpr T two_pi = static_cast<T>(PI_TWO);

    if (!math::isFinite(angle))
        return std::numeric_limits<T>::quiet_NaN();
    if (angle > T(0) && angle < two_pi)
        return angle;

    T reduced = normalizeAngle(angle);
    if (reduced < T(0))
        reduced += two_pi;
    if (reduced >= two_pi || reduced == T(0))
        reduced = T(0);
    return reduced;
}

VN_MATH_NS_END
