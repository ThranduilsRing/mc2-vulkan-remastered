#pragma once
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <type_traits>
#include <concepts>

#undef min
#undef max



struct vec2 {
    float x = 0.0f, y = 0.0f;

    vec2() : x(0.0f), y(0.0f) {}
    vec2(float v) : x(v), y(v) {}
    vec2(float x_, float y_) : x(x_), y(y_) {}

    float& operator[](int i) { return i == 0 ? x : y; }
    const float& operator[](int i) const { return i == 0 ? x : y; }
};

struct vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;

    vec3() : x(0.0f), y(0.0f), z(0.0f) {}
    vec3(float v) : x(v), y(v), z(v) {}
    vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    vec3(const vec2& v, float z_) : x(v.x), y(v.y), z(z_) {}

    float& operator[](int i) { return i == 0 ? x : (i == 1 ? y : z); }
    const float& operator[](int i) const { return i == 0 ? x : (i == 1 ? y : z); }
};

struct vec4 {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;

    vec4() : x(0.0f), y(0.0f), z(0.0f), w(0.0f) {}
    vec4(float v) : x(v), y(v), z(v), w(v) {}
    vec4(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {}
    vec4(const vec2& a, float z_, float w_) : x(a.x), y(a.y), z(z_), w(w_) {}
    vec4(const vec2& a, const vec2& b) : x(a.x), y(a.y), z(b.x), w(b.y) {}
    vec4(const vec3& v, float w_ = 0.0f) : x(v.x), y(v.y), z(v.z), w(w_) {}

    vec3 xyz() const { return vec3(x, y, z); }
    vec3 xzy() const { return vec3(x, z, y); }
    vec3 zyx() const { return vec3(z, y, x); }
    vec4 zxyw() const { return vec4(z, x, y, w); }

    float& operator[](int i) { return i == 0 ? x : i == 1 ? y : i == 2 ? z : w; }
    const float& operator[](int i) const { return i == 0 ? x : i == 1 ? y : i == 2 ? z : w; }
    operator const float*() const { return reinterpret_cast<const float*>(this); }
};

struct ivec4 {
    int x, y, z, w;

    ivec4(int v) : x(v), y(v), z(v), w(v) {}

    operator const int*() const { return reinterpret_cast<const int*>(this); }
};

struct half {
    std::uint16_t sh;

