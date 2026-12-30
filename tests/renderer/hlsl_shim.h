#pragma once

#include "conjure/core/types.h"

#include <cmath>
#include <concepts>

// A minimal HLSL subset for compiling shared shader files natively (docs/design/02_renderer.md 10
// "test_tonemap_reference"; tonemap.hlsli, colour.hlsli, gtao.hlsli, shadow_lookup.hlsli and volume_tint.hlsli):
// uint, float2, float3, float4, float3x3 (row-major literal order, mul(matrix, vector) as HLSL), float4x4 (indexed
// m[row][column], rows in memory order, mul(vector, matrix) as HLSL), saturate, clamp, min, max, lerp, step,
// smoothstep, abs, floor, pow, log2, sin, cos, acos, dot, cross, length and normalize. The shader file is included
// inside namespace conjure::testing::hlsl (or a namespace nested in it) by its test, so these names resolve the way
// the HLSL compiler resolves its intrinsics. Scalar operands accept double so the shader's unsuffixed literals
// compile unchanged; scalar results are float, as the shader's float arithmetic.
//
// A test wraps the #include of its shader file in CONJURE_HLSL_SOURCE_BEGIN and CONJURE_HLSL_SOURCE_END. The shader
// is written with unsuffixed literals, which are doubles in C++: the narrowing to float is the point of the shim,
// so the conversion warnings are silenced for the shader's source only, and its functions need no prototypes.

#if defined(_MSC_VER)
    #define CONJURE_HLSL_SOURCE_BEGIN __pragma(warning(push)) __pragma(warning(disable : 4244 4305))
    #define CONJURE_HLSL_SOURCE_END __pragma(warning(pop))
#elif defined(__clang__)
    #define CONJURE_HLSL_SOURCE_BEGIN                                       \
        _Pragma("clang diagnostic push")                                    \
        _Pragma("clang diagnostic ignored \"-Wconversion\"")                \
        _Pragma("clang diagnostic ignored \"-Wdouble-promotion\"")          \
        _Pragma("clang diagnostic ignored \"-Wimplicit-float-conversion\"") \
        _Pragma("clang diagnostic ignored \"-Wmissing-prototypes\"")
    #define CONJURE_HLSL_SOURCE_END _Pragma("clang diagnostic pop")
#elif defined(__GNUC__)
    #define CONJURE_HLSL_SOURCE_BEGIN                                       \
        _Pragma("GCC diagnostic push")                                      \
        _Pragma("GCC diagnostic ignored \"-Wconversion\"")                  \
        _Pragma("GCC diagnostic ignored \"-Wdouble-promotion\"")            \
        _Pragma("GCC diagnostic ignored \"-Wfloat-conversion\"")
    #define CONJURE_HLSL_SOURCE_END _Pragma("GCC diagnostic pop")
#else
    #define CONJURE_HLSL_SOURCE_BEGIN
    #define CONJURE_HLSL_SOURCE_END
#endif

namespace conjure::testing::hlsl {

    template <typename T>
    concept scalar = std::integral<T> || std::floating_point<T>;

    using uint = u32;

    struct float2 {
        float x = 0.0f;
        float y = 0.0f;

        constexpr float2() noexcept = default;

        template <scalar A, scalar B>
        constexpr float2(A a, B b) noexcept :
            x(static_cast<float>(a)),
            y(static_cast<float>(b)) {}

        template <scalar A>
        constexpr explicit float2(A all) noexcept :
            x(static_cast<float>(all)),
            y(static_cast<float>(all)) {}
    };

    struct float3 {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;

        constexpr float3() noexcept = default;

        template <scalar A, scalar B, scalar C>
        constexpr float3(A a, B b, C c) noexcept :
            x(static_cast<float>(a)),
            y(static_cast<float>(b)),
            z(static_cast<float>(c)) {}

        template <scalar A>
        constexpr explicit float3(A all) noexcept :
            x(static_cast<float>(all)),
            y(static_cast<float>(all)),
            z(static_cast<float>(all)) {}
    };

    struct float4 {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float w = 0.0f;

