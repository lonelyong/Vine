#pragma once

#include "math_global.hpp"

#include <cmath>
#include <limits>
#include <type_traits>

#include "Types.hpp"

VN_MATH_NS_BEGIN

constexpr double PI         = 3.14159265358979323846;
constexpr double PI_TWO     = 6.283185307179586;       // PI * 2
constexpr double PI_HALF    = 1.57079632679489661923;  // PI / 2
constexpr double PI_QUARTER = 0.785398163397448309616; // PI / 4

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
        return !std::isnan(val) && !std::isinf(val);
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
constexpr TypeF<T> safeLengthSquared(T first, Rest... rest)
{
    // static_assert((std::is_same_v<T, Rest> && ...), "All parameters must have type T");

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
 * - For floating point types: scales by the largest component before squaring, so huge or tiny components
 *   neither overflow nor underflow the squared sum.
 * - For integer types: promoted to double first, then calculated.
 */
template <Arithmetic T, Arithmetic... Rest>
constexpr TypeF<T> safeLength(T first, Rest... rest)
{
    if constexpr (FP<T>) {
        using ft = TypeF<T>;
        const ft values[] = { static_cast<ft>(first), static_cast<ft>(rest)... };
        ft       scale    = ft(0);
        for (ft value : values) {
            if (!isFinite(value)) {
                if (std::isnan(value))
                    return value;
                return std::numeric_limits<ft>::infinity();
            }
            const ft magnitude = (value < ft(0)) ? -value : value;
            if (magnitude > scale)
                scale = magnitude;
        }
        if (scale == ft(0))
            return ft(0);
        ft sum = ft(0);
        for (ft value : values) {
            const ft scaled = value / scale;
            sum += scaled * scaled;
        }
        return scale * std::sqrt(sum);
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

    if (std::isnan(angle) || std::isinf(angle))
        return std::numeric_limits<T>::quiet_NaN();

    // Keep compile-time evaluation usable while avoiding an angle-proportional runtime loop: large finite seeds
    // (and after every refinement, values that have drifted by many turns) are reduced in O(1) via fmod.
    if (std::is_constant_evaluated()) {
        while (angle > pi) angle -= two_pi;
        while (angle < -pi) angle += two_pi;
        return angle;
    }

    // For very large angles the rounded double 2π accumulates enough phase error to change sin/cos. The C library's
    // sin/cos use high-precision argument reduction, and atan2 recovers the equivalent principal angle O(1).
    if (std::abs(angle) > T(1e6)) {
        T reduced = std::atan2(std::sin(angle), std::cos(angle));
        if (!std::isfinite(reduced))
            return std::numeric_limits<T>::quiet_NaN();
        if (reduced < -pi)
            reduced = -pi;
        else if (reduced > pi)
            reduced = pi;
        return reduced;
    }

    T reduced = std::fmod(angle, two_pi);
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

    if (std::isnan(angle) || std::isinf(angle))
        return std::numeric_limits<T>::quiet_NaN();

    if (std::is_constant_evaluated()) {
        while (angle >= two_pi) angle -= two_pi;
        while (angle < 0) angle += two_pi;
        return angle;
    }

    if (std::abs(angle) > T(1e6)) {
        T reduced = std::atan2(std::sin(angle), std::cos(angle));
        if (!std::isfinite(reduced))
            return std::numeric_limits<T>::quiet_NaN();
        if (reduced < 0)
            reduced += two_pi;
        if (reduced >= two_pi)
            reduced = T(0);
        return reduced;
    }

    T reduced = std::fmod(angle, two_pi);
    if (reduced < 0)
        reduced += two_pi;
    if (reduced >= two_pi)
        reduced = T(0);
    return reduced;
}

VN_MATH_NS_END
