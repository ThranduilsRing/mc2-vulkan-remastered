#include "vec.h"

#include <bit>
#include <cstdint>

half::half(float value)
{
    const uint32_t bits = std::bit_cast<uint32_t>(value);
    const uint32_t sign = (bits >> 16) & 0x8000u;
    const uint32_t exp = (bits >> 23) & 0xFFu;
    const uint32_t mant = bits & 0x7FFFFFu;

    if (exp == 0xFFu) {
        if (mant == 0) {
            sh = static_cast<unsigned short>(sign | 0x7C00u);
        } else {
            uint32_t payload = mant >> 13;
            if (payload == 0) {
                payload = 1;
            }
            sh = static_cast<unsigned short>(sign | 0x7C00u | payload);
        }
        return;
    }

    if (exp < 102u) {
        sh = static_cast<unsigned short>(sign);
        return;
    }

    if (exp < 113u) {
        const uint32_t full = 0x800000u | mant;
        const uint32_t shift = 126u - exp;
        const uint32_t halfway = 1u << (shift - 1u);
        const uint32_t mask = (1u << shift) - 1u;
        uint32_t rounded = full >> shift;
        if ((full & mask) >= halfway) {
            ++rounded;
        }
        if (rounded >= 0x400u) {
            sh = static_cast<unsigned short>(sign | 0x0400u | (rounded - 0x400u));
        } else {
            sh = static_cast<unsigned short>(sign | rounded);
        }
        return;
    }

    uint32_t exponent = exp - 112u;
    uint32_t truncated = mant >> 13;
    if ((mant & 0x1FFFu) >= 0x1000u) {
        ++truncated;
    }
    if (truncated == 0x400u) {
        truncated = 0;
        ++exponent;
    }
    if (exponent >= 31u) {
        sh = static_cast<unsigned short>(sign | 0x7C00u);
    } else {
        sh = static_cast<unsigned short>(sign | (exponent << 10) | truncated);
    }
}

