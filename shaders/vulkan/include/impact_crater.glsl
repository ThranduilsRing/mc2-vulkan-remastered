// glsl-studies sculpt/03_crater, terrain/11_impact_crater and volumes/19_shock_cells.
// Port: fresh simple-crater branch, scalloped rim, inverse-cube ejecta blanket,
// terrain radial rays, and the damped compression-cell jet. MC2 local units.
// MIT License
// Copyright (c) 2026 Gökay Aydoğan
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
float impactHash(vec2 p) {
    vec3 a = fract(vec3(p.xyx) * vec3(.1031, .1030, .0973));
    a += dot(a, a.yzx + 33.33);
    return fract((a.x + a.y) * a.z);
}
float impactNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p); f = f * f * (3. - 2. * f);
    return mix(mix(impactHash(i), impactHash(i + vec2(1, 0)), f.x),
        mix(impactHash(i + vec2(0, 1)), impactHash(i + 1.), f.x), f.y);
}
vec2 craterCentre(int i, float kind) {
    return kind < 3. ? vec2(0) : F.sizes.w * vec2(cos(float(i) * 2.4), sin(float(i) * 2.4));
}
float craterRadius(float kind) { return kind < 1.5 ? F.sizes.x : kind < 2.5 ? F.sizes.y : F.sizes.z; }
// Returns height and coverage. The small weapon craters use sculpt's simple morphology.
vec2 impactHeight(vec2 q, float kind) {
    float h = 0., cover = 0., R = craterRadius(kind);
    for (int i = 0; i < (kind < 3. ? 1 : 5); ++i) {
        vec2 p = q - craterCentre(i, kind), dir = p / max(length(p), 1e-6);
        float hi = impactNoise(dir * F.geology.x + .37), lo = impactNoise(dir * F.geology.y);
        float x = length(p) / (R * (1. + F.crater.z * (1.6 * lo + .4 * hi - 1.)));
        float rimH = R * F.crater.y * (.75 + .5 * hi);
        float inside = R * F.crater.x * (x * x - 1.) + rimH * pow(x, 4.);
        float fade = clamp((F.crater.w - x) / (F.crater.w - 1.), 0., 1.);
        float blanket = fade * fade / (x * x * x + 1e-3);
        float hum = F.relief.w * smoothstep(1., 1.2, x) * smoothstep(.02, .06, blanket) *
            (impactNoise(p / R * F.geology.z) - .5);
        float outside = rimH * blanket * (1. + hum);
        float k = max(rimH * .45, 1e-6), b = max(k - abs(inside - outside), 0.) / k;
        float height = min(inside, outside) - b * b * k * .25;
        float cv = 1. - smoothstep(.9, 1.45, x);
        h = h * (1. - cv) + height;
        cover = max(cover, max(cv, clamp(blanket, 0., 1.)));
    }
    return vec2(h, cover);
}
// Integrate only the box segment in front of scene depth: terrain/objects occlude the burst.
vec4 impactVolume(vec3 start, vec3 stepDir, float age, float kind) {
    float t = age / F.cells.w;
    if (t > 3.) return vec4(0);
    vec3 invRay = 1. / (mix(vec3(-1.), vec3(1.), greaterThanEqual(stepDir, vec3(0))) * max(abs(stepDir), vec3(1e-6)));
    vec3 a = (-1. - start) * invRay, b = (1. - start) * invRay;
    vec3 lo = min(a, b), hi = max(a, b);
    float enter = max(0., max(lo.x, max(lo.y, lo.z))), leave = min(hi.x, min(hi.y, hi.z));
    if (leave <= enter) return vec4(0);
    float stride = (leave - enter) / 16.;
    vec3 emission = vec3(0); float density = 0.;
    for (int j = 0; j < 16; ++j) {
        vec3 p = start + stepDir * (enter + (float(j) + .5) * stride);
        if (any(greaterThan(abs(p), vec3(1)))) continue;
        float z = -p.z;
        if (z < 0.) continue;
        for (int i = 0; i < (kind < 3. ? 1 : 5); ++i) {
            vec2 q = (p.xy - craterCentre(i, kind)) / craterRadius(kind);
            float x = z / craterRadius(kind), r = length(q);
            float phase = F.cells.x * x - F.cone.w * sin(F.motion.x * t);
            float radius = F.jet.x + F.jet.y * x + F.jet.z * (.5 + .5 * cos(phase)) * exp(-F.cells.y * x);
            float core = exp(-pow(r / max(F.jet.w, radius + t * F.motion.y), 2.));
            float cone = F.cone.x + F.cone.y * abs(fract(phase / 6.2831853) - .5) * 2.;
            float diamonds = exp(-pow((r - cone - t * F.motion.z) / F.cells.z, 2.)) * exp(-F.cone.z * x);
            vec3 plasma = kind == 2. ? vec3(F.warm.w, F.compression.w, F.effect.y) : vec3(F.effect.y, F.compression.w, F.warm.w);
            emission += core * (plasma + diamonds * F.compression.rgb) * exp(-t * F.motion.w) * stride;
            float fire = exp(-dot(q, q) / max(F.fire.w, t)) * exp(-pow(x - t * F.fire.x, 2.) * F.fire.y) * exp(-t * F.fire.z);
            emission += F.effect.x * fire * F.warm.rgb * stride;
            float noise = impactNoise(q * F.dust.y + vec2(x * F.dust.z, t));
            float smoke = exp(-dot(q, q) / max(.1, t)) * exp(-pow(x - t * F.dust.x, 2.)) * noise;
            density += F.effect.z * smoke * (1. - exp(-t * F.motion.w)) * exp(-t * F.dust.w) * stride;
            float spark = pow(max(0., cos(atan(q.y, q.x) * F.spark.x + noise)), F.spark.y) *
                exp(-pow(r - t * F.spark.z, 2.) * F.spark.w) * exp(-x * F.sparkColor.w - t * F.fire.z);
            emission += F.effect.w * spark * F.sparkColor.rgb * stride;
        }
    }
    return vec4(emission, density);
}
