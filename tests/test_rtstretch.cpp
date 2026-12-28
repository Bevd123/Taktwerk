// Realtime stretcher: the measurements behind tk/rtstretch.h.
#include "doctest.h"
#include "tk/dsp.h"
#include "tk/engine.h"
#include "tk/rtstretch.h"
#include "tk/stretch.h"
#include <chrono>
using namespace tk;

namespace {
constexpr double SR = 44100;
Sample make(const std::vector<float>& l, const std::vector<float>& r = {}, double sr = SR) { Sample s; s.sampleRate = sr; s.ch[0] = l; s.ch[1] = r; return s; }
std::vector<float> sine(double hz, double sec, double amp = .5, double sr = SR) { std::vector<float> v((size_t)(sec * sr)); for (size_t i = 0; i < v.size(); i++) v[i] = (float)(amp * std::sin(2 * 3.141592653589793 * hz * (double)i / sr)); return v; }
struct Out { std::vector<float> l, r; };
/** speed(k) and pitch(k) are asked at the start of every block */
template <class S, class P> Out render(const Sample& s, int frames, S speed, P pitch, int block = 64, double from = 0) {
    RtStretch st; st.prepare(SR); st.reset(&s, from); Out o; o.l.resize((size_t)frames); o.r.resize((size_t)frames);
    for (int at = 0; at < frames; at += block) { const int n = (std::min)(block, frames - at); st.process(&o.l[(size_t)at], &o.r[(size_t)at], n, speed(at), pitch(at)); }
    return o;
}
Out render(const Sample& s, int frames, double speed, double pitch = 1, int block = 64) { return render(s, frames, [&](int) { return speed; }, [&](int) { return pitch; }, block); }
double rms(const std::vector<float>& v, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b; i++) s += (double)v[i] * v[i]; return std::sqrt(s / (double)(b - a)); }
/** frequency of the strongest partial, from a long windowed transform with parabolic peak */
double frequency(const std::vector<float>& v, size_t from) {
    constexpr int N = 32768; const Fft fft(N); std::vector<std::complex<float>> z(N);
    for (int i = 0; i < N; i++) z[(size_t)i] = v[from + (size_t)i] * (float)(.5 - .5 * std::cos(2 * 3.141592653589793 * i / N));
    fft.forward(z.data()); int best = 1; for (int k = 2; k < N / 2; k++) if (std::norm(z[(size_t)k]) > std::norm(z[(size_t)best])) best = k;
    const double a = std::log(std::abs(z[(size_t)best - 1])), b = std::log(std::abs(z[(size_t)best])), c = std::log(std::abs(z[(size_t)best + 1]));
    return (best + .5 * (a - c) / (a - 2 * b + c)) * SR / N;
}
/** decaying noise bursts every half second on a quiet tone */
std::vector<float> hits(double sec) {
    std::vector<float> v = sine(220, sec, .02); Noise noise;
    for (size_t at = 22050; at + 4000 < v.size(); at += 22050) for (int i = 0; i < 3000; i++) v[at + (size_t)i] += .8f * noise.next() * std::exp(-i / 500.f);
    return v;
}
/** first frame near `around` that is louder than .2 */
int attack(const std::vector<float>& v, int around) { for (int i = (std::max)(0, around - 2000); i < around + 2000 && i < (int)v.size(); i++) if (std::abs(v[(size_t)i]) > .2f) return i; return -100000; }
}

TEST_CASE("rtstretch: the first frames are the source, speed == pitch == 1 is a copy") {
    Noise n; std::vector<float> l(20000), r(20000); for (size_t i = 0; i < l.size(); i++) { l[i] = n.next() * .5f; r[i] = n.next() * .5f; }
    const Sample s = make(l, r);
    for (double speed : { .8, 1.0, 1.25 }) {
        const Out o = render(s, 1000, [&](int) { return speed; }, [](int) { return 1.0; }, 64, 100 / SR);
        double err = 0; for (size_t i = 0; i < 1000; i++) err = (std::max)({ err, (double)std::abs(o.l[i] - l[i + 100]), (double)std::abs(o.r[i] - r[i + 100]) }); CHECK(err < 1e-5);
    }
    const Out o = render(s, 15000, 1.0, 1.0); double err = 0; for (size_t i = 0; i < 15000; i++) err = (std::max)(err, (double)std::abs(o.l[i] - l[i])); CHECK(err < 1e-6);
}

