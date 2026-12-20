#ifndef _VECTOR_H_
#define _VECTOR_H_

// Include this file AFTER any STL headers.

/** \file
Small single-precision vector and matrix math used by the GameOS layer.
Matrices are row-major (elem[row][col]) and multiply column vectors.
*/

#include <math.h>
#ifndef PI
#define PI 3.14159265358979f
#endif
#ifndef M_PI
#define M_PI PI
#endif

/** IEEE binary16 value stored as raw bits. */
struct half {
    unsigned short sh;

    half(){};
    half(const float x);
    operator float () const;
};

/** 2D float vector */
struct vec2 {
    float x, y;

    vec2() : x(0), y(0) {}
    explicit vec2(const float iv) : x(iv), y(iv) {}
    vec2(const float ix, const float iy) : x(ix), y(iy) {}

    operator float *() { return &x; }
    operator const float *() const { return &x; }

    void operator += (const vec2 &v);
    void operator -= (const vec2 &v);
    void operator *= (const float s);
    void operator *= (const vec2 &v);
    void operator /= (const float s);
    void operator /= (const vec2 &v);
};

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

/** 3D float vector */
struct vec3 {
    float x, y, z;

    vec3() : x(0), y(0), z(0) {}
    explicit vec3(const float iv) : x(iv), y(iv), z(iv) {}
    vec3(const vec2 &xy, const float iz) : x(xy.x), y(xy.y), z(iz) {}
    vec3(const float ix, const float iy, const float iz) : x(ix), y(iy), z(iz) {}

    operator float *() { return &x; }
    operator const float *() const { return &x; }

    vec2 xy() const { return vec2{x, y}; }

    vec3 xzy() const { return vec3{x, z, y}; }
    vec3 zyx() const { return vec3{z, y, x}; }
    vec3 yxz() const { return vec3{y, x, z}; }
    vec3 yzx() const { return vec3{y, z, x}; }
    vec3 zxy() const { return vec3{z, x, y}; }

    void operator += (const vec3 &v);
    void operator -= (const vec3 &v);
    void operator *= (const float s);
    void operator *= (const vec3 &v);
    void operator /= (const float s);
    void operator /= (const vec3 &v);

    float getX() const { return x; }
    float getY() const { return y; }
    float getZ() const { return z; }
};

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

/** 4D float vector */
struct vec4 {
    float x, y, z, w;

    vec4() : x(0), y(0), z(0), w(0) {}
    explicit vec4(const float iv) : x(iv), y(iv), z(iv), w(iv) {}
    vec4(const float ix, const float iy, const float iz, const float iw) : x(ix), y(iy), z(iz), w(iw) {}
    vec4(const vec2 &xy, const float iz, const float iw) : x(xy.x), y(xy.y), z(iz), w(iw) {}
    vec4(const vec2 &xy, const vec2 &zw) : x(xy.x), y(xy.y), z(zw.x), w(zw.y) {}
    vec4(const vec3 &xyz, const float iw) : x(xyz.x), y(xyz.y), z(xyz.z), w(iw) {}
    explicit vec4(const vec3 &xyz) : x(xyz.x), y(xyz.y), z(xyz.z), w(0.0f) {}

    vec3 getXYZ() { return vec3{x, y, z}; }

    operator float *() { return &x; }
    operator const float *() const { return &x; }

    vec2 xy()  const { return vec2{x, y}; }
    vec3 xyz() const { return vec3{x, y, z}; }

    vec3 xzy() const { return vec3{x, z, y}; }
    vec3 zyx() const { return vec3{z, y, x}; }
    vec3 yxz() const { return vec3{y, x, z}; }
    vec3 yzx() const { return vec3{y, z, x}; }
    vec3 zxy() const { return vec3{z, x, y}; }

    vec4 xzyw() const { return vec4{x, z, y, w}; }
    vec4 zyxw() const { return vec4{z, y, x, w}; }
    vec4 yxzw() const { return vec4{y, x, z, w}; }
    vec4 yzxw() const { return vec4{y, z, x, w}; }
    vec4 zxyw() const { return vec4{z, x, y, w}; }

    void operator += (const vec4 &v);
    void operator -= (const vec4 &v);
    void operator *= (const float s);
    void operator *= (const vec4 &v);
    void operator /= (const float s);
    void operator /= (const vec4 &v);

