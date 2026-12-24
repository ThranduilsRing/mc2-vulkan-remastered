#pragma once
// Small vector / matrix toolkit for the GameOS layer.
// Matrices are row-major (elem[row][column]) and multiply column vectors.
// The heavier functions are defined in vec.cpp; this header only needs <math.h>.
#include <math.h>

// Windows headers may define min/max as macros, which would break the templates below.
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

#ifndef PI
#define PI 3.14159265358979f
#endif
#ifndef M_PI
#define M_PI 3.14159265358979f
#endif

// ---------------------------------------------------------------------------
// binary16 storage type; the raw bits are public.
struct half
{
    unsigned short sh;

    half() = default;  // leaves sh untouched on purpose (used in big arrays)
    half(float x);
    operator float () const;
};

// ---------------------------------------------------------------------------
// Vectors
struct vec2
{
    float x, y;

    vec2() : x(0.0f), y(0.0f) {}
    explicit vec2(float s) : x(s), y(s) {}
    vec2(float x_, float y_) : x(x_), y(y_) {}

    operator float* () { return &x; }
    operator const float* () const { return &x; }

    void operator += (const vec2 &v);
    void operator -= (const vec2 &v);
    void operator *= (const float s);
    void operator *= (const vec2 &v);
    void operator /= (const float s);
    void operator /= (const vec2 &v);
};

struct vec3
{
    float x, y, z;

    vec3() : x(0.0f), y(0.0f), z(0.0f) {}
    explicit vec3(float s) : x(s), y(s), z(s) {}
    vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    vec3(const vec2 &v, float z_) : x(v.x), y(v.y), z(z_) {}

    operator float* () { return &x; }
    operator const float* () const { return &x; }

    float getX() const { return x; }
    float getY() const { return y; }
    float getZ() const { return z; }

    vec2 xy() const { return vec2(x, y); }

    void operator += (const vec3 &v);
    void operator -= (const vec3 &v);
    void operator *= (const float s);
    void operator *= (const vec3 &v);
    void operator /= (const float s);
    void operator /= (const vec3 &v);
};

struct vec4
{
    float x, y, z, w;

    vec4() : x(0.0f), y(0.0f), z(0.0f), w(0.0f) {}
    explicit vec4(float s) : x(s), y(s), z(s), w(s) {}
    vec4(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {}
    vec4(const vec2 &v, float z_, float w_) : x(v.x), y(v.y), z(z_), w(w_) {}
    vec4(const vec2 &a, const vec2 &b) : x(a.x), y(a.y), z(b.x), w(b.y) {}
    // Explicit, so a vec3 never turns into a vec4 behind the caller's back.
    explicit vec4(const vec3 &v, float w_ = 0.0f) : x(v.x), y(v.y), z(v.z), w(w_) {}

    operator float* () { return &x; }
    operator const float* () const { return &x; }

    float getX() const { return x; }
    float getY() const { return y; }
    float getZ() const { return z; }

    // Rearranged copies
    vec2 xy() const { return vec2(x, y); }
    vec3 xyz() const { return vec3(x, y, z); }
    vec3 xzy() const { return vec3(x, z, y); }
    vec3 zyx() const { return vec3(z, y, x); }
    vec4 zxyw() const { return vec4(z, x, y, w); }

    void operator += (const vec4 &v);
    void operator -= (const vec4 &v);
    void operator *= (const float s);
    void operator *= (const vec4 &v);
    void operator /= (const float s);
    void operator /= (const vec4 &v);
};

struct ivec4
{
    int x, y, z, w;

    ivec4() : x(0), y(0), z(0), w(0) {}
    ivec4(int s) : x(s), y(s), z(s), w(s) {}
    ivec4(int x_, int y_, int z_, int w_) : x(x_), y(y_), z(z_), w(w_) {}

    operator const int* () const { return &x; }
};

static_assert(sizeof(vec2) == 2 * sizeof(float), "vec2 must be packed");
static_assert(sizeof(vec3) == 3 * sizeof(float), "vec3 must be packed");
static_assert(sizeof(vec4) == 4 * sizeof(float), "vec4 must be packed");
static_assert(sizeof(ivec4) == 4 * sizeof(int), "ivec4 must be packed");

// ---------------------------------------------------------------------------
// Matrices. The default constructors leave elem untouched on purpose.
struct mat2
{
    float elem[2][2];