    half() = default;
    half(float f);
    [[nodiscard]] operator float() const;
};

static_assert(sizeof(vec2) == sizeof(float) * 2 && alignof(vec2) == alignof(float));
static_assert(sizeof(vec3) == sizeof(float) * 3 && alignof(vec3) == alignof(float));
static_assert(sizeof(vec4) == sizeof(float) * 4 && alignof(vec4) == alignof(float));
static_assert(sizeof(ivec4) == sizeof(int) * 4 && alignof(ivec4) == alignof(int));

template <class V>
concept FloatVector = std::same_as<V, vec2> || std::same_as<V, vec3> || std::same_as<V, vec4>;

template <FloatVector V>
inline bool operator==(const V& a, const V& b) {
    constexpr int n = static_cast<int>(sizeof(V) / sizeof(float));
    for (int i = 0; i < n; ++i) {
        if (a[i] != b[i]) return false;
    }
    return true;
}

template <FloatVector V>
inline bool operator!=(const V& a, const V& b) {
    return !(a == b);
}

template <FloatVector V>
inline V operator-(const V& a) {
    constexpr int n = static_cast<int>(sizeof(V) / sizeof(float));
    V r;
    for (int i = 0; i < n; ++i) r[i] = -a[i];
    return r;
}

template <FloatVector V>
inline V& operator+=(V& a, const V& b) {
    constexpr int n = static_cast<int>(sizeof(V) / sizeof(float));
    for (int i = 0; i < n; ++i) a[i] += b[i];
    return a;
}

template <FloatVector V>
inline V& operator-=(V& a, const V& b) {
    constexpr int n = static_cast<int>(sizeof(V) / sizeof(float));
    for (int i = 0; i < n; ++i) a[i] -= b[i];
    return a;
}

template <FloatVector V>
inline V& operator*=(V& a, const V& b) {
    constexpr int n = static_cast<int>(sizeof(V) / sizeof(float));
    for (int i = 0; i < n; ++i) a[i] *= b[i];
    return a;
}

template <FloatVector V>
inline V& operator/=(V& a, const V& b) {
    constexpr int n = static_cast<int>(sizeof(V) / sizeof(float));
    for (int i = 0; i < n; ++i) a[i] /= b[i];
    return a;
}

inline vec2& operator*=(vec2& a, float s) { a.x *= s; a.y *= s; return a; }
inline vec3& operator*=(vec3& a, float s) { a.x *= s; a.y *= s; a.z *= s; return a; }
inline vec4& operator*=(vec4& a, float s) { a.x *= s; a.y *= s; a.z *= s; a.w *= s; return a; }

inline vec2& operator/=(vec2& a, float s) { a.x /= s; a.y /= s; return a; }
inline vec3& operator/=(vec3& a, float s) { a.x /= s; a.y /= s; a.z /= s; return a; }
inline vec4& operator/=(vec4& a, float s) { a.x /= s; a.y /= s; a.z /= s; a.w /= s; return a; }

template <FloatVector V>
inline V operator+(const V& a, const V& b) {
    V r = a;
    r += b;
    return r;
}

template <FloatVector V>
inline V operator-(const V& a, const V& b) {
    V r = a;
    r -= b;
    return r;
}

template <FloatVector V>
inline V operator*(const V& a, const V& b) {
    V r = a;
    r *= b;
    return r;
}

template <FloatVector V>
inline V operator/(const V& a, const V& b) {
    V r = a;
    r /= b;
    return r;
}

inline vec2 operator+(const vec2& a, float s) { return vec2(a.x + s, a.y + s); }
inline vec3 operator+(const vec3& a, float s) { return vec3(a.x + s, a.y + s, a.z + s); }
inline vec4 operator+(const vec4& a, float s) { return vec4(a.x + s, a.y + s, a.z + s, a.w + s); }

inline vec2 operator-(const vec2& a, float s) { return vec2(a.x - s, a.y - s); }
inline vec3 operator-(const vec3& a, float s) { return vec3(a.x - s, a.y - s, a.z - s); }
inline vec4 operator-(const vec4& a, float s) { return vec4(a.x - s, a.y - s, a.z - s, a.w - s); }

inline vec2 operator*(const vec2& a, float s) { return vec2(a.x * s, a.y * s); }
inline vec3 operator*(const vec3& a, float s) { return vec3(a.x * s, a.y * s, a.z * s); }
inline vec4 operator*(const vec4& a, float s) { return vec4(a.x * s, a.y * s, a.z * s, a.w * s); }

inline vec2 operator/(const vec2& a, float s) { return vec2(a.x / s, a.y / s); }
inline vec3 operator/(const vec3& a, float s) { return vec3(a.x / s, a.y / s, a.z / s); }
inline vec4 operator/(const vec4& a, float s) { return vec4(a.x / s, a.y / s, a.z / s, a.w / s); }

inline vec2 operator*(float s, const vec2& a) { return a * s; }
inline vec3 operator*(float s, const vec3& a) { return a * s; }
inline vec4 operator*(float s, const vec4& a) { return a * s; }

template <FloatVector V>
inline float dot(const V& a, const V& b)
{
    float sum = 0.0f;
    const int n = static_cast<int>(sizeof(V) / sizeof(float));
    for (int i = 0; i < n; ++i)
        sum += a[i] * b[i];
    return sum;
}

template <FloatVector V>
inline float lengthSqr(const V& v)
{
    return dot(v, v);
}

template <FloatVector V>
inline float length(const V& v)
{
    return std::sqrt(lengthSqr(v));
}

template <FloatVector V>
inline V normalize(const V& v)
{
    return v * (1.0f / length(v));
}

inline vec3 cross(const vec3& a, const vec3& b)
{
    return vec3(
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x);
}

inline float vec_lerp(float a, float b, float t)
{
    return a * (1.0f - t) + b * t;
}

template <FloatVector V>
inline V lerp(const V& a, const V& b, float t)
{
    V result;
    const int n = static_cast<int>(sizeof(V) / sizeof(float));
    for (int i = 0; i < n; ++i)
        result[i] = vec_lerp(a[i], b[i], t);
    return result;
}

inline int min(int a, int b)
{
    return a < b ? a : b;
}

inline float min(float a, float b)
{
    return a < b ? a : b;
}

template <FloatVector V>
inline V min(const V& a, const V& b)
{
    V result;
    const int n = static_cast<int>(sizeof(V) / sizeof(float));
    for (int i = 0; i < n; ++i)
        result[i] = min(a[i], b[i]);
    return result;
}

inline int max(int a, int b)
{
    return a > b ? a : b;
}

inline float max(float a, float b)
{
    return a > b ? a : b;
}

template <FloatVector V>
inline V max(const V& a, const V& b)
{
    V result;
    const int n = static_cast<int>(sizeof(V) / sizeof(float));
    for (int i = 0; i < n; ++i)
        result[i] = max(a[i], b[i]);
    return result;
}

inline float clamp(float value, float lower, float upper)
{
    return max(min(value, upper), lower);
}

template <FloatVector V>
inline V clamp(const V& v, float lower, float upper)
{
    V result;
    const int n = static_cast<int>(sizeof(V) / sizeof(float));
    for (int i = 0; i < n; ++i)
        result[i] = clamp(v[i], lower, upper);
    return result;
}

inline float sCurve(float t)
{
    return t * t * (3.0f - 2.0f * t);
}

inline float smoothstep(float lower, float upper, float sample)
{
    const float t = (sample - lower) / (upper - lower);
    return sCurve(std::clamp(t, 0.0f, 1.0f));
}

inline int signP(int v)
{
    return v < 0 ? -1 : 1;
}

inline int signN(int v)
{
    return v > 0 ? 1 : -1;
}

inline int sign(int v)
{
    return v > 0 ? 1 : (v < 0 ? -1 : 0);
}

inline float sign(float v)
{
    return v >= 0.0f ? 1.0f : -1.0f;
}

template <FloatVector V>
inline V sign(const V& v)
{
    V result;
    const int n = static_cast<int>(sizeof(V) / sizeof(float));
    for (int i = 0; i < n; ++i)
        result[i] = sign(v[i]);
    return result;
}

inline vec3 rgbeToRGB(const unsigned char* rgbe)
{
    if (rgbe[3] == 0)
        return vec3(0.0f);
    const float scale = std::pow(2.0f, static_cast<float>(static_cast<int>(rgbe[3]) - 136));
    return vec3(
        static_cast<float>(rgbe[0]) * scale,
        static_cast<float>(rgbe[1]) * scale,
        static_cast<float>(rgbe[2]) * scale);
}

inline unsigned int toRGBA(const vec4& c)
{
    auto byte = [](float v) -> unsigned int
    {
        if (!(v > 0.0f))
            return 0;
        if (v >= 1.0f)
            return 255;
        return static_cast<unsigned int>(v * 255.0f);
    };
    return byte(c.x) | (byte(c.y) << 8) | (byte(c.z) << 16) | (byte(c.w) << 24);
}

inline unsigned int toBGRA(const vec4& c)
{
    auto byte = [](float v) -> unsigned int
    {
        if (!(v > 0.0f))
            return 0;
        if (v >= 1.0f)
            return 255;
        return static_cast<unsigned int>(v * 255.0f);
    };
    return byte(c.z) | (byte(c.y) << 8) | (byte(c.x) << 16) | (byte(c.w) << 24);
}

template <int N>
requires (N == 2 || N == 3 || N == 4)
class Mat {
public:
    using Vec = std::conditional_t<N == 2, vec2,
                std::conditional_t<N == 3, vec3, vec4>>;