    float getX() const { return x; }
    float getY() const { return y; }
    float getZ() const { return z; }
    float getW() const { return w; }
};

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

/** 4D integer vector */
struct ivec4 {
    int x, y, z, w;

    ivec4() : x(0), y(0), z(0), w(0) {}
    ivec4(const int iv) : x(iv), y(iv), z(iv), w(iv) {}
    ivec4(const int ix, const int iy, const int iz, const int iw) : x(ix), y(iy), z(iz), w(iw) {}
    operator const int *() const { return &x; }
};

float dot(const vec2 &u, const vec2 &v);
float dot(const vec3 &u, const vec3 &v);
float dot(const vec4 &u, const vec4 &v);

float vec_lerp(const float u, const float v, const float x);
vec2  lerp(const vec2 &u, const vec2 &v, const float x);
vec3  lerp(const vec3 &u, const vec3 &v, const float x);
vec4  lerp(const vec4 &u, const vec4 &v, const float x);

/** Smooth S-curve of t: 3t^2 - 2t^3 */
inline float sCurve(const float t){
    const float shaped = 3.0f - 2.0f * t;
    return shaped * (t * t);
}

#ifdef min
#undef min
#endif

#ifdef max
#undef max
#endif

/** Lesser of two values */
template <typename DATA_TYPE>
inline DATA_TYPE min(const DATA_TYPE x, const DATA_TYPE y){
    if (x < y) return x;
    return y;
}

/** Greater of two values */
template <typename DATA_TYPE>
inline DATA_TYPE max(const DATA_TYPE x, const DATA_TYPE y){
    if (x > y) return x;
    return y;
}

vec2 min(const vec2 u, const vec2 v);
vec2 max(const vec2 u, const vec2 v);
vec3 min(const vec3 u, const vec3 v);
vec3 max(const vec3 u, const vec3 v);
vec4 min(const vec4 u, const vec4 v);
vec4 max(const vec4 u, const vec4 v);

/** Clamp x into [lower, upper] */
template <typename DATA_TYPE>
inline DATA_TYPE clamp(const DATA_TYPE x, const float lower, const float upper){
    const DATA_TYPE capped = min(x, DATA_TYPE(upper));
    return max(capped, DATA_TYPE(lower));
}

/** Clamp x into [0, 1] */
#define saturate(x) clamp((x), 0, 1)

int signP(const int x);     /**< +1 for x >= 0, -1 otherwise */
int signN(const int x);     /**< +1 for x > 0, -1 otherwise */
int sign(const int x);      /**< -1, 0 or +1 */
float sign(const float x);  /**< +1 for x >= 0, -1 otherwise */
vec2 sign(const vec2 &v);
vec3 sign(const vec3 &v);
vec4 sign(const vec4 &v);

float smoothstep(const float edge0, const float edge1, const float x);

/** Square of x */
template <typename DATA_TYPE>
inline DATA_TYPE sqr(const DATA_TYPE x){
    return x * x;
}

vec2 normalize(const vec2 &v);
vec3 normalize(const vec3 &v);
vec4 normalize(const vec4 &v);

float length(const vec2 &v);
float length(const vec3 &v);
float length(const vec4 &v);

float lengthSqr(const vec2 &v);
float lengthSqr(const vec3 &v);
float lengthSqr(const vec4 &v);

/** Cross product of two 3D vectors */
vec3 cross(const vec3 &u, const vec3 &v);

/** Shared-exponent RGBE bytes to linear RGB */
vec3 rgbeToRGB(unsigned char *rgbe);

/** Pack a [0,1] vec4 into 4 bytes: R lowest byte for toRGBA, B lowest for toBGRA, A highest. @{ */
unsigned int toRGBA(const vec4 &u);
unsigned int toBGRA(const vec4 &u);
//@}

/** 2x2 matrix */
struct mat2 {
    float elem[2][2];

    mat2(){}
    mat2(const float m00, const float m01,
         const float m10, const float m11){
        elem[0][0] = m00;
        elem[0][1] = m01;
        elem[1][0] = m10;
        elem[1][1] = m11;
    }
    mat2(const vec2 &v0, const vec2 &v1){
        elem[0][0] = v0.x;
        elem[0][1] = v0.y;
        elem[1][0] = v1.x;
        elem[1][1] = v1.y;
    }

    operator const float *() const { return reinterpret_cast<const float *>(elem); }
};