    mat2() = default;
    mat2(float m00, float m01,
         float m10, float m11)
        : elem{{m00, m01}, {m10, m11}} {}
    mat2(const vec2 &r0, const vec2 &r1)
        : elem{{r0.x, r0.y}, {r1.x, r1.y}} {}

    operator const float* () const { return &elem[0][0]; }
};

struct mat3
{
    float elem[3][3];

    mat3() = default;
    mat3(float m00, float m01, float m02,
         float m10, float m11, float m12,
         float m20, float m21, float m22)
        : elem{{m00, m01, m02}, {m10, m11, m12}, {m20, m21, m22}} {}
    mat3(const vec3 &r0, const vec3 &r1, const vec3 &r2)
        : elem{{r0.x, r0.y, r0.z}, {r1.x, r1.y, r1.z}, {r2.x, r2.y, r2.z}} {}

    operator const float* () const { return &elem[0][0]; }

    // A row is three packed floats, so it can be viewed as a vec3 in place.
    vec3 &getRow(int index) { return *reinterpret_cast<vec3 *>(elem[index]); }
    const vec3 &getRow(int index) const { return *reinterpret_cast<const vec3 *>(elem[index]); }
};

struct mat4
{
    float elem[4][4];

    mat4() = default;
    mat4(float m00, float m01, float m02, float m03,
         float m10, float m11, float m12, float m13,
         float m20, float m21, float m22, float m23,
         float m30, float m31, float m32, float m33)
        : elem{{m00, m01, m02, m03}, {m10, m11, m12, m13},
               {m20, m21, m22, m23}, {m30, m31, m32, m33}} {}
    mat4(const vec4 &r0, const vec4 &r1, const vec4 &r2, const vec4 &r3)
        : elem{{r0.x, r0.y, r0.z, r0.w}, {r1.x, r1.y, r1.z, r1.w},
               {r2.x, r2.y, r2.z, r2.w}, {r3.x, r3.y, r3.z, r3.w}} {}

    operator const float* () const { return &elem[0][0]; }

    vec4 getRow(int row) const { return vec4(elem[row][0], elem[row][1], elem[row][2], elem[row][3]); }
    void setRow(int row, const vec4 &v)
    {
        elem[row][0] = v.x; elem[row][1] = v.y; elem[row][2] = v.z; elem[row][3] = v.w;
    }

    vec4 getCol(int col) const { return vec4(elem[0][col], elem[1][col], elem[2][col], elem[3][col]); }
    void setCol(int col, const vec4 &v)
    {
        elem[0][col] = v.x; elem[1][col] = v.y; elem[2][col] = v.z; elem[3][col] = v.w;
    }
    vec4 getCol0() const { return getCol(0); }
    vec4 getCol1() const { return getCol(1); }
    vec4 getCol2() const { return getCol(2); }
    vec4 getCol3() const { return getCol(3); }
    void setCol0(const vec4 &v) { setCol(0, v); }
    void setCol1(const vec4 &v) { setCol(1, v); }
    void setCol2(const vec4 &v) { setCol(2, v); }
    void setCol3(const vec4 &v) { setCol(3, v); }

    // Note the argument order: column first, then row.
    float getElem(int col, int row) const { return elem[row][col]; }
    void setElem(int col, int row, float value) { elem[row][col] = value; }

    vec3 getRightVec() const { return vec3(elem[0][0], elem[0][1], elem[0][2]); }
    vec3 getUpVec() const { return vec3(elem[1][0], elem[1][1], elem[1][2]); }
    vec3 getForwardVec() const { return vec3(elem[2][0], elem[2][1], elem[2][2]); }

    vec3 getTranslation() const { return vec3(elem[0][3], elem[1][3], elem[2][3]); }
    void setTranslation(const vec3 &v)
    {
        elem[0][3] = v.x; elem[1][3] = v.y; elem[2][3] = v.z;
    }