    Vec elem[N];

    Mat() {
        for (int i = 0; i < N; ++i)
            for (int j = 0; j < N; ++j)
                elem[i][j] = 0.0f;
    }

    template <typename... F>
    requires (sizeof...(F) == N * N) && (std::convertible_to<F, float> && ...)
    Mat(F... values) {
        float v[N * N] = { static_cast<float>(values)... };
        for (int i = 0; i < N; ++i)
            for (int j = 0; j < N; ++j)
                elem[i][j] = v[i * N + j];
    }

    Mat(const vec4& r0, const vec4& r1, const vec4& r2, const vec4& r3)
        requires (N == 4) {
        const vec4 rows[4] = { r0, r1, r2, r3 };
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                elem[i][j] = rows[i][j];
    }

    operator const float*() const { return &elem[0][0]; }

    Vec& getRow(int index) {
        return elem[index];
    }

    const Vec& getRow(int index) const {
        return elem[index];
    }

    void setRow(int index, const Vec& row) {
        for (int j = 0; j < N; ++j)
            elem[index][j] = row[j];
    }

    float getElem(int column, int row) const {
        return elem[row][column];
    }

    void setElem(int column, int row, float value) {
        elem[row][column] = value;
    }

    vec3 getRightVec() const requires (N == 4) {
        return vec3(elem[0][0], elem[0][1], elem[0][2]);
    }