TEST_CASE("rtstretch: speed == pitch is clean resampling") {
    const Sample s = make(sine(1000, 3));
    for (double v : { .7, 1.19, 1.8 }) {
        const Out o = render(s, 40000, v, v); double err = 0;
        for (size_t i = 100; i < 40000; i++) err = (std::max)(err, std::abs(o.l[i] - .5 * std::sin(2 * 3.141592653589793 * 1000 * v * (double)i / SR)));
        CHECK(err < 2e-3);
    }
}

TEST_CASE("rtstretch: any block split gives the same frames") {
    const Sample s = make(hits(8));
    // the schedules only change at multiples of 320, which every block size here divides
    auto speed = [](int k) { return k < 32000 ? 1.0 + .2 * (k / 320) / 100.0 : k < 48000 ? 1.0 : .7; };
    auto pitch = [](int k) { return k >= 32000 && k < 48000 ? 1.0 : k < 64000 ? 1.0 : 1.06; };
    const Out a = render(s, 96000, speed, pitch, 64);
    for (int block : { 1, 5, 16, 80 }) { const Out b = render(s, 96000, speed, pitch, block); CHECK(a.l == b.l); }
    const Out c = render(s, 96000, .93, 1.0, 128), d = render(s, 96000, .93, 1.0, 37), e = render(s, 96000, .93, 1.0, 1); CHECK(c.l == d.l); CHECK(c.l == e.l);
}

TEST_CASE("rtstretch: pitch stays put and level is steady") {
    for (double hz : { 55.0, 440.0, 3150.0 }) {
        const Sample s = make(sine(hz, 8));
        for (double speed : { 0.0, .5, .8, 1.25, 2.0 }) for (double pitch : { 1.0, 1.122 }) {
            const Out o = render(s, 100000, [&](int) { return speed; }, [&](int) { return pitch; }, 64, speed == 0 ? 1.0 : 0.0);
            const double cents = 1200 * std::log2(frequency(o.l, 20000) / (hz * pitch));
            double lo = 1e9, hi = 0; for (size_t a = 8000; a + 4096 < 90000; a += 4096) { const double v = rms(o.l, a, a + 4096); lo = (std::min)(lo, v); hi = (std::max)(hi, v); }
            INFO("hz ", hz, " speed ", speed, " pitch ", pitch, " cents ", cents, " level ", lo, " .. ", hi);
            CHECK(std::abs(cents) < 2); CHECK(20 * std::log10(hi / lo) < 1.0); CHECK(std::abs(20 * std::log10(lo / (.5 / std::sqrt(2.0)))) < 1.5);
        }
    }
}

TEST_CASE("rtstretch: attacks are on time, single and without pre-echo") {
    const auto src = hits(12); const Sample s = make(src);
    for (double speed : { .5, .8, .93, 1.07, 1.25, 2.0 }) {
        const int frames = (int)(10 * SR / speed); const Out o = render(s, frames, speed);
        double worst = 0, pre = 0, extra = 0; int count = 0;
        for (int at = 22050; at < 9 * 44100; at += 22050) {
            const int want = (int)(at / speed), got = attack(o.l, want), ref = attack(src, at);
            worst = (std::max)(worst, std::abs(got - want - (ref - at)) / SR * 1000);
            pre = (std::max)(pre, rms(o.l, (size_t)want - 1500, (size_t)want - 150) / .02 * std::sqrt(2.0));
            const int after = want + 4000; for (int i = after; i < want + (int)(20000 / speed); i++) extra = (std::max)(extra, (double)std::abs(o.l[(size_t)i]));
            count++;
        }
        INFO("speed ", speed, " timing ms ", worst, " pre-echo x ", pre, " loudest between hits ", extra);
        CHECK(count > 10); CHECK(worst < 3); CHECK(pre < 1.6); CHECK(extra < .1);
    }
}

TEST_CASE("rtstretch: three minutes without drift") {
    const Sample s = make(hits(200)); RtStretch st; st.prepare(SR); st.reset(&s, 0);
    float l[128], r[128]; int64_t done = 0; double want = 0; std::vector<float> tail;
    while (want < 180) { const double speed = 1 + .15 * std::sin((double)done / 90000); st.process(l, r, 128, speed, 1); want += speed * 128 / SR; done += 128; }
    CHECK(std::abs(st.position() - want) < 1e-6);
    // the next hit still comes when the position says so
    const double speed = 1.1, next = std::ceil(st.position() * 2 + .2) / 2; const int expect = (int)((next - st.position()) / speed * SR);
    for (int i = 0; i < 500; i++) { st.process(l, r, 128, speed, 1); tail.insert(tail.end(), l, l + 128); }
    CHECK(std::abs(attack(tail, expect) - expect) / SR * 1000 < 3);
}