    // Defined in vec.cpp
    static mat4 identity();
    void translate(const vec3 &v);  // multiplies on the right
    static mat4 scale(const vec3 &v);
    static mat4 translation(const vec3 &v);
    static mat4 rotationX(const float angle);
    static mat4 rotationY(const float angle);
    static mat4 rotationZ(const float angle);
};

using float2x2 = mat2;

// ---------------------------------------------------------------------------
// vec2 operators
vec2 operator + (const vec2 &u, const vec2 &v);
vec2 operator + (const vec2 &v, const float s);
vec2 operator - (const vec2 &u, const vec2 &v);
vec2 operator - (const vec2 &v, const float s);
vec2 operator - (const vec2 &v);
vec2 operator * (const vec2 &u, const vec2 &v);
vec2 operator * (const float s, const vec2 &v);
vec2 operator * (const vec2 &v, const float s);
vec2 operator / (const vec2 &u, const vec2 &v);
vec2 operator / (const vec2 &v, const float s);
bool operator == (const vec2 &u, const vec2 &v);
bool operator != (const vec2 &u, const vec2 &v);

// vec3 operators
vec3 operator + (const vec3 &u, const vec3 &v);
vec3 operator + (const vec3 &v, const float s);
vec3 operator - (const vec3 &u, const vec3 &v);
vec3 operator - (const vec3 &v, const float s);
vec3 operator - (const vec3 &v);
vec3 operator * (const vec3 &u, const vec3 &v);
vec3 operator * (const float s, const vec3 &v);
vec3 operator * (const vec3 &v, const float s);
vec3 operator / (const vec3 &u, const vec3 &v);
vec3 operator / (const vec3 &v, const float s);
bool operator == (const vec3 &u, const vec3 &v);
bool operator != (const vec3 &u, const vec3 &v);

// vec4 operators
vec4 operator + (const vec4 &u, const vec4 &v);
vec4 operator + (const vec4 &v, const float s);
vec4 operator - (const vec4 &u, const vec4 &v);
vec4 operator - (const vec4 &v, const float s);
vec4 operator - (const vec4 &v);
vec4 operator * (const vec4 &u, const vec4 &v);
vec4 operator * (const float s, const vec4 &v);
vec4 operator * (const vec4 &v, const float s);
vec4 operator / (const vec4 &u, const vec4 &v);
vec4 operator / (const vec4 &v, const float s);
bool operator == (const vec4 &u, const vec4 &v);
bool operator != (const vec4 &u, const vec4 &v);

// ---------------------------------------------------------------------------
// Vector helpers
float dot(const vec2 &u, const vec2 &v);
float dot(const vec3 &u, const vec3 &v);
float dot(const vec4 &u, const vec4 &v);
float vec_lerp(const float u, const float v, const float x);
vec2 lerp(const vec2 &u, const vec2 &v, const float x);
vec3 lerp(const vec3 &u, const vec3 &v, const float x);
vec4 lerp(const vec4 &u, const vec4 &v, const float x);

vec2 min(vec2 u, vec2 v);
vec2 max(vec2 u, vec2 v);
vec3 min(vec3 u, vec3 v);
vec3 max(vec3 u, vec3 v);
vec4 min(vec4 u, vec4 v);
vec4 max(vec4 u, vec4 v);

// Generic versions. On a tie (or a NaN comparison) the second value wins.
template <typename T>
inline T min(T a, T b) { return (a < b) ? a : b; }
template <typename T>
inline T max(T a, T b) { return (a > b) ? a : b; }

// Limit from above first, then from below.
template <typename T>
inline T clamp(T x, float low, float high)
{
    const T capped = min(x, static_cast<T>(high));   // a NaN becomes high, never an undefined integer later
    return max(capped, static_cast<T>(low));
}

// Vectors have no ordering, so they are limited per component.
inline vec2 clamp(vec2 v, float low, float high) { return max(min(v, vec2(high)), vec2(low)); }
inline vec3 clamp(vec3 v, float low, float high) { return max(min(v, vec3(high)), vec3(low)); }
inline vec4 clamp(vec4 v, float low, float high) { return max(min(v, vec4(high)), vec4(low)); }

#ifndef saturate
#define saturate(x) clamp((x), 0.0f, 1.0f)
#endif

inline float sCurve(float t) { return t * t * (3.0f - 2.0f * t); }

int signP(const int x);
int signN(const int x);
int sign(const int x);
float sign(const float x);
vec2 sign(const vec2 &v);
vec3 sign(const vec3 &v);
vec4 sign(const vec4 &v);
float smoothstep(float edge0, float edge1, float x);

float lengthSqr(const vec2 &v);
float lengthSqr(const vec3 &v);
float lengthSqr(const vec4 &v);
float length(const vec2 &v);
float length(const vec3 &v);
float length(const vec4 &v);
vec2 normalize(const vec2 &v);
vec3 normalize(const vec3 &v);
vec4 normalize(const vec4 &v);
vec3 cross(const vec3 &u, const vec3 &v);

vec3 rgbeToRGB(unsigned char *rgbe);
unsigned int toRGBA(const vec4 &u);
unsigned int toBGRA(const vec4 &u);

// ---------------------------------------------------------------------------
// Matrix operators and constructors
mat2 operator + (const mat2 &m, const mat2 &n);
mat2 operator - (const mat2 &m, const mat2 &n);
mat2 operator - (const mat2 &m);
mat2 operator * (const mat2 &m, const mat2 &n);
mat2 operator * (const mat2 &m, const float x);
vec2 operator * (const mat2 &m, const vec2 &v);
mat2 transpose(const mat2 &m);

mat3 operator + (const mat3 &m, const mat3 &n);
mat3 operator - (const mat3 &m, const mat3 &n);
mat3 operator - (const mat3 &m);
mat3 operator * (const mat3 &m, const mat3 &n);
mat3 operator * (const mat3 &m, const float x);
vec3 operator * (const mat3 &m, const vec3 &v);
mat3 transpose(const mat3 &m);
mat3 operator ! (const mat3 &m);  // inverse

mat4 operator + (const mat4 &m, const mat4 &n);
mat4 operator - (const mat4 &m, const mat4 &n);
mat4 operator - (const mat4 &m);
mat4 operator * (const mat4 &m, const mat4 &n);
mat4 operator * (const mat4 &m, const float x);
vec4 operator * (const mat4 &m, const vec4 &v);
mat4 transpose(const mat4 &m);
mat4 operator ! (const mat4 &m);  // inverse
mat4 inverseMat4(const mat4 &m);  // identity when (nearly) singular

mat2 identity2();
mat3 identity3();
mat4 identity4();
mat2 scale2(float x, float y);
mat3 scale3(float x, float y, float z);
mat4 scale4(float x, float y, float z);
mat4 translate(float x, float y, float z);
mat4 translate(const vec3 &v);

mat2 rotate2(float angle);
mat3 rotateX3(float angle);
mat3 rotateY3(float angle);
mat3 rotateZ3(float angle);
mat3 rotateXY3(float angleX, float angleY);
mat3 rotateZXY3(float angleX, float angleY, float angleZ);
mat4 rotateX4(const float angle);
mat4 rotateY4(const float angle);
mat4 rotateZ4(const float angle);
mat4 rotateXY4(const float angleX, const float angleY);
mat4 rotateZXY4(float angleX, float angleY, float angleZ);

// Projections and views. Windows headers define near/far as macros, so those
// parameters are left unnamed here.
mat4 orthoMatrix(float left, float right, float top, float bottom, float zNear, float zFar, bool d3dStyle);
mat4 perspectiveMatrixX(float fov, int width, int height, float zNear, float zFar, bool d3dStyle);
mat4 perspectiveMatrixY(float fov, int width, int height, float zNear, float zFar, bool d3dStyle);
mat4 frustumProjMatrix(float left, float right, float bottom, float top, float, float);
mat4 shadowMatrix(const vec3 &planeNormal, float planeOffset, const vec3 &lightPos);
mat4 mirrorMatrix(const vec3 &planeNormal, float planeOffset);
mat4 cubemapModelviewMatrix(unsigned int face);
mat4 cubemapProjectionMatrix(float zNear, float zFar, bool d3dStyle);
mat4 lookAt(const vec3 &from, const vec3 &at);
mat4 pegToFarPlane(const mat4 &m);