    vec3 getUpVec() const requires (N == 4) {
        return vec3(elem[1][0], elem[1][1], elem[1][2]);
    }

    vec3 getForwardVec() const requires (N == 4) {
        return vec3(elem[2][0], elem[2][1], elem[2][2]);
    }

    vec3 getTranslation() const requires (N == 4) {
        return vec3(elem[0][3], elem[1][3], elem[2][3]);
    }

    void setTranslation(vec3 t) requires (N == 4) {
        elem[0][3] = t.x;
        elem[1][3] = t.y;
        elem[2][3] = t.z;
    }

    vec4 getCol0() const requires (N == 4) {
        return vec4(elem[0][0], elem[1][0], elem[2][0], elem[3][0]);
    }

    vec4 getCol1() const requires (N == 4) {
        return vec4(elem[0][1], elem[1][1], elem[2][1], elem[3][1]);
    }

    vec4 getCol2() const requires (N == 4) {
        return vec4(elem[0][2], elem[1][2], elem[2][2], elem[3][2]);
    }

    vec4 getCol3() const requires (N == 4) {
        return vec4(elem[0][3], elem[1][3], elem[2][3], elem[3][3]);
    }

    void setCol0(vec4 v) requires (N == 4) {
        elem[0][0] = v.x;
        elem[1][0] = v.y;
        elem[2][0] = v.z;
        elem[3][0] = v.w;
    }

    void setCol1(vec4 v) requires (N == 4) {
        elem[0][1] = v.x;
        elem[1][1] = v.y;
        elem[2][1] = v.z;
        elem[3][1] = v.w;
    }

    void setCol2(vec4 v) requires (N == 4) {
        elem[0][2] = v.x;
        elem[1][2] = v.y;
        elem[2][2] = v.z;
        elem[3][2] = v.w;
    }

    void setCol3(vec4 v) requires (N == 4) {
        elem[0][3] = v.x;
        elem[1][3] = v.y;
        elem[2][3] = v.z;
        elem[3][3] = v.w;
    }

    static Mat<4> identity() requires (N == 4) {
        Mat<4> m;
        m.elem[0][0] = 1.0f;
        m.elem[1][1] = 1.0f;
        m.elem[2][2] = 1.0f;
        m.elem[3][3] = 1.0f;
        return m;
    }

    static Mat<4> translation(vec3 t) requires (N == 4) {
        Mat<4> m = identity();
        m.elem[0][3] = t.x;
        m.elem[1][3] = t.y;
        m.elem[2][3] = t.z;
        return m;
    }

    static Mat<4> scale(vec3 s) requires (N == 4) {
        Mat<4> m = identity();
        m.elem[0][0] = s.x;
        m.elem[1][1] = s.y;
        m.elem[2][2] = s.z;
        return m;
    }

    static Mat<4> rotationX(float radians) requires (N == 4) {
        float c = std::cos(radians);
        float s = std::sin(radians);
        Mat<4> m = identity();
        m.elem[1][1] = c;
        m.elem[1][2] = -s;
        m.elem[2][1] = s;
        m.elem[2][2] = c;
        return m;
    }

    static Mat<4> rotationY(float radians) requires (N == 4) {
        float c = std::cos(radians);
        float s = std::sin(radians);
        Mat<4> m = identity();
        m.elem[0][0] = c;
        m.elem[0][2] = -s;
        m.elem[2][0] = s;
        m.elem[2][2] = c;
        return m;
    }

    static Mat<4> rotationZ(float radians) requires (N == 4) {
        float c = std::cos(radians);
        float s = std::sin(radians);
        Mat<4> m = identity();
        m.elem[0][0] = c;
        m.elem[0][1] = -s;
        m.elem[1][0] = s;
        m.elem[1][1] = c;
        return m;
    }