TEST_CASE("rtstretch: stereo image stays") {
    auto l = sine(330, 6), r = l; for (float& v : r) v = -v * .5f; const Sample s = make(l, r);
    const Out o = render(s, 80000, .87); double err = 0; for (size_t i = 0; i < 80000; i++) err = (std::max)(err, (double)std::abs(o.r[i] + .5f * o.l[i])); CHECK(err < 1e-3);
    const Sample one = make(sine(330, 6), std::vector<float>((size_t)(6 * SR), 0.f)); const Out p = render(one, 80000, 1.2); CHECK(rms(p.r, 0, 80000) < 1e-4);
}

TEST_CASE("rtstretch: fast modulation, stops and reversals stay click free") {
    const Sample s = make(sine(200, 20));
    // a clean 200 Hz sine has second differences of 0.5 * (2 pi 200 / 44100)^2 = 0.0004, up to pitch 1.3
    auto worst = [](const std::vector<float>& v) { double m = 0; for (size_t i = 2; i < v.size(); i++) m = (std::max)(m, (double)std::abs(v[i] - 2 * v[i - 1] + v[i - 2])); return m; };
    auto check = [&](const char* what, auto speed, auto pitch, double limit) { const Out o = render(s, 200000, speed, pitch, 64, 5); const double w = worst(o.l); INFO(std::string(what), " ", w); CHECK(w < limit); for (float v : o.l) REQUIRE(std::abs(v) < 1.f); };
    check("speed vibrato", [](int k) { return 1 + .25 * std::sin(k * .001); }, [](int) { return 1.0; }, .004);
    check("in and out of plain", [](int k) { return 1.0; }, [](int k) { return (k / 8192) % 2 ? 1.0 : 1.03; }, .004);
    check("plain on every other block", [](int) { return 1.0; }, [](int k) { return (k / 64) % 2 ? 1.0 : 1.001; }, .004);
    check("brake and back", [](int k) { return std::abs(1 - k / 50000.0); }, [](int) { return 1.0; }, .004);
    check("tape stop", [](int k) { return (std::max)(0.0, 1 - k / 100000.0); }, [](int k) { return (std::max)(0.0, 1 - k / 100000.0); }, .001);
    check("reverse", [](int k) { return k < 80000 ? 1.0 : -1.0; }, [](int) { return 1.0; }, .004);
    check("pitch sweep", [](int) { return 1.0; }, [](int k) { return 1 + .3 * std::sin(k * .0002); }, .004);
}

TEST_CASE("rtstretch: odd input") {
    const Sample s = make(sine(440, 1, .5, 48000), {}, 48000);
    const Out o = render(s, 60000, 1.0); CHECK(std::abs(1200 * std::log2(frequency(o.l, 4000) / 440)) < 2);
    for (double v : { -40.0, 0.0, 40.0, std::nan("") }) for (double p : { 0.0, 1.0, 100.0 }) { const Out q = render(s, 4000, v, p); for (float x : q.l) REQUIRE(std::isfinite(x)); }
    const Sample none; const Out z = render(none, 500, 1.0); CHECK(rms(z.l, 0, 500) == 0);
    RtStretch st; float l[64], r[64]; st.process(l, r, 64, 1, 1); CHECK(l[10] == 0);
    st.prepare(SR); st.reset(&s, -.5); st.process(l, r, 64, 1.2, 1); CHECK(l[63] == 0); CHECK(st.position() == doctest::Approx(-.5 + 64 * 1.2 / SR));
}

