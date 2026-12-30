// Band-limited audio resampler: round trip, identity, 8-bit centering and sweep aliasing.
#include "doctest.h"
#include "../../GameOS/gameos/audio_resample.h"
#include <cmath>
#include <complex>
#include <cstdio>
#include <vector>

namespace {
constexpr double kPi = 3.14159265358979323846;

void fft(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const auto w = std::polar(1.0, -2.0 * kPi / static_cast<double>(len));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> wn(1.0, 0.0);
            for (size_t k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * wn;
                a[i + k] = u + v; a[i + k + len / 2] = u - v; wn *= w;
            }
        }
    }
}

// Hann-windowed power split at splitHz: {below, above}.
std::pair<double, double> bandPower(const std::vector<float>& x, double rate, double splitHz) {
    size_t n = 1; while (n < x.size()) n <<= 1;
    std::vector<std::complex<double>> a(n);
    for (size_t i = 0; i < x.size(); ++i)
        a[i] = x[i] * (0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(x.size() - 1)));
    fft(a);
    double lo = 0, hi = 0;
    for (size_t k = 0; k < n / 2; ++k) {
        const double f = static_cast<double>(k) * rate / static_cast<double>(n);
        (f < splitHz ? lo : hi) += std::norm(a[k]);
    }
    return {lo, hi};
}

std::vector<float> sweep(int rate, double seconds, double f0, double f1) {
    const size_t n = static_cast<size_t>(rate * seconds);
    std::vector<float> x(n);
    double phase = 0;
    for (size_t i = 0; i < n; ++i) {
        const double f = f0 * std::pow(f1 / f0, static_cast<double>(i) / static_cast<double>(n));
        phase += 2.0 * kPi * f / rate;
        x[i] = static_cast<float>(0.5 * std::sin(phase));
    }
    return x;
}
}

TEST_CASE("AudioResample/same rate is a copy and length is floor(frames*dst/src)") {
    std::vector<float> in(1000);
    for (size_t i = 0; i < in.size(); ++i) in[i] = static_cast<float>(std::sin(0.01 * static_cast<double>(i)));
    CHECK(mc2audio::resampleAll(in.data(), in.size(), 1, 22050, 22050) == in);
    for (int src : {8000, 11025, 16000, 22050, 44100}) {
        const auto out = mc2audio::resampleAll(in.data(), in.size(), 1, src, 48000);
        CHECK(out.size() == in.size() * 48000ull / static_cast<unsigned>(src));
    }
}

TEST_CASE("AudioResample/8-bit silence stays exactly zero with proper unsigned centering") {
    CHECK(mc2audio::u8ToFloat(128) == 0.0f);
    CHECK(mc2audio::u8ToFloat(0) == -1.0f);
    std::vector<float> silence(5000, mc2audio::u8ToFloat(128));
    const auto out = mc2audio::resampleAll(silence.data(), silence.size(), 1, 22050, 48000);
    for (float v : out) REQUIRE(v == 0.0f);
}

TEST_CASE("AudioResample/streaming in odd chunks equals one-shot") {
    const auto in = sweep(22050, 0.5, 200, 9000);
    const auto whole = mc2audio::resampleAll(in.data(), in.size(), 1, 22050, 48000);
    mc2audio::Resampler r(22050, 48000, 1);
    std::vector<float> pieces;
    for (size_t i = 0; i < in.size();) {
        const size_t n = std::min<size_t>(997, in.size() - i);
        r.push(in.data() + i, n, pieces);
        i += n;
    }
    r.flush(pieces);
    CHECK(pieces == whole);
}

TEST_CASE("AudioResample/round trip 22050 -> 48000 -> 22050 keeps the in-band signal") {
    const size_t n = 22050;
    std::vector<float> in(n);
    for (size_t i = 0; i < n; ++i)
        in[i] = static_cast<float>(0.5 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / 22050.0) +
                                   0.25 * std::sin(2.0 * kPi * 6000.0 * static_cast<double>(i) / 22050.0));
    const auto up = mc2audio::resampleAll(in.data(), in.size(), 1, 22050, 48000);
    const auto back = mc2audio::resampleAll(up.data(), up.size(), 1, 48000, 22050);
    REQUIRE(back.size() >= n - 2);
    double err = 0, sig = 0;
    for (size_t i = 2000; i < n - 2000; ++i) {   // skip filter edge transients
        const double d = back[i] - in[i];
        err += d * d; sig += static_cast<double>(in[i]) * in[i];
    }
    const double db = 10.0 * std::log10(err / sig);
    std::printf("[AUDIO_TEST] round trip error %.1f dB\n", db);
    CHECK(db < -60.0);
}

TEST_CASE("AudioResample/sine sweep leaves energy above the source Nyquist below -60 dB") {
    for (int src : {22050, 11025, 44100}) {
        const double nyq = src / 2.0;
        const auto in = sweep(src, 3.0, 100.0, nyq * 0.9);
        const auto out = mc2audio::resampleAll(in.data(), in.size(), 1, src, 48000);
        const auto [lo, hi] = bandPower(out, 48000, nyq * 1.02);
        const double db = 10.0 * std::log10(hi / lo);
        std::printf("[AUDIO_TEST] src %d: energy above Nyquist %.1f dB re in-band\n", src, db);
        CHECK(db < -60.0);
    }
}

TEST_CASE("AudioResample/5.1 folds to stereo with center and surrounds, LFE out, no clip") {
    // FL FR FC LFE BL BR
    const float frames[4][6] = {{1, 0, 0, 0, 0, 0}, {0, 0, 1, 0, 0, 0}, {0, 0, 0, 1, 0, 0}, {1, 1, 1, 1, 1, 1}};
    std::vector<float> stereo, mono;
    mc2audio::remapChannels(&frames[0][0], 4, 6, 2, stereo);
    mc2audio::remapChannels(&frames[0][0], 4, 6, 1, mono);
    CHECK(stereo[0] > 0.3f); CHECK(stereo[1] == 0.0f);           // front left stays left
    CHECK(stereo[2] > 0.2f); CHECK(stereo[2] == stereo[3]);      // center is in both sides
    CHECK(stereo[4] == 0.0f); CHECK(stereo[5] == 0.0f);          // LFE is dropped
    CHECK(stereo[6] == doctest::Approx(1.0f)); CHECK(stereo[7] == doctest::Approx(1.0f));
    CHECK(mono[1] == doctest::Approx(stereo[2])); CHECK(mono[2] == 0.0f);
    CHECK(mono[3] == doctest::Approx(1.0f));
    std::vector<float> down;
    const float pair[2] = {1.0f, 0.0f};
    mc2audio::remapChannels(pair, 1, 2, 1, down);
    CHECK(down[0] == doctest::Approx(0.5f));
}

TEST_CASE("AudioResample/three channels distinguish center from LFE") {
    const float frame[] = {0, 0, 1};
    std::vector<float> out;
    mc2audio::remapChannels(frame, 1, 3, 2, out, 0x7);
    CHECK(out[0] > 0);
    CHECK(out[0] == out[1]);
    mc2audio::remapChannels(frame, 1, 3, 2, out);
    CHECK(out[0] == 0);
    CHECK(out[1] == 0);
}