    void translate(vec3 t) requires (N == 4) {
        for (int i = 0; i < 4; ++i)
            elem[i][3] += elem[i][0] * t.x + elem[i][1] * t.y + elem[i][2] * t.z;
    }
};

using mat2 = Mat<2>;
using mat3 = Mat<3>;
using mat4 = Mat<4>;

template <int N>
requires (N == 2 || N == 3 || N == 4)
inline Mat<N> operator+(const Mat<N>& a, const Mat<N>& b) {
    Mat<N> r;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j)
            r.elem[i][j] = a.elem[i][j] + b.elem[i][j];
    return r;
}

template <int N>
requires (N == 2 || N == 3 || N == 4)
inline Mat<N> operator-(const Mat<N>& a, const Mat<N>& b) {
    Mat<N> r;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j)
            r.elem[i][j] = a.elem[i][j] - b.elem[i][j];
    return r;
}

template <int N>
requires (N == 2 || N == 3 || N == 4)
inline Mat<N> operator-(const Mat<N>& a) {
    Mat<N> r;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j)
            r.elem[i][j] = -a.elem[i][j];
    return r;
}

template <int N>
requires (N == 2 || N == 3 || N == 4)
inline Mat<N> operator*(const Mat<N>& a, float s) {
    Mat<N> r;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j)
            r.elem[i][j] = a.elem[i][j] * s;
    return r;
}

template <int N>
requires (N == 2 || N == 3 || N == 4)
inline Mat<N> operator*(const Mat<N>& a, const Mat<N>& b) {
    Mat<N> r;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j) {
            float sum = 0.0f;
            for (int k = 0; k < N; ++k)
                sum += a.elem[i][k] * b.elem[k][j];
            r.elem[i][j] = sum;
        }
    return r;
}

template <int N>
requires (N == 2 || N == 3 || N == 4)
inline typename Mat<N>::Vec operator*(const Mat<N>& a, const typename Mat<N>::Vec& v) {
    typename Mat<N>::Vec r;
    for (int i = 0; i < N; ++i) {
        float sum = 0.0f;
        for (int j = 0; j < N; ++j)
            sum += a.elem[i][j] * v[j];
        r[i] = sum;
    }
    return r;
}

template <int N>
requires (N == 2 || N == 3 || N == 4)
inline Mat<N> transpose(const Mat<N>& m) {
    Mat<N> r;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j)
            r.elem[i][j] = m.elem[j][i];
    return r;
}

auto identity2() -> mat2;
auto identity3() -> mat3;
auto identity4() -> mat4;
auto scale2(float x, float y) -> mat2;
auto scale3(float x, float y, float z) -> mat3;
auto scale4(float x, float y, float z) -> mat4;
auto translate(vec3 offset) -> mat4;
auto translate(float x, float y, float z) -> mat4;
auto rotate2(float angle) -> mat2;
auto rotateX3(float angle) -> mat3;
auto rotateY3(float angle) -> mat3;
auto rotateZ3(float angle) -> mat3;
auto rotateX4(float angle) -> mat4;
auto rotateY4(float angle) -> mat4;
auto rotateZ4(float angle) -> mat4;
auto rotateXY3(float x, float y) -> mat3;
auto rotateXY4(float x, float y) -> mat4;
auto rotateZXY3(float x, float y, float z) -> mat3;
auto rotateZXY4(float x, float y, float z) -> mat4;
auto operator!(mat3 value) -> mat3;
auto operator!(mat4 value) -> mat4;
auto inverseMat4(mat4 matrix) -> mat4;
auto pegToFarPlane(mat4 matrix) -> mat4;
auto orthoMatrix(float left, float right, float top, float bottom, float nearDistance, float farDistance, bool D3D) -> mat4;
auto perspectiveMatrixX(float FOV, int width, int height, float nearDistance, float farDistance, bool D3D) -> mat4;
auto perspectiveMatrixY(float FOV, int width, int height, float nearDistance, float farDistance, bool D3D) -> mat4;
auto frustumProjMatrix(float left, float right, float bottom, float top, float nearDistance, float farDistance) -> mat4;
auto cubemapProjectionMatrix(float nearDistance, float farDistance, bool D3D) -> mat4;
auto cubemapModelviewMatrix(unsigned int face) -> mat4;
auto lookAt(vec3 eye, vec3 target) -> mat4;
auto shadowMatrix(vec3 planeNormal, float planeOffset, vec3 lightPosition) -> mat4;
auto mirrorMatrix(vec3 normal, float distance) -> mat4;