namespace {
/** mean distance in dB between third-octave spectra of the output at time t and the source at t * speed */
double distance(const std::vector<float>& src, const std::vector<float>& out, double speed) {
    constexpr int N = 4096; const Fft fft(N); std::vector<std::complex<float>> a(N), b(N); double sum = 0; int count = 0;
    for (size_t t = 8192; t + N < out.size(); t += N / 2) {
        const size_t s = (size_t)((double)t * speed); if (s + N >= src.size()) break;
        for (int i = 0; i < N; i++) { const float w = (float)(.5 - .5 * std::cos(2 * 3.141592653589793 * i / N)); a[(size_t)i] = src[s - N / 2 + (size_t)i] * w; b[(size_t)i] = out[t - N / 2 + (size_t)i] * w; }
        fft.forward(a.data()); fft.forward(b.data());
        for (double f = 4; f < N / 2 / 1.26; f *= 1.26) { double x = 1e-3, y = 1e-3; for (int k = (int)f; k < (int)(f * 1.26) + 1; k++) { x += std::norm(a[(size_t)k]); y += std::norm(b[(size_t)k]); } sum += std::abs(10 * std::log10(y / x)); count++; }
    }
    return sum / count;
}
}

TEST_CASE("rtstretch: keeps the spectrum of a full mix at least as well as the offline stretch") {
    Audio a; try { a = readWav(assetsDir() + "/../reference/demos/nachtfahrt.wav"); } catch (const std::exception&) { MESSAGE("no demo render, skipped"); return; }
    const size_t from = (size_t)(30 * a.sampleRate), to = from + (size_t)(10 * a.sampleRate);
    const Sample s = make({ a.l.begin() + (ptrdiff_t)from, a.l.begin() + (ptrdiff_t)to }, { a.r.begin() + (ptrdiff_t)from, a.r.begin() + (ptrdiff_t)to });
    for (double speed : { .8, .93, 1.07, 1.25 }) {
        const int frames = (int)(s.frames() / speed); const double live = distance(s.ch[0], render(s, frames, speed).l, speed), offline = distance(s.ch[0], stretched(s, 1 / speed, 0)->ch[0], speed);
        MESSAGE("speed ", speed, ": spectral distance live ", live, " dB, offline ", offline, " dB"); CHECK(live < offline); CHECK(live < 1.5);
    }
}

TEST_CASE("rtstretch: load") {
    const Sample s = make(hits(30), sine(110, 30));
    for (double pitch : { 1.0, 1.06 }) {
        RtStretch st; st.prepare(SR); st.reset(&s, 0); float l[64], r[64]; std::vector<double> t;
        for (int i = 0; i < 6000; i++) { const auto a = std::chrono::steady_clock::now(); st.process(l, r, 64, .9, pitch); t.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - a).count()); }
        double sum = 0; for (double v : t) sum += v; std::sort(t.begin(), t.end());
        MESSAGE("pitch ", pitch, ": ", sum / (6000 * 64 / SR) / 1e4, " % of a core, per 64 frames median ", t[3000], " us, 99 % ", t[5940], " us");
    }
}

TEST_CASE("rtstretch: attacks stay on time while the tempo ramps") {
    const Sample s = make(hits(30));
    for (double rate : { .02, .06 }) {                                  // change of speed per second of output
        auto speed = [&](int k) { return .85 + rate * k / SR; };
        const int frames = (int)(.4 / rate * SR); const Out o = render(s, frames, speed, [](int) { return 1.0; });
        double pos = 0, next = 22050, worst = 0; int count = 0;
        for (int k = 0; k + 2000 < frames; k++) {
            const double step = speed(k / 64 * 64);
            if (pos + step >= next) { const int got = attack(o.l, k); if (next > 22050) { worst = (std::max)(worst, std::abs(got - k - 1) / SR * 1000); count++; } next += 22050; }
            pos += step;
        }
        INFO("ramp ", rate, " per second: worst ms ", worst); CHECK(count > 5); CHECK(worst < 3);
    }
}