        constexpr float4() noexcept = default;

        template <scalar A, scalar B, scalar C, scalar D>
        constexpr float4(A a, B b, C c, D d) noexcept :
            x(static_cast<float>(a)),
            y(static_cast<float>(b)),
            z(static_cast<float>(c)),
            w(static_cast<float>(d)) {}

        template <scalar D>
        constexpr float4(const float3 &xyz, D d) noexcept :
            x(xyz.x),
            y(xyz.y),
            z(xyz.z),
            w(static_cast<float>(d)) {}

        /// <summary>
        /// HLSL vector indexing: component 0 to 3 (x, y, z, w).
        /// </summary>
        [[nodiscard]] constexpr float operator[](int index) const noexcept {
            return index == 0 ? x : (index == 1 ? y : (index == 2 ? z : w));
        }
    };

    /// <summary>
    /// Four rows as HLSL indexes them (m[row][column]). The engine's shaders read a matrix's memory row by row
    /// (common.hlsli's pack_matrix pragma, -Zpr for dxc), so row i is the i-th four floats in memory: for a glm
    /// matrix, its column i.
    /// </summary>
    struct float4x4 {
        float4 rows[4] = {};

        [[nodiscard]] constexpr const float4 &operator[](int index) const noexcept {
            return rows[index];
        }
    };

    /// <summary>
    /// Three rows, exactly the literal order of an HLSL float3x3(...) constructor.
    /// </summary>
    struct float3x3 {
        float3 rows[3] = {};

        template <scalar... Values>
            requires(sizeof...(Values) == 9)
        constexpr explicit float3x3(Values... values) noexcept {
            const float flat[9] = {static_cast<float>(values)...};
            rows[0] = float3(flat[0], flat[1], flat[2]);
            rows[1] = float3(flat[3], flat[4], flat[5]);
            rows[2] = float3(flat[6], flat[7], flat[8]);
        }
    };

    [[nodiscard]] constexpr float2 operator+(const float2 &a, const float2 &b) noexcept {
        return float2(a.x + b.x, a.y + b.y);
    }

    [[nodiscard]] constexpr float2 operator-(const float2 &a, const float2 &b) noexcept {
        return float2(a.x - b.x, a.y - b.y);
    }

    [[nodiscard]] constexpr float2 operator*(const float2 &a, const float2 &b) noexcept {
        return float2(a.x * b.x, a.y * b.y);
    }

    [[nodiscard]] constexpr float2 operator/(const float2 &a, const float2 &b) noexcept {
        return float2(a.x / b.x, a.y / b.y);
    }

    [[nodiscard]] constexpr float2 operator-(const float2 &value) noexcept {
        return float2(-value.x, -value.y);
    }

    template <scalar S>
    [[nodiscard]] constexpr float2 operator+(const float2 &a, S b) noexcept {
        const float s = static_cast<float>(b);
        return float2(a.x + s, a.y + s);
    }

    template <scalar S>
    [[nodiscard]] constexpr float2 operator*(const float2 &a, S b) noexcept {
        const float s = static_cast<float>(b);
        return float2(a.x * s, a.y * s);
    }

    template <scalar S>
    [[nodiscard]] constexpr float2 operator*(S a, const float2 &b) noexcept {
        return b * a;
    }

    template <scalar S>
    [[nodiscard]] constexpr float2 operator/(const float2 &a, S b) noexcept {
        const float s = static_cast<float>(b);
        return float2(a.x / s, a.y / s);
    }

    [[nodiscard]] constexpr float3 operator-(const float3 &value) noexcept {
        return float3(-value.x, -value.y, -value.z);
    }

    [[nodiscard]] constexpr float3 operator+(const float3 &a, const float3 &b) noexcept {
        return float3(a.x + b.x, a.y + b.y, a.z + b.z);
    }

    [[nodiscard]] constexpr float3 operator-(const float3 &a, const float3 &b) noexcept {
        return float3(a.x - b.x, a.y - b.y, a.z - b.z);
    }

