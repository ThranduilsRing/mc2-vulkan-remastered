#include "vec.h"
#include <bit>
#include <cstdint>
// binary16 <-> binary32. Float to half rounds to nearest with ties away from
// zero (the magnitude is rounded up when the dropped bits are >= half), keeps
// the sign of zero and of NaN, and overflows to infinity.
half::half(float x)
{
    const uint32_t bits = std::bit_cast<uint32_t>(x);
    const uint32_t sign = (bits >> 16) & 0x8000u;
    const uint32_t mag  = bits & 0x7FFFFFFFu;

    if (mag >= 0x7F800000u){
        // Inf or NaN. A NaN keeps the top of its payload and never collapses to Inf.
        uint32_t payload = (mag & 0x007FFFFFu) >> 13;
        if ((mag & 0x007FFFFFu) != 0 && payload == 0) payload = 1;
        sh = static_cast<unsigned short>(sign | 0x7C00u | payload);
        return;
    }
    // Finite input: rebias the exponent and split off the mantissa.
    const int exp = static_cast<int>(mag >> 23) - 112;  // rebias 127 -> 15
    const uint32_t frac = mag & 0x007FFFFFu;

    if (exp <= 0){
        // Subnormal half (or underflow to zero): shift the implicit-one mantissa down.
        if (exp < -10){
            sh = static_cast<unsigned short>(sign);
            return;
        }
        const uint32_t full = frac | 0x00800000u;
        const uint32_t shifted = (full >> (1 - exp)) + 0x1000u;
        sh = static_cast<unsigned short>(sign | (shifted >> 13));
        return;
    }
    // Normal range: add half an ulp of the target, then let a mantissa carry bump the exponent.
    uint32_t rounded = ((static_cast<uint32_t>(exp) << 23) | frac) + 0x1000u;
    const uint32_t hexp = rounded >> 23;
    if (hexp >= 31){
        sh = static_cast<unsigned short>(sign | 0x7C00u);
        return;
    }
    sh = static_cast<unsigned short>(sign | (hexp << 10) | ((rounded & 0x007FFFFFu) >> 13));
}  // half
half::operator float () const
{
    const uint32_t sign = static_cast<uint32_t>(sh & 0x8000u) << 16;
    uint32_t exp = (sh >> 10) & 0x1Fu;
    uint32_t frac = sh & 0x03FFu;
    if (exp == 31){
        return std::bit_cast<float>(sign | 0x7F800000u | (frac << 13));
    }
    if (exp == 0){
        if (frac == 0) return std::bit_cast<float>(sign);
        // Subnormal: renormalise so the leading one sits at bit 10.
        while ((frac & 0x0400u) == 0){
            frac <<= 1;
            --exp;
        }
        ++exp;
        frac &= 0x03FFu;
    }
    return std::bit_cast<float>(sign | ((exp + 112u) << 23) | (frac << 13));
}  // operator float
// ---------------------------------------------------------------------------
// vec2
void vec2::operator += (const vec2 &v){ x += v.x; y += v.y; }
void vec2::operator -= (const vec2 &v){ x -= v.x; y -= v.y; }
void vec2::operator *= (const float s){ x *= s; y *= s; }
void vec2::operator *= (const vec2 &v){ x *= v.x; y *= v.y; }
void vec2::operator /= (const float s){ x /= s; y /= s; }
void vec2::operator /= (const vec2 &v){ x /= v.x; y /= v.y; }
vec2 operator + (const vec2 &u, const vec2 &v){ return vec2(u.x + v.x, u.y + v.y); }
vec2 operator + (const vec2 &v, const float s){ return vec2(v.x + s, v.y + s); }
vec2 operator - (const vec2 &u, const vec2 &v){ return vec2(u.x - v.x, u.y - v.y); }
vec2 operator - (const vec2 &v, const float s){ return vec2(v.x - s, v.y - s); }
vec2 operator - (const vec2 &v){ return vec2(-v.x, -v.y); }
vec2 operator * (const vec2 &u, const vec2 &v){ return vec2(u.x * v.x, u.y * v.y); }
vec2 operator * (const float s, const vec2 &v){ return vec2(s * v.x, s * v.y); }
vec2 operator * (const vec2 &v, const float s){ return vec2(v.x * s, v.y * s); }
vec2 operator / (const vec2 &u, const vec2 &v){ return vec2(u.x / v.x, u.y / v.y); }
vec2 operator / (const vec2 &v, const float s){ return vec2(v.x / s, v.y / s); }
bool operator == (const vec2 &u, const vec2 &v){ return u.x == v.x && u.y == v.y; }
bool operator != (const vec2 &u, const vec2 &v){ return u.x != v.x || u.y != v.y; }
// ---------------------------------------------------------------------------
// vec3
void vec3::operator += (const vec3 &v){ x += v.x; y += v.y; z += v.z; }
void vec3::operator -= (const vec3 &v){ x -= v.x; y -= v.y; z -= v.z; }
void vec3::operator *= (const float s){ x *= s; y *= s; z *= s; }
void vec3::operator *= (const vec3 &v){ x *= v.x; y *= v.y; z *= v.z; }
void vec3::operator /= (const float s){ x /= s; y /= s; z /= s; }
void vec3::operator /= (const vec3 &v){ x /= v.x; y /= v.y; z /= v.z; }
vec3 operator + (const vec3 &u, const vec3 &v){ return vec3(u.x + v.x, u.y + v.y, u.z + v.z); }
vec3 operator + (const vec3 &v, const float s){ return vec3(v.x + s, v.y + s, v.z + s); }
vec3 operator - (const vec3 &u, const vec3 &v){ return vec3(u.x - v.x, u.y - v.y, u.z - v.z); }
vec3 operator - (const vec3 &v, const float s){ return vec3(v.x - s, v.y - s, v.z - s); }
vec3 operator - (const vec3 &v){ return vec3(-v.x, -v.y, -v.z); }
vec3 operator * (const vec3 &u, const vec3 &v){ return vec3(u.x * v.x, u.y * v.y, u.z * v.z); }
vec3 operator * (const float s, const vec3 &v){ return vec3(s * v.x, s * v.y, s * v.z); }
vec3 operator * (const vec3 &v, const float s){ return vec3(v.x * s, v.y * s, v.z * s); }
vec3 operator / (const vec3 &u, const vec3 &v){ return vec3(u.x / v.x, u.y / v.y, u.z / v.z); }
vec3 operator / (const vec3 &v, const float s){ return vec3(v.x / s, v.y / s, v.z / s); }
bool operator == (const vec3 &u, const vec3 &v){ return u.x == v.x && u.y == v.y && u.z == v.z; }
bool operator != (const vec3 &u, const vec3 &v){ return u.x != v.x || u.y != v.y || u.z != v.z; }
// ---------------------------------------------------------------------------
// vec4
void vec4::operator += (const vec4 &v){ x += v.x; y += v.y; z += v.z; w += v.w; }
void vec4::operator -= (const vec4 &v){ x -= v.x; y -= v.y; z -= v.z; w -= v.w; }
void vec4::operator *= (const float s){ x *= s; y *= s; z *= s; w *= s; }
void vec4::operator *= (const vec4 &v){ x *= v.x; y *= v.y; z *= v.z; w *= v.w; }
void vec4::operator /= (const float s){ x /= s; y /= s; z /= s; w /= s; }
void vec4::operator /= (const vec4 &v){ x /= v.x; y /= v.y; z /= v.z; w /= v.w; }
vec4 operator + (const vec4 &u, const vec4 &v){ return vec4(u.x + v.x, u.y + v.y, u.z + v.z, u.w + v.w); }
vec4 operator + (const vec4 &v, const float s){ return vec4(v.x + s, v.y + s, v.z + s, v.w + s); }
vec4 operator - (const vec4 &u, const vec4 &v){ return vec4(u.x - v.x, u.y - v.y, u.z - v.z, u.w - v.w); }
vec4 operator - (const vec4 &v, const float s){ return vec4(v.x - s, v.y - s, v.z - s, v.w - s); }
vec4 operator - (const vec4 &v){ return vec4(-v.x, -v.y, -v.z, -v.w); }
vec4 operator * (const vec4 &u, const vec4 &v){ return vec4(u.x * v.x, u.y * v.y, u.z * v.z, u.w * v.w); }
vec4 operator * (const float s, const vec4 &v){ return vec4(s * v.x, s * v.y, s * v.z, s * v.w); }
vec4 operator * (const vec4 &v, const float s){ return vec4(v.x * s, v.y * s, v.z * s, v.w * s); }
vec4 operator / (const vec4 &u, const vec4 &v){ return vec4(u.x / v.x, u.y / v.y, u.z / v.z, u.w / v.w); }
vec4 operator / (const vec4 &v, const float s){ return vec4(v.x / s, v.y / s, v.z / s, v.w / s); }
bool operator == (const vec4& u, const vec4& v)
{
    return u.x == v.x && u.y == v.y && u.z == v.z && u.w == v.w;
}  // operator ==
bool operator != (const vec4& u, const vec4& v)
{
    return u.x != v.x || u.y != v.y || u.z != v.z || u.w != v.w;
}  // operator !=
// ---------------------------------------------------------------------------
// scalar-style helpers
float dot(const vec2 &u, const vec2 &v){ return u.x * v.x + u.y * v.y; }
float dot(const vec3 &u, const vec3 &v){ return u.x * v.x + u.y * v.y + u.z * v.z; }
float dot(const vec4 &u, const vec4 &v){ return u.x * v.x + u.y * v.y + u.z * v.z + u.w * v.w; }
float vec_lerp(const float u, const float v, const float x){ return u * (1.0f - x) + v * x; }
vec2 lerp(const vec2 &u, const vec2 &v, const float x){ return u * (1.0f - x) + v * x; }
vec3 lerp(const vec3 &u, const vec3 &v, const float x){ return u * (1.0f - x) + v * x; }
vec4 lerp(const vec4 &u, const vec4 &v, const float x){ return u * (1.0f - x) + v * x; }
namespace {
float lesser(const float a, const float b){ return (a < b) ? a : b; }
float greater(const float a, const float b){ return (a > b) ? a : b; }
}  // anonymous namespace
vec2 min(vec2 u, vec2 v)
{
    return vec2(lesser(u.x, v.x), lesser(u.y, v.y));
}  // min
vec2 max(vec2 u, vec2 v)
{
    return vec2(greater(u.x, v.x), greater(u.y, v.y));
}  // max
vec3 min(vec3 u, vec3 v)
{
    return vec3(lesser(u.x, v.x), lesser(u.y, v.y), lesser(u.z, v.z));
}  // min
vec3 max(vec3 u, vec3 v)
{
    return vec3(greater(u.x, v.x), greater(u.y, v.y), greater(u.z, v.z));
}  // max
vec4 min(vec4 u, vec4 v)
{
    return vec4(lesser(u.x, v.x), lesser(u.y, v.y), lesser(u.z, v.z), lesser(u.w, v.w));
}  // min
vec4 max(vec4 u, vec4 v)
{
    return vec4(greater(u.x, v.x), greater(u.y, v.y), greater(u.z, v.z), greater(u.w, v.w));
}  // max
int signP(const int x){ return (x >= 0) ? 1 : -1; }
int signN(const int x){ return (x > 0) ? 1 : -1; }
int sign(const int x){ return (x > 0) - (x < 0); }
float sign(const float x){ return (x >= 0.0f) ? 1.0f : -1.0f; }
vec2 sign(const vec2 &v){ return vec2(sign(v.x), sign(v.y)); }
vec3 sign(const vec3 &v){ return vec3(sign(v.x), sign(v.y), sign(v.z)); }
vec4 sign(const vec4 &v){ return vec4(sign(v.x), sign(v.y), sign(v.z), sign(v.w)); }
float smoothstep(float edge0, float edge1, float x)
{
    const float t = (x - edge0) / (edge1 - edge0);
    return sCurve(t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t));
}  // smoothstep
float lengthSqr(const vec2 &v){ return dot(v, v); }
float lengthSqr(const vec3 &v){ return dot(v, v); }
float lengthSqr(const vec4 &v){ return dot(v, v); }
float length(const vec2 &v){ return sqrtf(dot(v, v)); }
float length(const vec3 &v){ return sqrtf(dot(v, v)); }
float length(const vec4 &v){ return sqrtf(dot(v, v)); }
vec2 normalize(const vec2 &v){ return v * (1.0f / length(v)); }
vec3 normalize(const vec3 &v){ return v * (1.0f / length(v)); }
vec4 normalize(const vec4 &v){ return v * (1.0f / length(v)); }
vec3 cross(const vec3& u, const vec3& v)
{
    return vec3(u.y * v.z - u.z * v.y,
                u.z * v.x - u.x * v.z,
                u.x * v.y - u.y * v.x);
}  // cross
vec3 rgbeToRGB(unsigned char *rgbe)
{
    if (rgbe[3] == 0) return vec3(0.0f, 0.0f, 0.0f);
    // value = mantissa * 2^(e - 128) / 256
    const float scale = ldexpf(1.0f, static_cast<int>(rgbe[3]) - 136);
    return vec3(rgbe[0] * scale, rgbe[1] * scale, rgbe[2] * scale);
}  // rgbeToRGB
namespace {
unsigned int toByte(float c)
{
    if (!(c > 0.0f)) return 0;
    if (c >= 1.0f) return 255;
    return static_cast<unsigned int>(c * 255.0f);
}  // toByte
}  // anonymous namespace
unsigned int toRGBA(const vec4& u)
{
    return toByte(u.x) | (toByte(u.y) << 8) | (toByte(u.z) << 16) | (toByte(u.w) << 24);
}  // toRGBA
unsigned int toBGRA(const vec4& u)
{
    return toByte(u.z) | (toByte(u.y) << 8) | (toByte(u.x) << 16) | (toByte(u.w) << 24);
}  // toBGRA
// ---------------------------------------------------------------------------
// matrices. Generic row-major kernels shared by the three sizes.
namespace {
template <typename M, int N>
M addM(const M& a, const M& b)
{
    M r;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j) r.elem[i][j] = a.elem[i][j] + b.elem[i][j];
    return r;
}  // addM
template <typename M, int N>
M subM(const M& a, const M& b)
{
    M r;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j) r.elem[i][j] = a.elem[i][j] - b.elem[i][j];
    return r;
}  // subM
template <typename M, int N>
M negM(const M& a)
{
    M r;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j) r.elem[i][j] = -a.elem[i][j];
    return r;
}  // negM
template <typename M, int N>
M mulM(const M& a, const M& b)
{
    M r;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j){
            float s = a.elem[i][0] * b.elem[0][j];
            for (int k = 1; k < N; ++k) s += a.elem[i][k] * b.elem[k][j];
            r.elem[i][j] = s;
        }
    return r;
}  // mulM
template <typename M, int N>
M scaleM(const M& a, float f)
{
    M r;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j) r.elem[i][j] = a.elem[i][j] * f;
    return r;
}  // scaleM
template <typename M, int N>
M transposeM(const M& a)
{
    M r;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j) r.elem[i][j] = a.elem[j][i];
    return r;
}  // transposeM
template <typename M, int N>
M identityM()
{
    M r;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j) r.elem[i][j] = (i == j) ? 1.0f : 0.0f;
    return r;
}  // identityM
// Determinant of the 3x3 block of m picked by dropping row r and column c.
float minor3(const mat4& m, int r, int c)
{
    int rows[3], cols[3];
    for (int i = 0, n = 0; i < 4; ++i) if (i != r) rows[n++] = i;
    for (int j = 0, n = 0; j < 4; ++j) if (j != c) cols[n++] = j;
    const float (*e)[4] = m.elem;
    return e[rows[0]][cols[0]] * (e[rows[1]][cols[1]] * e[rows[2]][cols[2]] - e[rows[1]][cols[2]] * e[rows[2]][cols[1]])
         - e[rows[0]][cols[1]] * (e[rows[1]][cols[0]] * e[rows[2]][cols[2]] - e[rows[1]][cols[2]] * e[rows[2]][cols[0]])
         + e[rows[0]][cols[2]] * (e[rows[1]][cols[0]] * e[rows[2]][cols[1]] - e[rows[1]][cols[1]] * e[rows[2]][cols[0]]);
}  // minor3
// adjugate(m) = transpose of the cofactor matrix; det comes out of the first row expansion.
void adjugate4(const mat4& m, mat4 &adj, float &det)
{
    det = 0.0f;
    for (int i = 0; i < 4; ++i){
        for (int j = 0; j < 4; ++j){
            const float cof = (((i + j) & 1) ? -1.0f : 1.0f) * minor3(m, i, j);
            adj.elem[j][i] = cof;
            if (i == 0) det += m.elem[0][j] * cof;
        }
    }
}  // adjugate4
}  // anonymous namespace
// mat2
mat2 operator + (const mat2 &m, const mat2 &n){ return addM<mat2, 2>(m, n); }
mat2 operator - (const mat2 &m, const mat2 &n){ return subM<mat2, 2>(m, n); }
mat2 operator - (const mat2 &m){ return negM<mat2, 2>(m); }
mat2 operator * (const mat2 &m, const mat2 &n){ return mulM<mat2, 2>(m, n); }
mat2 operator * (const mat2 &m, const float x){ return scaleM<mat2, 2>(m, x); }
vec2 operator * (const mat2& m, const vec2& v)
{
    return vec2(m.elem[0][0] * v.x + m.elem[0][1] * v.y,
                m.elem[1][0] * v.x + m.elem[1][1] * v.y);
}  // operator *
mat2 transpose(const mat2 &m){ return transposeM<mat2, 2>(m); }
// mat3
mat3 operator + (const mat3 &m, const mat3 &n){ return addM<mat3, 3>(m, n); }
mat3 operator - (const mat3 &m, const mat3 &n){ return subM<mat3, 3>(m, n); }
mat3 operator - (const mat3 &m){ return negM<mat3, 3>(m); }
mat3 operator * (const mat3 &m, const mat3 &n){ return mulM<mat3, 3>(m, n); }
mat3 operator * (const mat3 &m, const float x){ return scaleM<mat3, 3>(m, x); }
vec3 operator * (const mat3& m, const vec3& v)
{
    return vec3(dot(vec3(m.elem[0][0], m.elem[0][1], m.elem[0][2]), v),
                dot(vec3(m.elem[1][0], m.elem[1][1], m.elem[1][2]), v),
                dot(vec3(m.elem[2][0], m.elem[2][1], m.elem[2][2]), v));
}  // operator *
mat3 transpose(const mat3 &m){ return transposeM<mat3, 3>(m); }
mat3 operator ! (const mat3& m)
{
    // Rows of the inverse are the cross products of the columns of m, divided by the determinant.
    const vec3 c0(m.elem[0][0], m.elem[1][0], m.elem[2][0]);
    const vec3 c1(m.elem[0][1], m.elem[1][1], m.elem[2][1]);
    const vec3 c2(m.elem[0][2], m.elem[1][2], m.elem[2][2]);
    const vec3 r0 = cross(c1, c2);
    const vec3 r1 = cross(c2, c0);
    const vec3 r2 = cross(c0, c1);
    const float invDet = 1.0f / dot(c0, r0);
    return mat3(r0 * invDet, r1 * invDet, r2 * invDet);
}  // operator !
// mat4
mat4 operator + (const mat4 &m, const mat4 &n){ return addM<mat4, 4>(m, n); }
mat4 operator - (const mat4 &m, const mat4 &n){ return subM<mat4, 4>(m, n); }
mat4 operator - (const mat4 &m){ return negM<mat4, 4>(m); }
mat4 operator * (const mat4 &m, const mat4 &n){ return mulM<mat4, 4>(m, n); }
mat4 operator * (const mat4 &m, const float x){ return scaleM<mat4, 4>(m, x); }
vec4 operator * (const mat4& m, const vec4& v)
{
    return vec4(dot(m.getRow(0), v), dot(m.getRow(1), v), dot(m.getRow(2), v), dot(m.getRow(3), v));
}  // operator *
mat4 transpose(const mat4 &m){ return transposeM<mat4, 4>(m); }
mat4 operator ! (const mat4& m)
{
    mat4 adj;
    float det;
    adjugate4(m, adj, det);
    return adj * (1.0f / det);
}  // operator !
mat4 inverseMat4(const mat4& m)
{
    mat4 adj;
    float det;
    adjugate4(m, adj, det);
    if (fabsf(det) < 1e-12f) return identity4();
    return adj * (1.0f / det);
}  // inverseMat4
mat4 mat4::identity(){ return identityM<mat4, 4>(); }
void mat4::translate(const vec3& v)
{
    *this = *this * ::translate(v);
}  // translate
mat4 mat4::scale(const vec3 &v){ return scale4(v.x, v.y, v.z); }
mat4 mat4::translation(const vec3 &v){ return ::translate(v); }
mat4 mat4::rotationX(const float angle){ return rotateX4(angle); }
mat4 mat4::rotationY(const float angle){ return rotateY4(angle); }
mat4 mat4::rotationZ(const float angle){ return rotateZ4(angle); }
mat2 identity2(){ return identityM<mat2, 2>(); }
mat3 identity3(){ return identityM<mat3, 3>(); }
mat4 identity4(){ return identityM<mat4, 4>(); }
mat2 scale2(float x, float y)
{
    mat2 r = identity2();
    r.elem[0][0] = x;
    r.elem[1][1] = y;
    return r;
}  // scale2
mat3 scale3(float x, float y, float z)
{
    mat3 r = identity3();
    r.elem[0][0] = x;
    r.elem[1][1] = y;
    r.elem[2][2] = z;
    return r;
}  // scale3
mat4 scale4(float x, float y, float z)
{
    mat4 r = identity4();
    r.elem[0][0] = x;
    r.elem[1][1] = y;
    r.elem[2][2] = z;
    return r;
}  // scale4
mat4 translate(float x, float y, float z)
{
    mat4 r = identity4();
    r.elem[0][3] = x;
    r.elem[1][3] = y;
    r.elem[2][3] = z;
    return r;
}  // translate
mat4 translate(const vec3 &v){ return translate(v.x, v.y, v.z); }
// ---------------------------------------------------------------------------
// rotations
namespace {
mat4 widen(const mat3& m)
{
    return mat4(m.elem[0][0], m.elem[0][1], m.elem[0][2], 0,
                m.elem[1][0], m.elem[1][1], m.elem[1][2], 0,
                m.elem[2][0], m.elem[2][1], m.elem[2][2], 0,
                0, 0, 0, 1);
}  // widen
}  // anonymous namespace
mat2 rotate2(float angle)
{
    const float c = cosf(angle), s = sinf(angle);
    return mat2(c, -s, s, c);
}  // rotate2
mat3 rotateX3(float angle)
{
    const float c = cosf(angle), s = sinf(angle);
    return mat3(1, 0, 0, 0, c, -s, 0, s, c);
}  // rotateX3
mat3 rotateY3(float angle)
{
    const float c = cosf(angle), s = sinf(angle);
    return mat3(c, 0, -s, 0, 1, 0, s, 0, c);
}  // rotateY3
mat3 rotateZ3(float angle)
{
    const float c = cosf(angle), s = sinf(angle);
    return mat3(c, -s, 0, s, c, 0, 0, 0, 1);
}  // rotateZ3
mat3 rotateXY3(float angleX, float angleY)
{
    return rotateX3(angleX) * rotateY3(angleY);
}  // rotateXY3
mat3 rotateZXY3(float angleX, float angleY, float angleZ)
{
    return rotateZ3(angleZ) * rotateXY3(angleX, angleY);
}  // rotateZXY3
mat4 rotateX4(const float angle){ return widen(rotateX3(angle)); }
mat4 rotateY4(const float angle){ return widen(rotateY3(angle)); }
mat4 rotateZ4(const float angle){ return widen(rotateZ3(angle)); }
mat4 rotateXY4(const float angleX, const float angleY){ return widen(rotateXY3(angleX, angleY)); }
mat4 rotateZXY4(float angleX, float angleY, float angleZ)
{
    return widen(rotateZXY3(angleX, angleY, angleZ));
}  // rotateZXY4
// ---------------------------------------------------------------------------
// projections and view matrices
mat4 orthoMatrix(float left, float right, float top, float bottom, float zNear, float zFar, bool d3dStyle)
{
    const float sx = 2.0f / (right - left);
    const float sy = 2.0f / (top - bottom);
    const float tx = -(right + left) / (right - left);
    const float ty = -(top + bottom) / (top - bottom);
    // d3d maps depth to [0,1], GL to [-1,1]
    const float range = zFar - zNear;
    const float sz = d3dStyle ? -1.0f / range : -2.0f / range;
    const float tz = d3dStyle ? zNear / (zNear - zFar) : (zFar + zNear) / (zNear - zFar);
    return mat4(sx, 0, 0, tx,
                0, sy, 0, ty,
                0, 0, sz, tz,
                0, 0, 0, 1);
}  // orthoMatrix
namespace {
// Perspective with w = z (left-handed); sx/sy are the x and y focal scales.
mat4 perspectiveFromScales(float sx, float sy, float zNear, float zFar, bool d3dStyle)
{
    const float range = zFar - zNear;
    const float a = d3dStyle ? zFar / range : (zFar + zNear) / range;
    const float b = d3dStyle ? -(zFar * zNear) / range : -2.0f * zFar * zNear / range;
    return mat4(sx, 0, 0, 0,
                0, sy, 0, 0,
                0, 0, a, b,
                0, 0, 1, 0);
}  // perspectiveFromScales
}  // anonymous namespace
mat4 perspectiveMatrixX(float fov, int width, int height, float zNear, float zFar, bool d3dStyle)
{
    const float sx = 1.0f / tanf(0.5f * fov);
    const float sy = sx * (static_cast<float>(width) / static_cast<float>(height));
    return perspectiveFromScales(sx, sy, zNear, zFar, d3dStyle);
}  // perspectiveMatrixX
mat4 perspectiveMatrixY(float fov, int width, int height, float zNear, float zFar, bool d3dStyle)
{
    const float sy = 1.0f / tanf(0.5f * fov);
    const float sx = sy / (static_cast<float>(width) / static_cast<float>(height));
    return perspectiveFromScales(sx, sy, zNear, zFar, d3dStyle);
}  // perspectiveMatrixY
mat4 frustumProjMatrix(float left, float right, float bottom, float top, float near, float far)
{
    return mat4(2.0f * near / (right - left), 0, (right + left) / (right - left), 0,
                0, 2.0f * near / (top - bottom), (top + bottom) / (top - bottom), 0,
                0, 0, -(far + near) / (far - near), -2.0f * far * near / (far - near),
                0, 0, -1, 0);
}  // frustumProjMatrix
mat4 shadowMatrix(const vec3& planeNormal, float planeOffset, const vec3& lightPos)
{
    const vec4 plane(planeNormal, planeOffset);
    const vec4 light(lightPos, 1.0f);
    const float d = dot(plane, light);
    mat4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r.elem[i][j] = (i == j) ? d - light[i] * plane[j] : -(light[i] * plane[j]);
    return r;
}  // shadowMatrix
mat4 mirrorMatrix(const vec3& planeNormal, float planeOffset)
{
    const vec4 plane(planeNormal, planeOffset);
    mat4 r = identity4();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            r.elem[i][j] -= 2.0f * planeNormal[i] * plane[j];
    return r;
}  // mirrorMatrix
mat4 cubemapModelviewMatrix(unsigned int face)
{
    // Rows give the view's right, up and forward axes for each cube face.
    switch (face) {
    case 0: return mat4(0, 0, -1, 0,  0, 1, 0, 0,  1, 0, 0, 0,  0, 0, 0, 1);
    case 1: return mat4(0, 0, 1, 0,  0, 1, 0, 0,  -1, 0, 0, 0,  0, 0, 0, 1);
    case 2: return mat4(1, 0, 0, 0,  0, 0, -1, 0,  0, 1, 0, 0,  0, 0, 0, 1);
    case 3: return mat4(1, 0, 0, 0,  0, 0, 1, 0,  0, -1, 0, 0,  0, 0, 0, 1);
    case 4: return identity4();
    default: return mat4(-1, 0, 0, 0,  0, 1, 0, 0,  0, 0, -1, 0,  0, 0, 0, 1);
    }
}  // cubemapModelviewMatrix
mat4 cubemapProjectionMatrix(float zNear, float zFar, bool d3dStyle)
{
    // 90 degrees both ways; GL-style output flips y.
    return perspectiveFromScales(1.0f, d3dStyle ? 1.0f : -1.0f, zNear, zFar, d3dStyle);
}  // cubemapProjectionMatrix
mat4 lookAt(const vec3& from, const vec3& at)
{
    const vec3 f = normalize(at - from);
    const vec3 r = normalize(cross(vec3(0.0f, 1.0f, 0.0f), f));
    const vec3 u = cross(f, r);
    return mat4(r.x, r.y, r.z, -dot(r, from),
                u.x, u.y, u.z, -dot(u, from),
                f.x, f.y, f.z, -dot(f, from),
                0, 0, 0, 1);
}  // lookAt
mat4 pegToFarPlane(const mat4& m)
{
    mat4 r = m;
    r.setRow(2, m.getRow(3));
    return r;
}  // pegToFarPlane