TEST_CASE("rtstretch: other sample rates of source and device behave the same") {
    for (auto [from, to] : { std::pair{ 44100.0, 48000.0 }, { 48000.0, 44100.0 }, { 48000.0, 48000.0 }, { 88200.0, 88200.0 }, { 96000.0, 48000.0 }, { 44100.0, 96000.0 }, { 96000.0, 96000.0 }, { 192000.0, 192000.0 } }) {
        // two tones 5 semitones apart need the full frequency resolution; then hits every half second
        auto two = sine(220, 10, .25, from), other = sine(293.66, 10, .25, from); for (size_t i = 0; i < two.size(); i++) two[i] += other[i];
        std::vector<float> beat((size_t)(10 * from), 0.f); Noise noise;
        for (size_t at = (size_t)(.5 * from); at + (size_t)(.1 * from) < beat.size(); at += (size_t)(.5 * from)) for (int i = 0; i < (int)(.07 * from); i++) beat[at + (size_t)i] = .8f * noise.next() * (float)std::exp(-i / (.011 * from));
        const Sample tones = make(two, {}, from), hit = make(beat, {}, from);
        for (double speed : { .8, 1.25 }) {
            RtStretch st; st.prepare(to); float r[128]; const int frames = (int)(6 * to); std::vector<float> a((size_t)frames), b((size_t)frames);
            st.reset(&tones, 0); for (int at = 0; at < frames; at += 128) st.process(&a[(size_t)at], r, (std::min)(128, frames - at), speed, 1);
            st.reset(&hit, 0); for (int at = 0; at < frames; at += 128) st.process(&b[(size_t)at], r, (std::min)(128, frames - at), speed, 1);
            // the energy outside both tones: correlate away each tone over a long stretch and look at what is left
            const size_t s0 = (size_t)to, n = (size_t)(4 * to); std::vector<double> rest(a.begin() + (ptrdiff_t)s0, a.begin() + (ptrdiff_t)(s0 + n)); double all = 0; for (double v : rest) all += v * v;
            for (double hz : { 220.0, 293.66 }) { double c = 0, q = 0; const double w = 2 * 3.141592653589793 * hz / to; for (size_t i = 0; i < n; i++) { c += rest[i] * std::cos(w * (double)i); q += rest[i] * std::sin(w * (double)i); } for (size_t i = 0; i < n; i++) rest[i] -= 2 / (double)n * (c * std::cos(w * (double)i) + q * std::sin(w * (double)i)); }
            double left = 0; for (double v : rest) left += v * v;
            double worst = 0;
            for (int k = 1; k < 8; k++) { const int want = (int)(.5 * k / speed * to); int got = -1; for (int i = want - (int)(.03 * to); i < want + (int)(.03 * to); i++) if (std::abs(b[(size_t)i]) > .2f) { got = i; break; } REQUIRE(got >= 0); worst = (std::max)(worst, std::abs(got - want) / to * 1000); }
            INFO("source ", from, " device ", to, " speed ", speed, " residual dB ", 10 * std::log10(left / all), " timing ms ", worst);
            CHECK(10 * std::log10(left / all) < -30); CHECK(worst < 3);
        }
    }
}

TEST_CASE("rtstretch: block splits do not matter at 96 kHz either") {
    const Sample s = make(hits(8));                                     // a 44.1 kHz source: resampled analysis and two inverses per frame
    std::vector<float> a, b;
    for (auto [out, block] : { std::pair{ &a, 128 }, { &b, 7 } }) {
        RtStretch st; st.prepare(96000); st.reset(&s, 0); out->resize(96000); float r[128];
        for (int at = 0; at < 96000; at += block) st.process(out->data() + at, r, (std::min)(block, 96000 - at), .9, 1);
    }
    CHECK(a == b);
}

