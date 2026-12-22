// Black-box pins for the GameOS vector/matrix math (GameOS/gameos/utils/vec.h).
//
// Written from the public header and from standard vector/matrix definitions;
// the expected values below were pinned against the implementation in place
// before its clean-room rewrite (INFRA-06.2 S7) and must stay green across it.
// Matrices are row-major and multiply column vectors.

#include "doctest.h"
#include "utils/vec.h"

#include <cmath>
#include <cstring>

namespace {

constexpr float kTol = 2e-5f;

bool near(float a, float b, float tol = kTol){ return std::fabs(a - b) <= tol; }

bool nearMat(const mat4 &m, const float (&e)[16], float tol = kTol){
    const float *p = m;
    for (int i = 0; i < 16; ++i)
        if (!near(p[i], e[i], tol)) return false;
    return true;
}

bool nearMat3(const mat3 &m, const float (&e)[9], float tol = kTol){
    const float *p = m;
    for (int i = 0; i < 9; ++i)
        if (!near(p[i], e[i], tol)) return false;
    return true;
}

bool nearVec3(const vec3 &v, float x, float y, float z, float tol = kTol){
    return near(v.x, x, tol) && near(v.y, y, tol) && near(v.z, z, tol);
}

bool isIdentity(const mat4 &m, float tol = kTol){
    const float e[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    return nearMat(m, e, tol);
}

unsigned short halfBits(float f){ return half(f).sh; }

}

TEST_CASE("gos_vec: vector arithmetic"){
    const vec2 a(1, 2), b(3, -4);
    CHECK(a + b == vec2(4, -2));
    CHECK(a - b == vec2(-2, 6));
    CHECK(a * b == vec2(3, -8));
    CHECK(b / a == vec2(3, -2));
    CHECK(a + 3.0f == vec2(4, 5));
    CHECK(a - 3.0f == vec2(-2, -1));
    CHECK(2.0f * a == vec2(2, 4));
    CHECK(a * 2.0f == vec2(2, 4));
    CHECK(-a == vec2(-1, -2));
    CHECK(vec2(8, 4) / 4.0f == vec2(2, 1));
    CHECK(a != b);
    vec2 c = a;
    c += b;  CHECK(c == vec2(4, -2));
    c -= b;  CHECK(c == a);
    c *= 3.0f;  CHECK(c == vec2(3, 6));
    c *= b;  CHECK(c == vec2(9, -24));
    c /= b;  CHECK(c == vec2(3, 6));
    c /= 3.0f;  CHECK(c == a);

    const vec3 p(1, 2, 3), q(4, 5, 6);
    CHECK(p + q == vec3(5, 7, 9));
    CHECK(q - p == vec3(3, 3, 3));
    CHECK(p * q == vec3(4, 10, 18));
    CHECK(q / p == vec3(4, 2.5f, 2));
    CHECK(p + 1.0f == vec3(2, 3, 4));
    CHECK(p - 1.0f == vec3(0, 1, 2));
    CHECK(-p == vec3(-1, -2, -3));
    CHECK(0.5f * q == vec3(2, 2.5f, 3));
    CHECK(vec3(2, 4, 8) / 2.0f == vec3(1, 2, 4));
    vec3 r = p;
    r += q;  CHECK(r == vec3(5, 7, 9));
    r -= q;  CHECK(r == p);
    r *= 2.0f;  CHECK(r == vec3(2, 4, 6));
    r *= q;  CHECK(r == vec3(8, 20, 36));
    r /= q;  CHECK(r == vec3(2, 4, 6));
    r /= 2.0f;  CHECK(r == p);
    CHECK(p != q);

    const vec4 s(1, 2, 3, 4), t(2, 4, 8, 16);
    CHECK(s + t == vec4(3, 6, 11, 20));
    CHECK(t - s == vec4(1, 2, 5, 12));
    CHECK(s * t == vec4(2, 8, 24, 64));
    CHECK(t / s == vec4(2, 2, 8.0f / 3.0f, 4));
    CHECK(s + 1.0f == vec4(2, 3, 4, 5));
    CHECK(s - 1.0f == vec4(0, 1, 2, 3));
    CHECK(-s == vec4(-1, -2, -3, -4));
    CHECK(2.0f * s == vec4(2, 4, 6, 8));
    CHECK(t / 2.0f == vec4(1, 2, 4, 8));
    vec4 u = s;
    u += t;  CHECK(u == vec4(3, 6, 11, 20));
    u -= t;  CHECK(u == s);
    u *= 2.0f;  CHECK(u == vec4(2, 4, 6, 8));
    u *= s;  CHECK(u == vec4(2, 8, 18, 32));
    u /= s;  CHECK(u == vec4(2, 4, 6, 8));
    u /= 2.0f;  CHECK(u == s);
    CHECK(s != t);
}

TEST_CASE("gos_vec: constructors and swizzles"){
    CHECK(vec2() == vec2(0, 0));
    CHECK(vec3() == vec3(0, 0, 0));
    CHECK(vec4() == vec4(0, 0, 0, 0));
    CHECK(vec3(7.0f) == vec3(7, 7, 7));
    CHECK(vec3(vec2(1, 2), 3) == vec3(1, 2, 3));
    CHECK(vec4(vec2(1, 2), 3, 4) == vec4(1, 2, 3, 4));
    CHECK(vec4(vec2(1, 2), vec2(3, 4)) == vec4(1, 2, 3, 4));
    CHECK(vec4(vec3(1, 2, 3), 4) == vec4(1, 2, 3, 4));
    CHECK(vec4(vec3(1, 2, 3)) == vec4(1, 2, 3, 0));
    const vec4 v(1, 2, 3, 4);
    CHECK(v.xyz() == vec3(1, 2, 3));
    CHECK(v.xzy() == vec3(1, 3, 2));
    CHECK(v.zyx() == vec3(3, 2, 1));
    CHECK(v.zxyw() == vec4(3, 1, 2, 4));
    const float *f = v;
    CHECK(f[3] == 4);
    const ivec4 iv(5);
    const int *ip = iv;
    CHECK(ip[0] == 5);
    CHECK(ip[3] == 5);
}

TEST_CASE("gos_vec: dot, length, normalize, cross"){
    CHECK(dot(vec2(1, 2), vec2(3, 4)) == 11);
    CHECK(dot(vec3(1, 2, 3), vec3(4, 5, 6)) == 32);
    CHECK(dot(vec4(1, 2, 3, 4), vec4(5, 6, 7, 8)) == 70);
    CHECK(length(vec2(3, 4)) == 5);
    CHECK(length(vec3(2, 3, 6)) == 7);
    CHECK(near(length(vec4(1, 1, 1, 1)), 2));
    CHECK(lengthSqr(vec3(2, 3, 6)) == 49);
    const vec3 n = normalize(vec3(3, 0, 4));
    CHECK(nearVec3(n, 0.6f, 0, 0.8f));
    CHECK(near(length(normalize(vec4(1, 2, 3, 4))), 1));
    CHECK(near(length(normalize(vec2(-5, 12))), 1));
    CHECK(cross(vec3(1, 2, 3), vec3(4, 5, 6)) == vec3(-3, 6, -3));
    CHECK(cross(vec3(1, 0, 0), vec3(0, 1, 0)) == vec3(0, 0, 1));
}

TEST_CASE("gos_vec: lerp, min, max, clamp, sign, smoothstep"){
    CHECK(near(vec_lerp(2, 6, 0.25f), 3));
    CHECK(near(lerp(vec3(0), vec3(2, 4, 6), 0.5f).z, 3));
    CHECK(lerp(vec2(0, 10), vec2(10, 20), 0) == vec2(0, 10));
    CHECK(near(lerp(vec4(0), vec4(8), 0.25f).w, 2));
    CHECK(min(vec3(1, 5, 3), vec3(2, 4, 6)) == vec3(1, 4, 3));
    CHECK(max(vec3(1, 5, 3), vec3(2, 4, 6)) == vec3(2, 5, 6));
    CHECK(min(vec2(1, 5), vec2(2, 4)) == vec2(1, 4));
    CHECK(max(vec4(1, 5, 3, 0), vec4(2, 4, 6, -1)) == vec4(2, 5, 6, 0));
    CHECK(min(3, 4) == 3);
    CHECK(max(3.5f, 4.5f) == 4.5f);
    CHECK(clamp(5.0f, 0, 1) == 1);
    CHECK(clamp(-5.0f, 0, 1) == 0);
    CHECK(clamp(vec3(5, -5, 0.5f), 0, 1) == vec3(1, 0, 0.5f));
    CHECK(sCurve(0.5f) == 0.5f);

    CHECK(sign(-3) == -1);
    CHECK(sign(0) == 0);
    CHECK(sign(5) == 1);
    CHECK(signP(-1) == -1);
    CHECK(signP(0) == 1);
    CHECK(signP(1) == 1);
    CHECK(signN(-1) == -1);
    CHECK(signN(0) == -1);
    CHECK(signN(1) == 1);
    CHECK(sign(-2.0f) == -1);
    CHECK(sign(0.0f) == 1);
    CHECK(sign(2.0f) == 1);
    CHECK(sign(vec3(-1, 0, 2)) == vec3(-1, 1, 1));
    CHECK(sign(vec2(-1, 3)) == vec2(-1, 1));
    CHECK(sign(vec4(-1, 0, 2, -9)) == vec4(-1, 1, 1, -1));

    CHECK(near(smoothstep(0, 1, 0.25f), 0.15625f));
    CHECK(smoothstep(0, 1, -1) == 0);
    CHECK(smoothstep(0, 1, 2) == 1);
    CHECK(near(smoothstep(2, 4, 3), 0.5f));
}

TEST_CASE("gos_vec: colour packing"){
    unsigned char rgbe[4] = {128, 64, 32, 129};
    CHECK(nearVec3(rgbeToRGB(rgbe), 1, 0.5f, 0.25f));
    unsigned char zero[4] = {128, 64, 32, 0};
    CHECK(nearVec3(rgbeToRGB(zero), 0, 0, 0));
    CHECK(toRGBA(vec4(1, 0.5f, 0.25f, 0)) == 0x003f7fffu);
    CHECK(toBGRA(vec4(1, 0.5f, 0.25f, 0)) == 0x00ff7f3fu);
    CHECK(toRGBA(vec4(0.5f, 0.5f, 0.5f, 0.5f)) == 0x7f7f7f7fu);
    CHECK(toRGBA(vec4(0.1f, 0.2f, 0.3f, 0.4f)) == 0x664c3319u);
    CHECK(toBGRA(vec4(0.1f, 0.2f, 0.3f, 0.4f)) == 0x6619334cu);
    CHECK(toRGBA(vec4(1, 1, 1, 1)) == 0xffffffffu);
    CHECK(toRGBA(vec4(0, 0, 0, 0)) == 0u);
}

TEST_CASE("gos_vec: half conversion"){
    CHECK(halfBits(0.0f) == 0x0000);
    CHECK(halfBits(-0.0f) == 0x8000);
    CHECK(halfBits(1.0f) == 0x3c00);
    CHECK(halfBits(-2.0f) == 0xc000);
    CHECK(halfBits(1.5f) == 0x3e00);
    CHECK(halfBits(65504.0f) == 0x7bff);
    CHECK(halfBits(65520.0f) == 0x7c00);          // rounds up into infinity
    CHECK(halfBits(1e10f) == 0x7c00);
    CHECK(halfBits(-1e10f) == 0xfc00);
    CHECK(halfBits(HUGE_VALF) == 0x7c00);
    CHECK(halfBits(5.960464477539063e-8f) == 0x0001);   // smallest subnormal
    CHECK(halfBits(6.103515625e-5f) == 0x0400);         // smallest normal
    CHECK(halfBits(1e-8f) == 0x0000);
    CHECK(halfBits(-1e-8f) == 0x8000);
    const unsigned short nan = halfBits(std::nanf(""));
    CHECK((nan & 0x7c00) == 0x7c00);
    CHECK((nan & 0x03ff) != 0);

    CHECK(float(half(1.5f)) == 1.5f);
    CHECK(float(half(-0.25f)) == -0.25f);
    CHECK(float(half(0.0f)) == 0.0f);
    CHECK(std::signbit(float(half(-0.0f))));
    CHECK(std::isinf(float(half(1e10f))));
    CHECK(std::isnan(float(half(std::nanf("")))));
    half h;
    h.sh = 0x0001;
    CHECK(float(h) == 5.960464477539063e-8f);
    h.sh = 0x03ff;
    CHECK(near(float(h), 6.097555e-5f, 1e-10f));
    h.sh = 0x7bff;
    CHECK(float(h) == 65504.0f);
    h.sh = 0xfc00;
    CHECK(float(h) == -HUGE_VALF);

    // every half value survives a trip through float
    for (unsigned b = 0; b < 0x10000; ++b){
        half x;
        x.sh = static_cast<unsigned short>(b);
        const float f = x;
        if (std::isnan(f)){
            CHECK((halfBits(f) & 0x7c00) == 0x7c00);
        } else {
            CHECK(halfBits(f) == b);
        }
    }
}

TEST_CASE("gos_vec: matrix algebra"){
    const mat4 g(2, 0, 1, 3,
                 1, 3, 0, 1,
                 0, 1, 4, 2,
                 1, 0, 2, 5);
    const vec4 gv = g * vec4(1, 2, 3, 4);
    CHECK(gv == vec4(17, 11, 22, 27));
    CHECK(isIdentity(identity4()));
    CHECK(isIdentity(mat4::identity()));
    const float gArr[16] = {2, 0, 1, 3, 1, 3, 0, 1, 0, 1, 4, 2, 1, 0, 2, 5};
    CHECK(nearMat(g * identity4(), gArr));
    CHECK(nearMat(identity4() * g, gArr));
    CHECK(isIdentity(identity4() * identity4()));
    const mat4 gt = transpose(g);
    CHECK(gt.elem[0][1] == 1);
    CHECK(gt.elem[1][0] == 0);
    CHECK(gt.elem[3][2] == 2);
    CHECK(transpose(gt).elem[2][3] == g.elem[2][3]);
    const mat4 sum = g + g;
    CHECK(sum.elem[3][3] == 10);
    const mat4 diff = g - g;
    CHECK(diff.elem[1][1] == 0);
    CHECK((-g).elem[0][0] == -2);
    CHECK((g * 2.0f).elem[2][2] == 8);

    // product of two known matrices
    const mat4 a(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
    const mat4 ab = a * a;
    const float expected[16] = {90, 100, 110, 120, 202, 228, 254, 280,
                                314, 356, 398, 440, 426, 484, 542, 600};
    CHECK(nearMat(ab, expected, 1e-3f));

    // inverse
    const float invExpected[16] = {0.7352941f, -0.01470588f, 0.04411765f, -0.4558823f,
                                   -0.1764706f, 0.3235294f, 0.02941176f, 0.02941176f,
                                   0.1470588f, -0.1029412f, 0.3088235f, -0.1911765f,
                                   -0.2058824f, 0.04411765f, -0.1323529f, 0.3676471f};
    CHECK(nearMat(inverseMat4(g), invExpected, 1e-5f));
    CHECK(nearMat(!g, invExpected, 1e-5f));
    CHECK(isIdentity(g * inverseMat4(g), 1e-5f));
    CHECK(isIdentity(inverseMat4(g) * g, 1e-5f));
    CHECK(isIdentity(inverseMat4(a)));                  // singular: identity
    CHECK(isIdentity(inverseMat4(scale4(1e-5f, 1e-5f, 1e-5f))));   // |det| below the 1e-12 cut
    const mat4 smallButOk = inverseMat4(scale4(1e-3f, 1e-3f, 1e-3f));
    CHECK(near(smallButOk.elem[0][0], 1000.0f, 0.5f));

    // mat3
    const mat3 g3(2, 0, 1, 1, 3, 0, 0, 1, 4);
    const vec3 g3v = g3 * vec3(1, 2, 3);
    CHECK(nearVec3(g3v, 5, 7, 14));
    const float inv3[9] = {0.48f, 0.04f, -0.12f, -0.16f, 0.32f, 0.04f, 0.04f, -0.08f, 0.24f};
    CHECK(nearMat3(!g3, inv3));
    const mat3 prod3 = g3 * !g3;
    const float id3[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    CHECK(nearMat3(prod3, id3, 1e-5f));
    CHECK(transpose(g3).elem[0][1] == 1);
    CHECK((g3 + g3).elem[2][2] == 8);
    CHECK((g3 - g3).elem[1][1] == 0);
    CHECK((-g3).elem[1][1] == -3);
    CHECK((g3 * 3.0f).elem[1][1] == 9);
    CHECK((identity3() * g3).elem[2][1] == 1);
    CHECK(g3.elem[0][2] == 1);
    mat3 rowed = g3;
    rowed.getRow(1).x = 9;
    CHECK(rowed.elem[1][0] == 9);

    // mat2
    const mat2 m2(1, 2, 3, 4);
    const vec2 m2v = m2 * vec2(1, 1);
    CHECK(m2v == vec2(3, 7));
    const mat2 sq = m2 * m2;
    CHECK(sq.elem[0][0] == 7);
    CHECK(sq.elem[0][1] == 10);
    CHECK(sq.elem[1][0] == 15);
    CHECK(sq.elem[1][1] == 22);
    CHECK(transpose(m2).elem[0][1] == 3);
    CHECK((m2 + m2).elem[1][1] == 8);
    CHECK((m2 - m2).elem[0][1] == 0);
    CHECK((-m2).elem[0][0] == -1);
    CHECK((m2 * 2.0f).elem[1][0] == 6);
    CHECK(identity2().elem[1][1] == 1);
    CHECK(identity2().elem[0][1] == 0);
    CHECK(scale2(2, 3).elem[1][1] == 3);
    CHECK(scale3(2, 3, 4).elem[2][2] == 4);
}

TEST_CASE("gos_vec: mat4 accessors"){
    mat4 m(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
    CHECK(m.getRightVec() == vec3(1, 2, 3));
    CHECK(m.getUpVec() == vec3(5, 6, 7));
    CHECK(m.getForwardVec() == vec3(9, 10, 11));
    CHECK(m.getRow(2) == vec4(9, 10, 11, 12));
    CHECK(m.getCol0() == vec4(1, 5, 9, 13));
    CHECK(m.getCol3() == vec4(4, 8, 12, 16));
    CHECK(m.getTranslation() == vec3(4, 8, 12));
    CHECK(m.getElem(1, 2) == 10);
    m.setElem(1, 2, 99);
    CHECK(m.elem[2][1] == 99);
    m.setRow(0, vec4(0, 0, 0, 1));
    CHECK(m.getRow(0) == vec4(0, 0, 0, 1));
    m.setCol1(vec4(-1, -2, -3, -4));
    CHECK(m.getCol1() == vec4(-1, -2, -3, -4));
    m.setTranslation(vec3(7, 8, 9));
    CHECK(m.getTranslation() == vec3(7, 8, 9));
    CHECK(m.elem[3][3] == 16);
    const mat4 rows(vec4(1, 2, 3, 4), vec4(5, 6, 7, 8), vec4(9, 10, 11, 12), vec4(13, 14, 15, 16));
    CHECK(rows.elem[2][1] == 10);
    m.setCol0(vec4(1, 2, 3, 4));
    CHECK(m.elem[2][0] == 3);
    m.setCol2(vec4(5, 6, 7, 8));
    CHECK(m.elem[3][2] == 8);
    m.setCol3(vec4(9, 9, 9, 9));
    CHECK(m.getCol3() == vec4(9, 9, 9, 9));
    CHECK(m.getCol2() == vec4(5, 6, 7, 8));
}

TEST_CASE("gos_vec: translate, scale, rotations"){
    const float trans[16] = {1, 0, 0, 2, 0, 1, 0, 3, 0, 0, 1, 4, 0, 0, 0, 1};
    CHECK(nearMat(translate(2, 3, 4), trans));
    CHECK(nearMat(translate(vec3(2, 3, 4)), trans));
    CHECK(nearMat(mat4::translation(vec3(2, 3, 4)), trans));
    const float scl[16] = {2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 0, 0, 0, 1};
    CHECK(nearMat(scale4(2, 3, 4), scl));
    CHECK(nearMat(mat4::scale(vec3(2, 3, 4)), scl));

    // translate() multiplies on the right
    mat4 m(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
    m.translate(vec3(100, 200, 300));
    const float post[16] = {1, 2, 3, 1404, 5, 6, 7, 3808, 9, 10, 11, 6212, 13, 14, 15, 8616};
    CHECK(nearMat(m, post, 1e-2f));
    mat4 idm = identity4();
    idm.translate(vec3(1, 2, 3));
    const float t123[16] = {1, 0, 0, 1, 0, 1, 0, 2, 0, 0, 1, 3, 0, 0, 0, 1};
    CHECK(nearMat(idm, t123));

    const float c = 0.8775826f, s = 0.4794255f;   // cos / sin of 0.5
    const float rx[16] = {1, 0, 0, 0, 0, c, -s, 0, 0, s, c, 0, 0, 0, 0, 1};
    const float ry[16] = {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1};
    const float rz[16] = {c, -s, 0, 0, s, c, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    CHECK(nearMat(rotateX4(0.5f), rx));
    CHECK(nearMat(rotateY4(0.5f), ry));
    CHECK(nearMat(rotateZ4(0.5f), rz));
    CHECK(nearMat(mat4::rotationX(0.5f), rx));
    CHECK(nearMat(mat4::rotationY(0.5f), ry));
    CHECK(nearMat(mat4::rotationZ(0.5f), rz));
    const float rx3[9] = {1, 0, 0, 0, c, -s, 0, s, c};
    const float ry3[9] = {c, 0, -s, 0, 1, 0, s, 0, c};
    const float rz3[9] = {c, -s, 0, s, c, 0, 0, 0, 1};
    CHECK(nearMat3(rotateX3(0.5f), rx3));
    CHECK(nearMat3(rotateY3(0.5f), ry3));
    CHECK(nearMat3(rotateZ3(0.5f), rz3));
    const mat2 r2 = rotate2(0.5f);
    CHECK(near(r2.elem[0][0], c));
    CHECK(near(r2.elem[0][1], -s));
    CHECK(near(r2.elem[1][0], s));
    CHECK(near(r2.elem[1][1], c));

    const float xy3[9] = {0.8775826f, 0, -0.4794255f,
                          -0.1416799f, 0.9553365f, -0.2593434f,
                          0.4580127f, 0.2955202f, 0.8383867f};
    CHECK(nearMat3(rotateXY3(0.3f, 0.5f), xy3));
    const float zxy3[9] = {0.7624849f, -0.6154447f, -0.1996113f,
                           0.4569914f, 0.7306817f, -0.5072111f,
                           0.4580127f, 0.2955202f, 0.8383867f};
    CHECK(nearMat3(rotateZXY3(0.3f, 0.5f, 0.7f), zxy3));
    const float xy4[16] = {0.8775826f, 0, -0.4794255f, 0,
                           -0.1416799f, 0.9553365f, -0.2593434f, 0,
                           0.4580127f, 0.2955202f, 0.8383867f, 0,
                           0, 0, 0, 1};
    CHECK(nearMat(rotateXY4(0.3f, 0.5f), xy4));
    const float zxy4[16] = {0.7624849f, -0.6154447f, -0.1996113f, 0,
                            0.4569914f, 0.7306817f, -0.5072111f, 0,
                            0.4580127f, 0.2955202f, 0.8383867f, 0,
                            0, 0, 0, 1};
    CHECK(nearMat(rotateZXY4(0.3f, 0.5f, 0.7f), zxy4));

    // a rotation is orthonormal: R * R^T = I, det = 1
    const mat4 r = rotateZXY4(1.1f, -0.4f, 2.3f);
    CHECK(isIdentity(r * transpose(r), 1e-5f));
    CHECK(isIdentity(rotateX4(0)));
}

TEST_CASE("gos_vec: projections"){
    const float ortho0[16] = {0.5f, 0, 0, 0, 0, 1, 0, 0, 0, 0, -0.2105263f, -1.105263f, 0, 0, 0, 1};
    CHECK(nearMat(orthoMatrix(-2, 2, 1, -1, 0.5f, 10, false), ortho0));
    const float ortho1[16] = {0.5f, 0, 0, 0, 0, 1, 0, 0, 0, 0, -0.1052632f, -0.05263158f, 0, 0, 0, 1};
    CHECK(nearMat(orthoMatrix(-2, 2, 1, -1, 0.5f, 10, true), ortho1));

    const float px0[16] = {1.461696f, 0, 0, 0, 0, 1.948928f, 0, 0, 0, 0, 1.01005f, -1.005025f, 0, 0, 1, 0};
    const float px1[16] = {1.461696f, 0, 0, 0, 0, 1.948928f, 0, 0, 0, 0, 1.005025f, -0.5025126f, 0, 0, 1, 0};
    const float py0[16] = {1.096272f, 0, 0, 0, 0, 1.461696f, 0, 0, 0, 0, 1.01005f, -1.005025f, 0, 0, 1, 0};
    const float py1[16] = {1.096272f, 0, 0, 0, 0, 1.461696f, 0, 0, 0, 0, 1.005025f, -0.5025126f, 0, 0, 1, 0};
    CHECK(nearMat(perspectiveMatrixX(1.2f, 800, 600, 0.5f, 100, false), px0, 1e-4f));
    CHECK(nearMat(perspectiveMatrixX(1.2f, 800, 600, 0.5f, 100, true), px1, 1e-4f));
    CHECK(nearMat(perspectiveMatrixY(1.2f, 800, 600, 0.5f, 100, false), py0, 1e-4f));
    CHECK(nearMat(perspectiveMatrixY(1.2f, 800, 600, 0.5f, 100, true), py1, 1e-4f));

    const float frustum[16] = {1, 0, 0, 0, 0, 2, 0, 0, 0, 0, -1.040816f, -2.040816f, 0, 0, -1, 0};
    CHECK(nearMat(frustumProjMatrix(-1, 1, -0.5f, 0.5f, 1, 50), frustum, 1e-4f));
    // off-centre frustum carries the centre shift in the third column
    const mat4 off = frustumProjMatrix(0, 2, -1, 3, 1, 50);
    CHECK(near(off.elem[0][0], 1.0f));
    CHECK(near(off.elem[0][2], 1.0f));
    CHECK(near(off.elem[1][1], 0.5f));
    CHECK(near(off.elem[1][2], 0.5f));

    const float cp0[16] = {1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1.01005f, -1.005025f, 0, 0, 1, 0};
    const float cp1[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1.005025f, -0.5025126f, 0, 0, 1, 0};
    CHECK(nearMat(cubemapProjectionMatrix(0.5f, 100, false), cp0, 1e-4f));
    CHECK(nearMat(cubemapProjectionMatrix(0.5f, 100, true), cp1, 1e-4f));

    // near plane lands on depth 0 (d3d) / -1 (gl) after the divide
    const vec4 nearPt = perspectiveMatrixY(1.0f, 4, 3, 2.0f, 20.0f, true) * vec4(0, 0, 2, 1);
    CHECK(near(nearPt.z / nearPt.w, 0.0f, 1e-5f));
    const vec4 farPt = perspectiveMatrixY(1.0f, 4, 3, 2.0f, 20.0f, false) * vec4(0, 0, 20, 1);
    CHECK(near(farPt.z / farPt.w, 1.0f, 1e-5f));
}

TEST_CASE("gos_vec: view, shadow, mirror, cubemap"){
    const float look[16] = {-0.8f, 0, -0.6f, 2.6f, 0, 1, 0, -2, 0.6f, 0, -0.8f, 1.8f, 0, 0, 0, 1};
    const mat4 view = lookAt(vec3(1, 2, 3), vec3(4, 2, -1));
    CHECK(nearMat(view, look, 1e-5f));
    // the eye maps to the origin, the target onto +z at its distance
    const vec4 eye = view * vec4(1, 2, 3, 1);
    CHECK(nearVec3(eye.xyz(), 0, 0, 0, 1e-5f));
    const vec4 tgt = view * vec4(4, 2, -1, 1);
    CHECK(nearVec3(tgt.xyz(), 0, 0, 5, 1e-5f));

    const float shadow[16] = {7, -1, 0, -2, 0, 2, 0, -10, 0, -3, 7, -6, 0, -1, 0, 5};
    CHECK(nearMat(shadowMatrix(vec3(0, 1, 0), 2, vec3(1, 5, 3)), shadow));
    // a point on the plane (y = -2) stays put once divided by w
    const vec4 onPlane = shadowMatrix(vec3(0, 1, 0), 2, vec3(1, 5, 3)) * vec4(4, -2, 6, 1);
    CHECK(nearVec3(onPlane.xyz() / onPlane.w, 4, -2, 6, 1e-4f));

    const float mirror[16] = {1, 0, 0, 0, 0, -1, 0, -4, 0, 0, 1, 0, 0, 0, 0, 1};
    CHECK(nearMat(mirrorMatrix(vec3(0, 1, 0), 2), mirror));
    const vec4 refl = mirrorMatrix(vec3(0, 1, 0), 2) * vec4(3, 5, 7, 1);
    CHECK(nearVec3(refl.xyz(), 3, -9, 7));

    const float face[6][16] = {
        {0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1},
        {0, 0, 1, 0, 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 0, 1},
        {1, 0, 0, 0, 0, 0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1},
        {1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1},
        {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1},
        {-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1},
    };
    for (unsigned f = 0; f < 6; ++f)
        CHECK(nearMat(cubemapModelviewMatrix(f), face[f]));
    CHECK(nearMat(cubemapModelviewMatrix(6), face[5]));
    CHECK(nearMat(cubemapModelviewMatrix(1000), face[5]));

    const mat4 src(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
    const float pegged[16] = {1, 2, 3, 4, 5, 6, 7, 8, 13, 14, 15, 16, 13, 14, 15, 16};
    CHECK(nearMat(pegToFarPlane(src), pegged, 0));
}

namespace {

// Relative-error pins against a long double reference. The bounds are the
// standard ones: a normwise inverse error of at most c * kappa * eps, and
// elementwise relative error of a few eps for the closed-form ortho matrix.

struct Lcg {
    unsigned long long s = 88172645463325252ull;
    float next(){
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        return (static_cast<int>((s >> 16) % 2000001ull) - 1000000) / 100000.0f;
    }
};

constexpr long double kEps = 1.1920929e-7L;

long double infNorm(int n, const long double *m){
    long double best = 0;
    for (int i = 0; i < n; ++i){
        long double row = 0;
        for (int j = 0; j < n; ++j) row += std::fabs(m[i * n + j]);
        if (row > best) best = row;
    }
    return best;
}

// Gauss-Jordan with partial pivoting in long double.
void referenceInverse(int n, const long double *m, long double *out){
    long double a[4][8];
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < 2 * n; ++j) a[i][j] = j < n ? m[i * n + j] : (j - n == i ? 1.0L : 0.0L);
    for (int c = 0; c < n; ++c){
        int p = c;
        for (int r = c + 1; r < n; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
        for (int j = 0; j < 2 * n; ++j){ const long double t = a[c][j]; a[c][j] = a[p][j]; a[p][j] = t; }
        const long double d = a[c][c];
        for (int j = 0; j < 2 * n; ++j) a[c][j] /= d;
        for (int r = 0; r < n; ++r){
            if (r == c) continue;
            const long double f = a[r][c];
            for (int j = 0; j < 2 * n; ++j) a[r][j] -= f * a[c][j];
        }
    }
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) out[i * n + j] = a[i][j + n];
}

// Worst normwise relative error of got against the exact inverse, in units of kappa * eps.
long double inverseErrorInKappaEps(int n, const float *in, const float *got, bool &usable){
    long double m[16], r[16];
    for (int i = 0; i < n * n; ++i) m[i] = in[i];
    referenceInverse(n, m, r);
    const long double kappa = infNorm(n, m) * infNorm(n, r);
    usable = kappa < 1e6L;
    long double err = 0;
    for (int i = 0; i < n * n; ++i){
        const long double d = std::fabs(static_cast<long double>(got[i]) - r[i]);
        if (d > err) err = d;
    }
    return err / infNorm(n, r) / (kappa * kEps);
}

}

TEST_CASE("gos_vec: inverse relative error is bounded by kappa * eps"){
    Lcg rng;
    int checked3 = 0, checked4 = 0;
    for (int it = 0; it < 4000; ++it){
        float v[16];
        for (float &x : v) x = rng.next();
        bool usable = false;

        const mat3 m3(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]);
        const mat3 i3 = !m3;
        const long double e3 = inverseErrorInKappaEps(3, v, &i3.elem[0][0], usable);
        if (usable){
            CHECK(e3 <= 2.0L);
            ++checked3;
        }

        const mat4 m4(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11], v[12], v[13], v[14], v[15]);
        const mat4 a = inverseMat4(m4), b = !m4;
        const long double ea = inverseErrorInKappaEps(4, v, &a.elem[0][0], usable);
        const long double eb = inverseErrorInKappaEps(4, v, &b.elem[0][0], usable);
        if (usable){
            CHECK(ea <= 2.0L);
            CHECK(eb <= 2.0L);
            ++checked4;
        }
    }
    CHECK(checked3 > 1000);
    CHECK(checked4 > 1000);
}

TEST_CASE("gos_vec: orthoMatrix entries are within 4 eps relative of the closed form"){
    Lcg rng;
    for (int it = 0; it < 4000; ++it){
        const float l = -1 - std::fabs(rng.next()), r = 1 + std::fabs(rng.next());
        const float t = 1 + std::fabs(rng.next()), b = -1;
        const float zn = 0.1f + std::fabs(rng.next()), zf = zn + 10 + std::fabs(rng.next());
        for (int d3 = 0; d3 < 2; ++d3){
            const mat4 o = orthoMatrix(l, r, t, b, zn, zf, d3 != 0);
            const long double w = static_cast<long double>(r) - l, h = static_cast<long double>(t) - b;
            const long double range = static_cast<long double>(zf) - zn;
            const long double ref[16] = {
                2.0L / w, 0, 0, -(static_cast<long double>(r) + l) / w,
                0, 2.0L / h, 0, -(static_cast<long double>(t) + b) / h,
                0, 0, d3 ? -1.0L / range : -2.0L / range,
                d3 ? static_cast<long double>(zn) / (static_cast<long double>(zn) - zf)
                   : (static_cast<long double>(zf) + zn) / (static_cast<long double>(zn) - zf),
                0, 0, 0, 1};
            const float *p = &o.elem[0][0];
            for (int i = 0; i < 16; ++i){
                if (ref[i] == 0){ CHECK(p[i] == 0); continue; }
                CHECK(std::fabs(static_cast<long double>(p[i]) - ref[i]) / std::fabs(ref[i]) <= 4 * kEps);
            }
        }
    }
}