mat2 operator + (const mat2 &m, const mat2 &n);
mat2 operator - (const mat2 &m, const mat2 &n);
mat2 operator - (const mat2 &m);
mat2 operator * (const mat2 &m, const mat2 &n);
vec2 operator * (const mat2 &m, const vec2 &v);
mat2 operator * (const mat2 &m, const float x);

mat2 transpose(const mat2 &m);

/** 3x3 matrix */
struct mat3 {
    float elem[3][3];

    mat3(){}
    mat3(const float m00, const float m01, const float m02,
         const float m10, const float m11, const float m12,
         const float m20, const float m21, const float m22){
        elem[0][0] = m00;
        elem[0][1] = m01;
        elem[0][2] = m02;
        elem[1][0] = m10;
        elem[1][1] = m11;
        elem[1][2] = m12;
        elem[2][0] = m20;
        elem[2][1] = m21;
        elem[2][2] = m22;
    }
    mat3(const vec3 &v0, const vec3 &v1, const vec3 &v2){
        elem[0][0] = v0.x;
        elem[0][1] = v0.y;
        elem[0][2] = v0.z;
        elem[1][0] = v1.x;
        elem[1][1] = v1.y;
        elem[1][2] = v1.z;
        elem[2][0] = v2.x;
        elem[2][1] = v2.y;
        elem[2][2] = v2.z;
    }

    vec3 &getRow(const unsigned int index){ return *(reinterpret_cast<vec3 *>(elem[index])); }

    operator const float *() const { return reinterpret_cast<const float *>(elem); }
};

mat3 operator + (const mat3 &m, const mat3 &n);
mat3 operator - (const mat3 &m, const mat3 &n);
mat3 operator - (const mat3 &m);
mat3 operator * (const mat3 &m, const mat3 &n);
vec3 operator * (const mat3 &m, const vec3 &v);
mat3 operator * (const mat3 &m, const float x);

mat3 transpose(const mat3 &m);
/** Inverse (no singular check) */
mat3 operator ! (const mat3 &m);

/** 4x4 matrix */
struct mat4 {
    float elem[4][4];

    mat4(){}
    mat4(const float m00, const float m01, const float m02, const float m03,
         const float m10, const float m11, const float m12, const float m13,
         const float m20, const float m21, const float m22, const float m23,
         const float m30, const float m31, const float m32, const float m33){
        elem[0][0] = m00;
        elem[0][1] = m01;
        elem[0][2] = m02;
        elem[0][3] = m03;
        elem[1][0] = m10;
        elem[1][1] = m11;
        elem[1][2] = m12;
        elem[1][3] = m13;
        elem[2][0] = m20;
        elem[2][1] = m21;
        elem[2][2] = m22;
        elem[2][3] = m23;
        elem[3][0] = m30;
        elem[3][1] = m31;
        elem[3][2] = m32;
        elem[3][3] = m33;
    }
    mat4(const vec4 &v0, const vec4 &v1, const vec4 &v2, const vec4 &v3){
        setRow(0, v0);
        setRow(1, v1);
        setRow(2, v2);
        setRow(3, v3);
    }

    vec3 getRightVec()   const { return vec3{elem[0][0], elem[0][1], elem[0][2]}; }
    vec3 getUpVec()      const { return vec3{elem[1][0], elem[1][1], elem[1][2]}; }
    vec3 getForwardVec() const { return vec3{elem[2][0], elem[2][1], elem[2][2]}; }

    operator const float *() const { return reinterpret_cast<const float *>(elem); }

    /** this = this * translation(v) */
    void translate(const vec3 &v);

    static mat4 scale(const vec3 &v);
    static mat4 translation(const vec3 &v);
    static mat4 rotationX(const float angle);
    static mat4 rotationY(const float angle);
    static mat4 rotationZ(const float angle);

    void setCol0(const vec4 &v){ setCol(0, v); }
    void setCol1(const vec4 &v){ setCol(1, v); }
    void setCol2(const vec4 &v){ setCol(2, v); }
    void setCol3(const vec4 &v){ setCol(3, v); }

    vec4 getRow(int row) const {
        return vec4(elem[row][0], elem[row][1], elem[row][2], elem[row][3]);
    }
    void setRow(int idx, const vec4 &row) {
        float *dst = elem[idx];
        dst[0] = row.x;
        dst[1] = row.y;
        dst[2] = row.z;
        dst[3] = row.w;
    }