half::operator float() const
{
    const uint32_t bits = sh;
    const uint32_t sign = (bits & 0x8000u) << 16;
    const uint32_t exp = (bits >> 10) & 0x1Fu;
    const uint32_t mant = bits & 0x3FFu;

    uint32_t result;
    if (exp == 0x1Fu) {
        result = sign | 0x7F800000u | (mant << 13);
    } else if (exp == 0) {
        if (mant == 0) {
            result = sign;
        } else {
            uint32_t top = mant;
            uint32_t k = 0;
            while (top > 1u) {
                top >>= 1;
                ++k;
            }
            result = sign | ((k + 103u) << 23) | ((mant << (23u - k)) & 0x7FFFFFu);
        }
    } else {
        result = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    return std::bit_cast<float>(result);
}

#include <cmath>
#include <limits>
#include <utility>

namespace {

double invertSquare(const float* src, float* dst, int n)
{
    double a[4][8];
    for (int r = 0; r < n; ++r) {
        for (int c = 0; c < n; ++c)
            a[r][c] = static_cast<double>(src[r * n + c]);
        for (int c = 0; c < n; ++c)
            a[r][n + c] = (r == c) ? 1.0 : 0.0;
    }

    double det = 1.0;
    for (int k = 0; k < n; ++k) {
        int pivotRow = k;
        double pivotAbs = std::abs(a[k][k]);
        for (int r = k + 1; r < n; ++r) {
            double v = std::abs(a[r][k]);
            if (v > pivotAbs) {
                pivotAbs = v;
                pivotRow = r;
            }
        }
        if (pivotAbs == 0.0) {
            for (int i = 0; i < n * n; ++i)
                dst[i] = std::numeric_limits<float>::quiet_NaN();
            return 0.0;
        }
        if (pivotRow != k) {
            for (int c = 0; c < 2 * n; ++c)
                std::swap(a[k][c], a[pivotRow][c]);
            det = -det;
        }
        double pivot = a[k][k];
        det *= pivot;
        for (int c = 0; c < 2 * n; ++c)
            a[k][c] /= pivot;
        for (int r = 0; r < n; ++r) {
            if (r == k)
                continue;
            double factor = a[r][k];
            if (factor == 0.0)
                continue;
            for (int c = 0; c < 2 * n; ++c)
                a[r][c] -= factor * a[k][c];
        }
    }

    for (int r = 0; r < n; ++r)
        for (int c = 0; c < n; ++c)
            dst[r * n + c] = static_cast<float>(a[r][n + c]);
    return det;
}

}

mat3 operator!(mat3 m)
{
    mat3 result;
    invertSquare(reinterpret_cast<const float*>(m.elem),
                 reinterpret_cast<float*>(result.elem), 3);
    return result;
}

mat4 operator!(mat4 m)
{
    mat4 result;
    invertSquare(reinterpret_cast<const float*>(m.elem),
                 reinterpret_cast<float*>(result.elem), 4);
    return result;
}

mat4 inverseMat4(mat4 m)
{
    mat4 result;
    double det = invertSquare(reinterpret_cast<const float*>(m.elem),
                              reinterpret_cast<float*>(result.elem), 4);
    if (std::abs(det) < 1e-12) {
        float* out = reinterpret_cast<float*>(result.elem);
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                out[r * 4 + c] = (r == c) ? 1.0f : 0.0f;
    }
    return result;
}

#include <cmath>

static mat3 rotation3(int axis, float angle) {
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    switch (axis) {
    case 0:
        return mat3(1.0f, 0.0f, 0.0f,
                    0.0f, c, -s,
                    0.0f, s, c);
    case 1:
        return mat3(c, 0.0f, -s,
                    0.0f, 1.0f, 0.0f,
                    s, 0.0f, c);
    default:
        return mat3(c, -s, 0.0f,
                    s, c, 0.0f,
                    0.0f, 0.0f, 1.0f);
    }
}

static mat4 rotation4(int axis, float angle) {
    const mat3 r = rotation3(axis, angle);
    return mat4(r.elem[0][0], r.elem[0][1], r.elem[0][2], 0.0f,
                r.elem[1][0], r.elem[1][1], r.elem[1][2], 0.0f,
                r.elem[2][0], r.elem[2][1], r.elem[2][2], 0.0f,
                0.0f, 0.0f, 0.0f, 1.0f);
}

mat2 identity2() {
    return mat2(1.0f, 0.0f,
                0.0f, 1.0f);
}

mat3 identity3() {
    return mat3(1.0f, 0.0f, 0.0f,
                0.0f, 1.0f, 0.0f,
                0.0f, 0.0f, 1.0f);
}

mat4 identity4() {
    return mat4(1.0f, 0.0f, 0.0f, 0.0f,
                0.0f, 1.0f, 0.0f, 0.0f,
                0.0f, 0.0f, 1.0f, 0.0f,
                0.0f, 0.0f, 0.0f, 1.0f);
}

mat2 scale2(float x, float y) {
    return mat2(x, 0.0f,
                0.0f, y);
}

mat3 scale3(float x, float y, float z) {
    return mat3(x, 0.0f, 0.0f,
                0.0f, y, 0.0f,
                0.0f, 0.0f, z);
}

mat4 scale4(float x, float y, float z) {
    return mat4(x, 0.0f, 0.0f, 0.0f,
                0.0f, y, 0.0f, 0.0f,
                0.0f, 0.0f, z, 0.0f,
                0.0f, 0.0f, 0.0f, 1.0f);
}

mat4 translate(vec3 t) {
    return mat4(1.0f, 0.0f, 0.0f, t.x,
                0.0f, 1.0f, 0.0f, t.y,
                0.0f, 0.0f, 1.0f, t.z,
                0.0f, 0.0f, 0.0f, 1.0f);
}

mat4 translate(float x, float y, float z) {
    return mat4(1.0f, 0.0f, 0.0f, x,
                0.0f, 1.0f, 0.0f, y,
                0.0f, 0.0f, 1.0f, z,
                0.0f, 0.0f, 0.0f, 1.0f);
}

mat2 rotate2(float angle) {
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    return mat2(c, -s,
                s, c);
}

mat3 rotateX3(float angle) {
    return rotation3(0, angle);
}

mat3 rotateY3(float angle) {
    return rotation3(1, angle);
}

mat3 rotateZ3(float angle) {
    return rotation3(2, angle);
}

mat4 rotateX4(float angle) {
    return rotation4(0, angle);
}

mat4 rotateY4(float angle) {
    return rotation4(1, angle);
}

mat4 rotateZ4(float angle) {
    return rotation4(2, angle);
}

mat3 rotateXY3(float x, float y) {
    return rotateX3(x) * rotateY3(y);
}

mat4 rotateXY4(float x, float y) {
    return rotateX4(x) * rotateY4(y);
}

mat3 rotateZXY3(float x, float y, float z) {
    return rotateZ3(z) * rotateX3(x) * rotateY3(y);
}

mat4 rotateZXY4(float x, float y, float z) {
    return rotateZ4(z) * rotateX4(x) * rotateY4(y);
}

#include <cmath>

mat4 orthoMatrix(float left, float right, float top, float bottom, float nearDistance, float farDistance, bool d3d)
{
    const double l = left;
    const double r = right;
    const double t = top;
    const double b = bottom;
    const double n = nearDistance;
    const double f = farDistance;
    const double sx = 2.0 / (r - l);
    const double sy = 2.0 / (t - b);
    const double tx = -(r + l) / (r - l);
    const double ty = -(t + b) / (t - b);
    if (d3d) {
        const double sz = -1.0 / (f - n);
        const double tz = -n / (f - n);
        return mat4(static_cast<float>(sx), 0.0f, 0.0f, static_cast<float>(tx),
                    0.0f, static_cast<float>(sy), 0.0f, static_cast<float>(ty),
                    0.0f, 0.0f, static_cast<float>(sz), static_cast<float>(tz),
                    0.0f, 0.0f, 0.0f, 1.0f);
    }
    const double sz = -2.0 / (f - n);
    const double tz = -(f + n) / (f - n);
    return mat4(static_cast<float>(sx), 0.0f, 0.0f, static_cast<float>(tx),
                0.0f, static_cast<float>(sy), 0.0f, static_cast<float>(ty),
                0.0f, 0.0f, static_cast<float>(sz), static_cast<float>(tz),
                0.0f, 0.0f, 0.0f, 1.0f);
}

mat4 perspectiveMatrixX(float fov, int width, int height, float nearDistance, float farDistance, bool d3d)
{
    const double n = nearDistance;
    const double f = farDistance;
    const double cot = 1.0 / std::tan(static_cast<double>(fov) * 0.5);
    const double sx = cot;
    const double sy = cot * static_cast<double>(width) / static_cast<double>(height);
    if (d3d) {
        const double a = f / (f - n);
        const double b = -(f * n) / (f - n);
        return mat4(static_cast<float>(sx), 0.0f, 0.0f, 0.0f,
                    0.0f, static_cast<float>(sy), 0.0f, 0.0f,
                    0.0f, 0.0f, static_cast<float>(a), static_cast<float>(b),
                    0.0f, 0.0f, 1.0f, 0.0f);
    }
    const double a = (f + n) / (f - n);
    const double b = -(2.0 * f * n) / (f - n);
    return mat4(static_cast<float>(sx), 0.0f, 0.0f, 0.0f,
                0.0f, static_cast<float>(sy), 0.0f, 0.0f,
                0.0f, 0.0f, static_cast<float>(a), static_cast<float>(b),
                0.0f, 0.0f, 1.0f, 0.0f);
}

mat4 perspectiveMatrixY(float fov, int width, int height, float nearDistance, float farDistance, bool d3d)
{
    const double n = nearDistance;
    const double f = farDistance;
    const double cot = 1.0 / std::tan(static_cast<double>(fov) * 0.5);
    const double sx = cot * static_cast<double>(height) / static_cast<double>(width);
    const double sy = cot;
    if (d3d) {
        const double a = f / (f - n);
        const double b = -(f * n) / (f - n);
        return mat4(static_cast<float>(sx), 0.0f, 0.0f, 0.0f,
                    0.0f, static_cast<float>(sy), 0.0f, 0.0f,
                    0.0f, 0.0f, static_cast<float>(a), static_cast<float>(b),
                    0.0f, 0.0f, 1.0f, 0.0f);
    }
    const double a = (f + n) / (f - n);
    const double b = -(2.0 * f * n) / (f - n);
    return mat4(static_cast<float>(sx), 0.0f, 0.0f, 0.0f,
                0.0f, static_cast<float>(sy), 0.0f, 0.0f,
                0.0f, 0.0f, static_cast<float>(a), static_cast<float>(b),
                0.0f, 0.0f, 1.0f, 0.0f);
}

mat4 cubemapProjectionMatrix(float nearDistance, float farDistance, bool d3d)
{
    const double n = nearDistance;
    const double f = farDistance;
    const double sx = 1.0;
    const double sy = d3d ? 1.0 : -1.0;
    if (d3d) {
        const double a = f / (f - n);
        const double b = -(f * n) / (f - n);
        return mat4(static_cast<float>(sx), 0.0f, 0.0f, 0.0f,
                    0.0f, static_cast<float>(sy), 0.0f, 0.0f,
                    0.0f, 0.0f, static_cast<float>(a), static_cast<float>(b),
                    0.0f, 0.0f, 1.0f, 0.0f);
    }
    const double a = (f + n) / (f - n);
    const double b = -(2.0 * f * n) / (f - n);
    return mat4(static_cast<float>(sx), 0.0f, 0.0f, 0.0f,
                0.0f, static_cast<float>(sy), 0.0f, 0.0f,
                0.0f, 0.0f, static_cast<float>(a), static_cast<float>(b),
                0.0f, 0.0f, 1.0f, 0.0f);
}

mat4 frustumProjMatrix(float left, float right, float bottom, float top, float nearDistance, float farDistance)
{
    const double l = left;
    const double r = right;
    const double b = bottom;
    const double t = top;
    const double n = nearDistance;
    const double f = farDistance;
    const double sx = (2.0 * n) / (r - l);
    const double sy = (2.0 * n) / (t - b);
    const double cx = (r + l) / (r - l);
    const double cy = (t + b) / (t - b);
    const double a = -(f + n) / (f - n);
    const double bz = -(2.0 * f * n) / (f - n);
    return mat4(static_cast<float>(sx), 0.0f, static_cast<float>(cx), 0.0f,
                0.0f, static_cast<float>(sy), static_cast<float>(cy), 0.0f,
                0.0f, 0.0f, static_cast<float>(a), static_cast<float>(bz),
                0.0f, 0.0f, -1.0f, 0.0f);
}

mat4 lookAt(vec3 eye, vec3 target) {
    vec3 forward = normalize(target - eye);
    vec3 right = normalize(cross(vec3(0.0f, 1.0f, 0.0f), forward));
    vec3 up = cross(forward, right);
    mat4 m = identity4();
    m.elem[0][0] = right.x;
    m.elem[0][1] = right.y;
    m.elem[0][2] = right.z;
    m.elem[0][3] = -dot(right, eye);
    m.elem[1][0] = up.x;
    m.elem[1][1] = up.y;
    m.elem[1][2] = up.z;
    m.elem[1][3] = -dot(up, eye);
    m.elem[2][0] = forward.x;
    m.elem[2][1] = forward.y;
    m.elem[2][2] = forward.z;
    m.elem[2][3] = -dot(forward, eye);
    m.elem[3][0] = 0.0f;
    m.elem[3][1] = 0.0f;
    m.elem[3][2] = 0.0f;
    m.elem[3][3] = 1.0f;
    return m;
}

mat4 pegToFarPlane(mat4 m) {
    for (int c = 0; c < 4; ++c)
        m.elem[2][c] = m.elem[3][c];
    return m;
}

mat4 shadowMatrix(vec3 normal, float offset, vec3 light) {
    vec4 plane(normal.x, normal.y, normal.z, offset);
    vec4 l(light.x, light.y, light.z, 1.0f);
    float d = dot(plane, l);
    mat4 m = identity4();
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            m.elem[r][c] = (r == c ? d : 0.0f) - l[r] * plane[c];
    return m;
}

mat4 mirrorMatrix(vec3 normal, float offset) {
    vec4 a(normal.x, normal.y, normal.z, 0.0f);
    vec4 b(normal.x, normal.y, normal.z, offset);
    mat4 m = identity4();
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            m.elem[r][c] -= 2.0f * a[r] * b[c];
    return m;
}

mat4 cubemapModelviewMatrix(unsigned int face) {
    static const float axes[6][3][3] = {
        {{0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
        {{0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}},
        {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f}},
        {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, -1.0f, 0.0f}},
        {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
        {{-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}}
    };
    unsigned int i = face < 5 ? face : 5;
    mat4 m = identity4();
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c)
            m.elem[r][c] = axes[i][r][c];
        m.elem[r][3] = 0.0f;
    }
    m.elem[3][0] = 0.0f;
    m.elem[3][1] = 0.0f;
    m.elem[3][2] = 0.0f;
    m.elem[3][3] = 1.0f;
    return m;
}