TEST_CASE("rtstretch: slow glides around speed 1 leave no corners") {
    // a held chord with notes joining it (every join splices plain source over the vocoder, whose phases have drifted), and a demo render
    std::vector<float> chord((size_t)(40 * SR), 0.f);
    for (double hz : { 110.0, 164.81, 277.18 }) { const auto v = sine(hz, 40, .12); for (size_t i = 0; i < chord.size(); i++) chord[i] += v[i]; }
    for (size_t at = 22050, k = 0; at + 22050 < chord.size(); at += 22050, k++) for (int i = 0; i < 16000; i++) chord[at + (size_t)i] += (float)(.2 * (std::min)(1.0, i / 300.0) * std::exp(-i / 4000.0) * std::sin(2 * 3.141592653589793 * (k % 2 ? 329.63 : 392.0) * i / SR));
    std::vector<Sample> material { make(chord) };
    try { const Audio a = readWav(assetsDir() + "/../reference/demos/nachtfahrt.wav"); const size_t from = (size_t)(30 * a.sampleRate), to = from + (size_t)(40 * a.sampleRate); material.push_back(make({ a.l.begin() + (ptrdiff_t)from, a.l.begin() + (ptrdiff_t)to }, { a.r.begin() + (ptrdiff_t)from, a.r.begin() + (ptrdiff_t)to })); } catch (const std::exception&) { MESSAGE("no demo render, chord only"); }
    auto bend = [](const float* v, size_t i) { return std::abs((double)v[i] - 2.0 * v[i - 1] + v[i - 2]); };
    for (size_t m = 0; m < material.size(); m++) for (auto [from, to] : { std::pair{ .97, 1.03 }, { 1.03, .97 }, { 1.0, 1.012 }, { .995, 1.005 } }) {
        const Sample& s = material[m]; const int frames = (int)(30 * SR); RtStretch st; st.prepare(SR); st.reset(&s, 0);
        std::vector<float> out((size_t)frames), r((size_t)frames), pos((size_t)frames / 32 + 1);
        for (int at = 0; at + 32 <= frames; at += 32) {                  // 32 frame calls and the snap to "plain" as the clip player does them
            double speed = from + (to - from) * at / frames; if (std::abs(speed - 1) < 2e-4) speed = 1;
            pos[(size_t)at / 32] = (float)st.position(); st.process(&out[(size_t)at], &r[(size_t)at], 32, speed, 1);
        }
        // every corner of the output must have one like it in the source close to the same place
        std::vector<float> near((size_t)(s.frames() / 1024 + 2), 0.f);
        for (size_t i = 2; i < (size_t)s.frames(); i++) near[i / 1024] = (std::max)(near[i / 1024], (float)bend(s.left(), i));
        double worst = 0; int where = 0;
        for (int i = 2; i + 32 < frames; i++) {
            const size_t c = (size_t)(pos[(size_t)i / 32] * SR) / 1024; float ref = 0; for (size_t q = c > 2 ? c - 2 : 0; q <= c + 3 && q < near.size(); q++) ref = (std::max)(ref, near[q]);
            const double x = bend(out.data(), (size_t)i) / (ref + .0005); if (x > worst) { worst = x; where = i; }
        }
        INFO("material ", m, " glide ", from, " to ", to, ": corner ", worst, " times the source's at ", where / SR, " s"); CHECK(worst < 1.6);
    }
}

TEST_CASE("rtstretch: pitch is exact after and during a glide") {
    const Sample s = make(sine(1000, 40));
    for (double to : { 1.19, .84 }) for (double seconds : { 3.0, 20.0 }) {
        auto pitch = [&](int k) { return 1 + (to - 1) * (std::min)(1.0, k / (seconds * SR)); };
        const int frames = (int)((seconds + 3) * SR); const Out o = render(s, frames, [](int) { return .93; }, pitch, 32);
        const double held = 1200 * std::log2(frequency(o.l, (size_t)((seconds + .5) * SR)) / (1000 * to));
        const double mid = 1200 * std::log2(frequency(o.l, (size_t)(seconds * SR / 2)) / (1000 * pitch((int)(seconds * SR / 2) + 16384)));
        INFO("to ", to, " in ", seconds, " s: held ", held, " cents, halfway ", mid, " cents"); CHECK(std::abs(held) < 2); if (seconds > 10) CHECK(std::abs(mid) < 4);   // a fast glide lags by the 60 ms the frames are computed ahead
    }
}

TEST_CASE("rtstretch: drums leave their pauses empty") {
    // a low thump and a noise hit in turn, four a second, silence between them
    std::vector<float> v((size_t)(12 * SR), 0.f); Noise noise;
    for (size_t k = 0; (k + 1) * 11025 < v.size(); k++) for (int i = 0; i < 11000; i++) {
        const double t = i / SR; v[k * 11025 + (size_t)i] = (float)(k % 2 ? .4 * noise.next() * std::exp(-t / .02) : .6 * std::sin(2 * 3.141592653589793 * 60 * t) * std::exp(-t / .03) * (std::min)(1.0, t / .001));
    }
    const Sample s = make(v);
    for (double speed : { .8, .92, 1.08, 1.25 }) {
        const Out o = render(s, (int)(10 * SR / speed), speed);
        double worst = -200;                                            // RMS 170 to 230 ms after a hit, against the same stretch of the source
        auto level = [](const std::vector<float>& x, double a, double b) { return 20 * std::log10(rms(x, (size_t)(a * SR), (size_t)(b * SR)) + 1e-4); };      // nothing below -80 dB counts
        for (int k = 4; k < 36; k++) worst = (std::max)(worst, level(o.l, (k * .25 + .17) / speed, (k * .25 + .23) / speed) - level(v, k * .25 + .17, k * .25 + .23));
        INFO("speed ", speed, ": ", worst, " dB above the source"); CHECK(worst < 6);
    }
}