    [[nodiscard]] constexpr float3 operator*(const float3 &a, const float3 &b) noexcept {
        return float3(a.x * b.x, a.y * b.y, a.z * b.z);
    }

    [[nodiscard]] constexpr float3 operator/(const float3 &a, const float3 &b) noexcept {
        return float3(a.x / b.x, a.y / b.y, a.z / b.z);
    }

    template <scalar S>
    [[nodiscard]] constexpr float3 operator+(const float3 &a, S b) noexcept {
        const float s = static_cast<float>(b);
        return float3(a.x + s, a.y + s, a.z + s);
    }

    template <scalar S>
    [[nodiscard]] constexpr float3 operator+(S a, const float3 &b) noexcept {
        return b + a;
    }

    template <scalar S>
    [[nodiscard]] constexpr float3 operator-(const float3 &a, S b) noexcept {
        const float s = static_cast<float>(b);
        return float3(a.x - s, a.y - s, a.z - s);
    }

    template <scalar S>
    [[nodiscard]] constexpr float3 operator-(S a, const float3 &b) noexcept {
        const float s = static_cast<float>(a);
        return float3(s - b.x, s - b.y, s - b.z);
    }

    template <scalar S>
    [[nodiscard]] constexpr float3 operator*(const float3 &a, S b) noexcept {
        const float s = static_cast<float>(b);
        return float3(a.x * s, a.y * s, a.z * s);
    }

    template <scalar S>
    [[nodiscard]] constexpr float3 operator*(S a, const float3 &b) noexcept {
        return b * a;
    }

    template <scalar S>
    [[nodiscard]] constexpr float3 operator/(const float3 &a, S b) noexcept {
        const float s = static_cast<float>(b);
        return float3(a.x / s, a.y / s, a.z / s);
    }

    constexpr float3 &operator+=(float3 &a, const float3 &b) noexcept {
        a = a + b;
        return a;
    }

    [[nodiscard]] constexpr float saturate(float value) noexcept {
        return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
    }

    [[nodiscard]] constexpr float3 saturate(const float3 &value) noexcept {
        return float3(saturate(value.x), saturate(value.y), saturate(value.z));
    }

    template <scalar A, scalar B>
    [[nodiscard]] constexpr float max(A a, B b) noexcept {
        const float left = static_cast<float>(a);
        const float right = static_cast<float>(b);
        return left > right ? left : right;
    }

    template <scalar S>
    [[nodiscard]] constexpr float3 max(const float3 &a, S b) noexcept {
        return float3(max(a.x, b), max(a.y, b), max(a.z, b));
    }

    [[nodiscard]] constexpr float3 max(const float3 &a, const float3 &b) noexcept {
        return float3(max(a.x, b.x), max(a.y, b.y), max(a.z, b.z));
    }

    [[nodiscard]] inline float3 pow(const float3 &base, const float3 &exponent) noexcept {
        return float3(std::pow(base.x, exponent.x), std::pow(base.y, exponent.y), std::pow(base.z, exponent.z));
    }

    template <scalar S>
    [[nodiscard]] inline float3 pow(const float3 &base, S exponent) noexcept {
        const float e = static_cast<float>(exponent);
        return float3(std::pow(base.x, e), std::pow(base.y, e), std::pow(base.z, e));
    }

    template <scalar A, scalar B>
    [[nodiscard]] inline float pow(A base, B exponent) noexcept {
        return std::pow(static_cast<float>(base), static_cast<float>(exponent));
    }

    [[nodiscard]] inline float3 log2(const float3 &value) noexcept {
        return float3(std::log2(value.x), std::log2(value.y), std::log2(value.z));
    }

    [[nodiscard]] constexpr float dot(const float3 &a, const float3 &b) noexcept {
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }

    template <scalar A, scalar B>
    [[nodiscard]] constexpr float min(A a, B b) noexcept {
        const float left = static_cast<float>(a);
        const float right = static_cast<float>(b);
        return left < right ? left : right;
    }

    template <scalar V, scalar L, scalar H>
    [[nodiscard]] constexpr float clamp(V value, L low, H high) noexcept {
        return min(max(value, low), high);
    }