    vec4 getCol0() const { return getCol(0); }
    vec4 getCol1() const { return getCol(1); }
    vec4 getCol2() const { return getCol(2); }
    vec4 getCol3() const { return getCol(3); }

    /** Element at column c, row r */
    void setElem(int c, int r, float el) {
        elem[r][c] = el;
    }
    float getElem(int c, int r) const {
        return elem[r][c];
    }

    static mat4 identity();
    vec3 getTranslation() const { return vec3{elem[0][3], elem[1][3], elem[2][3]}; }
    void setTranslation(const vec3 &tr) {
        setCol3(vec4(tr, elem[3][3]));
    }

private:
    void setCol(int c, const vec4 &v){
        elem[0][c] = v.x; elem[1][c] = v.y; elem[2][c] = v.z; elem[3][c] = v.w;
    }
    vec4 getCol(int c) const {
        return vec4(elem[0][c], elem[1][c], elem[2][c], elem[3][c]);
    }
};

mat4 operator + (const mat4 &m, const mat4 &n);
mat4 operator - (const mat4 &m, const mat4 &n);
mat4 operator - (const mat4 &m);
mat4 operator * (const mat4 &m, const mat4 &n);
vec4 operator * (const mat4 &m, const vec4 &v);
mat4 operator * (const mat4 &m, const float x);

mat4 transpose(const mat4 &m);
/** Inverse (no singular check; see inverseMat4) */
mat4 operator ! (const mat4 &m);

/** 2x2 rotation by angle (radians) */
mat2 rotate2(const float angle);

/** Rotations about the principal axes, and compositions. @{ */
mat3 rotateX3(const float angle);
mat3 rotateY3(const float angle);
mat3 rotateZ3(const float angle);
mat3 rotateXY3(const float angleX, const float angleY);
mat3 rotateZXY3(const float angleX, const float angleY, const float angleZ);

mat4 rotateX4(const float angle);
mat4 rotateY4(const float angle);
mat4 rotateZ4(const float angle);
mat4 rotateXY4(const float angleX, const float angleY);
mat4 rotateZXY4(const float angleX, const float angleY, const float angleZ);
//@}

/** 4x4 translation matrix */
mat4 translate(const float x, const float y, const float z);
mat4 translate(const vec3 &v);

/** Orthographic projection */
mat4 orthoMatrix(const float left, const float right, const float top, const float bottom, const float zNear, const float zFar, const bool d3dStyle);

/** Perspective projection from a horizontal (X) or vertical (Y) field of view */
mat4 perspectiveMatrixX(const float fov, const int width, const int height, const float zNear, const float zFar, const bool d3dStyle);
mat4 perspectiveMatrixY(const float fov, const int width, const int height, const float zNear, const float zFar, const bool d3dStyle);

/** Perspective projection from frustum planes */
mat4 frustumProjMatrix(const float left, const float right, const float bottom, const float top, const float near, const float far);

/** Inverse of a 4x4 matrix; identity if |det| < 1e-12 */
mat4 inverseMat4(const mat4 &m);

/** Planar shadow projection for plane (normal, offset) and a point light */
mat4 shadowMatrix(const vec3 &planeNormal, const float planeOffset, const vec3 &lightPos);

/** Reflection across the plane dot(normal, p) + offset = 0 */
mat4 mirrorMatrix(const vec3 &planeNormal, const float planeOffset);

/** View matrix for one cubemap face (0..5; larger values give face 5) */
mat4 cubemapModelviewMatrix(const unsigned int face);

/** 90 degree square projection for cubemap rendering */
mat4 cubemapProjectionMatrix(const float zNear, const float zFar, const bool d3dStyle);

/** View matrix looking from a point toward a target, +Y up */
mat4 lookAt(const vec3 &from, const vec3 &at);

/** Copies row 3 over row 2 so z == w after projection (geometry sits on the far plane) */
mat4 pegToFarPlane(const mat4 &m);

/** Identity matrices. @{ */
mat2 identity2();
mat3 identity3();
mat4 identity4();
//@}

/** Scaling matrices. @{ */
mat2 scale2(const float x, const float y);
mat3 scale3(const float x, const float y, const float z);
mat4 scale4(const float x, const float y, const float z);
//@}

using int4 = ivec4;

using float2x2 = mat2;
using float3x3 = mat3;
using float4x4 = mat4;

#endif // _VECTOR_H_