    template <scalar V>
    [[nodiscard]] constexpr float3 clamp(V value, const float3 &low, const float3 &high) noexcept {
        return float3(clamp(value, low.x, high.x), clamp(value, low.y, high.y), clamp(value, low.z, high.z));
    }

    /// <summary>
    /// HLSL step(edge, value): 1 from the edge on, 0 below it.
    /// </summary>
    template <scalar E, scalar V>
    [[nodiscard]] constexpr float step(E edge, V value) noexcept {
        return static_cast<float>(value) >= static_cast<float>(edge) ? 1.0f : 0.0f;
    }

    template <scalar E>
    [[nodiscard]] constexpr float3 step(E edge, const float3 &value) noexcept {
        return float3(step(edge, value.x), step(edge, value.y), step(edge, value.z));
    }

    template <scalar V>
    [[nodiscard]] constexpr float3 step(const float3 &edge, V value) noexcept {
        return float3(step(edge.x, value), step(edge.y, value), step(edge.z, value));
    }

    template <scalar L, scalar H, scalar V>
    [[nodiscard]] constexpr float smoothstep(L low, H high, V value) noexcept {
        const float from = static_cast<float>(low);
        const float t = saturate((static_cast<float>(value) - from) / (static_cast<float>(high) - from));
        return t * t * (3.0f - 2.0f * t);
    }

    template <scalar A, scalar B, scalar T>
    [[nodiscard]] constexpr float lerp(A a, B b, T t) noexcept {
        const float from = static_cast<float>(a);
        return from + (static_cast<float>(b) - from) * static_cast<float>(t);
    }

    template <scalar S>
    [[nodiscard]] inline float abs(S value) noexcept {
        return std::fabs(static_cast<float>(value));
    }

    [[nodiscard]] inline float3 abs(const float3 &value) noexcept {
        return float3(abs(value.x), abs(value.y), abs(value.z));
    }

    template <scalar S>
    [[nodiscard]] inline float sin(S value) noexcept {
        return std::sin(static_cast<float>(value));
    }

    template <scalar S>
    [[nodiscard]] inline float cos(S value) noexcept {
        return std::cos(static_cast<float>(value));
    }

    template <scalar S>
    [[nodiscard]] inline float acos(S value) noexcept {
        return std::acos(static_cast<float>(value));
    }

    [[nodiscard]] inline float2 floor(const float2 &value) noexcept {
        return float2(std::floor(value.x), std::floor(value.y));
    }

    [[nodiscard]] constexpr float3 cross(const float3 &a, const float3 &b) noexcept {
        return float3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
    }

    [[nodiscard]] inline float length(const float3 &value) noexcept {
        return std::sqrt(dot(value, value));
    }

    [[nodiscard]] inline float3 normalize(const float3 &value) noexcept {
        return value / length(value);
    }

    /// <summary>
    /// HLSL mul(matrix, vector): each row dotted with the vector.
    /// </summary>
    [[nodiscard]] constexpr float3 mul(const float3x3 &matrix, const float3 &vector) noexcept {
        return float3(dot(matrix.rows[0], vector), dot(matrix.rows[1], vector), dot(matrix.rows[2], vector));
    }

    /// <summary>
    /// HLSL mul(vector, matrix): the vector's components weight the rows.
    /// </summary>
    [[nodiscard]] constexpr float3 mul(const float3 &vector, const float3x3 &matrix) noexcept {
        return matrix.rows[0] * vector.x + matrix.rows[1] * vector.y + matrix.rows[2] * vector.z;
    }

    /// <summary>
    /// HLSL mul(vector, matrix) for a float4x4: the vector's components weight the rows.
    /// </summary>
    [[nodiscard]] constexpr float4 mul(const float4 &vector, const float4x4 &matrix) noexcept {
        float4 result = {};
        for (int row = 0; row < 4; ++row) {
            const float weight = vector[row];
            result.x += matrix[row].x * weight;
            result.y += matrix[row].y * weight;
            result.z += matrix[row].z * weight;
            result.w += matrix[row].w * weight;
        }
        return result;
    }
}
