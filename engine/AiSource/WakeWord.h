// "Clarus" wake word detector.
// A C++ copy of openWakeWord's pipeline (Apache 2.0): melspectrogram ->
// Google speech embedding (Apache 2.0) -> a small classifier trained on our
// own word. No ONNX runtime needed. Weights: oww_base.bin (shared front end,
// written by tools/wakeword/export_base.py) and clarus_ww.bin (our head,
// written by tools/wakeword/train.py).
#pragma once
#include <vector>
#include <string>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <cstdint>

namespace ww {

struct Conv {
    int oc = 0, ic = 0, kh = 0, kw = 0, padW = 0, act = 0, pool = 0;
    std::vector<float> w, b, wt;   // wt: [kh][kw][ic][oc]
};
struct Dense { int in = 0, out = 0, act = 0; std::vector<float> w, b; };

class Detector {
public:
    static constexpr int kChunk = 1280;     // 80 ms at 16 kHz
    static constexpr int kMelBins = 32;
    static constexpr int kMelWin = 76;      // frames per embedding
    static constexpr int kFeat = 96;
    static constexpr int kFeatWin = 16;     // embeddings per decision

    bool load(const std::string& basePath, const std::string& headPath, std::string& err)
    {
        if (!loadBase(basePath, err)) return false;
        if (!loadHead(headPath, err)) return false;
        reset();
        return true;
    }
    bool ready() const { return loaded; }

    void reset()
    {
        raw.assign(kChunk + 480, 0.0f);
        pending.clear();
        mel.assign((size_t)kMelWin * kMelBins, 1.0f);    // openWakeWord starts with ones
        feats.clear();
        // like openWakeWord: start the feature history from 4 s of quiet noise
        uint32_t s = 12345;
        std::vector<float> n(16000 * 4);
        for (auto& v : n) { s = s * 1664525u + 1013904223u; v = (float)((int)(s >> 16) % 2000 - 1000); }
        warm = true;
        for (size_t i = 0; i + kChunk <= n.size(); i += kChunk) processChunk(n.data() + i, true);
        warm = false;
        predictions = 0; quietChunks = 1000;
    }

    // Feed 16 kHz mono audio in the -1..1 range. Calls onScore(score) once per 80 ms.
    template <typename F>
    void feed(const float* x, int n, F&& onScore)
    {
        for (int i = 0; i < n; ++i) {
            pending.push_back(x[i] * 32767.0f);
            if ((int)pending.size() == kChunk) {
                float sc = processChunk(pending.data(), false);
                pending.clear();
                onScore(sc);
            }
        }
    }

    // Energy below this (dBFS) counts as quiet; while it has been quiet for
    // longer than the detector looks back, the network is skipped (saves CPU).
    float quietDb = -62.0f;
    int embeddingsRun = 0;   // for measuring
    // "Your voice": windows taken while you said "Clarus" during setup. A wake
    // counts only if the moment also looks like one of them (cosine of the
    // centred 16x96 window). With no takes, the head alone decides.
    std::vector<float> window() const
    {
        std::vector<float> w(feats.end() - kFeat * kFeatWin, feats.end());
        for (size_t i = 0; i < w.size(); ++i) w[i] -= mean[i];
        float n = 0; for (float v : w) n += v * v;
        n = std::sqrt(n) + 1e-9f; for (float& v : w) v /= n;
        return w;
    }
    void setTemplates(std::vector<std::vector<float>> t) { templates = std::move(t); }
    bool hasTemplates() const { return !templates.empty(); }
    float similarity() const
    {
        if (templates.empty() || feats.size() < (size_t)kFeat * kFeatWin) return 1.0f;
        const auto w = window();
        float best = -1;
        for (auto& t : templates) {
            float d = 0; for (size_t i = 0; i < w.size(); ++i) d += w[i] * t[i];
            best = std::max(best, d);
        }
        return best;
    }
    const float* lastEmbedding() const { return feats.size() >= (size_t)kFeat ? feats.data() + feats.size() - kFeat : nullptr; }

private:
    bool loaded = false, warm = false;
    std::vector<float> stftRe, stftIm, melW;
    std::vector<Conv> convs;
    std::vector<Dense> head;
    std::vector<float> mean;
    std::vector<std::vector<float>> templates;
    std::vector<float> raw, pending, mel, feats;
    std::vector<float> bufA, bufB;
    int predictions = 0, quietChunks = 0;

    static bool readAll(FILE* f, void* p, size_t n) { return fread(p, 1, n, f) == n; }

    bool loadBase(const std::string& path, std::string& err)
    {
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) { err = "cannot open " + path; return false; }
        char magic[4];
        bool ok = readAll(f, magic, 4) && memcmp(magic, "CWB1", 4) == 0;
        stftRe.resize(257 * 512); stftIm.resize(257 * 512); melW.resize(257 * 32);
        ok = ok && readAll(f, stftRe.data(), stftRe.size() * 4) && readAll(f, stftIm.data(), stftIm.size() * 4)
                && readAll(f, melW.data(), melW.size() * 4);
        int32_t nconv = 0;
        ok = ok && readAll(f, &nconv, 4) && nconv == 20;
        convs.clear();
        for (int i = 0; ok && i < nconv; ++i) {
            int32_t h[7];
            ok = readAll(f, h, sizeof h);
            if (!ok) break;
            Conv c; c.oc = h[0]; c.ic = h[1]; c.kh = h[2]; c.kw = h[3]; c.padW = h[4]; c.act = h[5]; c.pool = h[6];
            c.w.resize((size_t)c.oc * c.ic * c.kh * c.kw); c.b.resize(c.oc);
            ok = readAll(f, c.w.data(), c.w.size() * 4) && readAll(f, c.b.data(), c.b.size() * 4);
            c.wt.resize(c.w.size());
            for (int o = 0; o < c.oc; ++o) for (int ii = 0; ii < c.ic; ++ii)
                for (int a = 0; a < c.kh; ++a) for (int bb = 0; bb < c.kw; ++bb)
                    c.wt[(((size_t)a * c.kw + bb) * c.ic + ii) * c.oc + o] = c.w[(((size_t)o * c.ic + ii) * c.kh + a) * c.kw + bb];
            convs.push_back(std::move(c));
        }
        fclose(f);
        if (!ok) err = "bad file " + path;
        return ok;
    }

    bool loadHead(const std::string& path, std::string& err)
    {
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) { err = "cannot open " + path; return false; }
        char magic[4]; int32_t nl = 0;
        bool ok = readAll(f, magic, 4) && (memcmp(magic, "CWH1", 4) == 0 || memcmp(magic, "CWH2", 4) == 0)
                  && readAll(f, &nl, 4) && nl > 0 && nl < 10;
        const bool hasMean = ok && magic[3] == '2';
        head.clear();
        for (int i = 0; ok && i < nl; ++i) {
            int32_t h[3];
            ok = readAll(f, h, sizeof h);
            if (!ok) break;
            Dense d; d.in = h[0]; d.out = h[1]; d.act = h[2];
            d.w.resize((size_t)d.in * d.out); d.b.resize(d.out);
            ok = readAll(f, d.w.data(), d.w.size() * 4) && readAll(f, d.b.data(), d.b.size() * 4);
            head.push_back(std::move(d));
        }
        mean.assign((size_t)kFeat * kFeatWin, 0.0f);
        if (ok && hasMean) ok = readAll(f, mean.data(), mean.size() * 4);
        fclose(f);
        ok = ok && head.front().in == kFeat * kFeatWin && head.back().out == 1;
        if (!ok) err = "bad file " + path;
        loaded = ok;
        return ok;
    }

    // 8 mel frames from the last 1760 samples, as openWakeWord's model does
    void melFrames(const float* x, float* out /*8x32*/)
    {
        float power[257];
        float vmax = -1e30f;
        for (int fr = 0; fr < 8; ++fr) {
            const float* s = x + fr * 160;
            for (int k = 0; k < 257; ++k) {
                const float* re = &stftRe[(size_t)k * 512];
                const float* im = &stftIm[(size_t)k * 512];
                float a = 0, b = 0;
                for (int t = 0; t < 512; ++t) { a += re[t] * s[t]; b += im[t] * s[t]; }
                power[k] = a * a + b * b;
            }
            for (int m = 0; m < 32; ++m) {
                float v = 0;
                for (int k = 0; k < 257; ++k) v += power[k] * melW[(size_t)k * 32 + m];
                v = 10.0f * std::log10(std::max(v, 1e-10f));
                out[fr * 32 + m] = v;
                vmax = std::max(vmax, v);
            }
        }
        for (int i = 0; i < 8 * 32; ++i) out[i] = std::max(out[i], vmax - 80.0f) / 10.0f + 2.0f;
    }

    // Channels-last (H, W, C) so the innermost loop runs over output channels,
    // which the compiler turns into SIMD; about 10x faster than the plain loop.
    void runConv(const Conv& c, const float* in, int H, int W, float* out, int& OH, int& OW)
    {
        OH = H - c.kh + 1;
        OW = W + 2 * c.padW - c.kw + 1;
        const int oc = c.oc, ic = c.ic;
        const float* wt = c.wt.data();
        for (int y = 0; y < OH; ++y)
            for (int x = 0; x < OW; ++x) {
                float* acc = out + ((size_t)y * OW + x) * oc;
                std::copy(c.b.begin(), c.b.end(), acc);
                for (int a = 0; a < c.kh; ++a)
                    for (int bb = 0; bb < c.kw; ++bb) {
                        const int ix = x + bb - c.padW;
                        if (ix < 0 || ix >= W) continue;
                        const float* s = in + ((size_t)(y + a) * W + ix) * ic;
                        const float* w = wt + (size_t)(a * c.kw + bb) * ic * oc;
                        for (int i = 0; i < ic; ++i) {
                            const float sv = s[i];
                            const float* wr = w + (size_t)i * oc;
                            for (int o = 0; o < oc; ++o) acc[o] += sv * wr[o];
                        }
                    }
                if (c.act)
                    for (int o = 0; o < oc; ++o) {
                        float v = acc[o];
                        v = v > 0 ? v : 0.2f * v;
                        acc[o] = std::max(v, -0.4f);
                    }
            }
    }

    static void pool(const float* in, int C, int H, int W, int ph, int pw, float* out, int& OH, int& OW)
    {
        OH = H / ph; OW = W / pw;
        for (int y = 0; y < OH; ++y)
            for (int x = 0; x < OW; ++x) {
                float* d = out + ((size_t)y * OW + x) * C;
                std::fill(d, d + C, -1e30f);
                for (int a = 0; a < ph; ++a)
                    for (int b = 0; b < pw; ++b) {
                        const float* s = in + ((size_t)(y * ph + a) * W + x * pw + b) * C;
                        for (int c = 0; c < C; ++c) d[c] = std::max(d[c], s[c]);
                    }
            }
    }

    void embed(const float* melWin /*76x32*/, float* outFeat)
    {
        bufA.assign(melWin, melWin + kMelWin * kMelBins);    // H=76, W=32, C=1
        int H = kMelWin, W = kMelBins;
        for (auto& c : convs) {
            int OH, OW;
            bufB.resize((size_t)c.oc * H * (W + 2));
            runConv(c, bufA.data(), H, W, bufB.data(), OH, OW);
            H = OH; W = OW;
            std::swap(bufA, bufB);
            if (c.pool) {
                int ph = c.pool == 1 ? 2 : 1, pw = 2, PH, PW;
                bufB.resize((size_t)c.oc * (H / ph) * (W / pw));
                pool(bufA.data(), c.oc, H, W, ph, pw, bufB.data(), PH, PW);
                H = PH; W = PW;
                std::swap(bufA, bufB);
            }
        }
        std::copy(bufA.begin(), bufA.begin() + kFeat, outFeat);
        ++embeddingsRun;
    }

    float runHead()
    {
        std::vector<float> x(feats.end() - kFeat * kFeatWin, feats.end()), y;
        for (auto& d : head) {
            y.assign(d.out, 0.0f);
            for (int o = 0; o < d.out; ++o) {
                const float* w = &d.w[(size_t)o * d.in];
                float s = d.b[o];
                for (int i = 0; i < d.in; ++i) s += w[i] * x[i];
                if (d.act == 1) s = std::max(s, 0.0f);
                else if (d.act == 2) s = 1.0f / (1.0f + std::exp(-s));
                y[o] = s;
            }
            x.swap(y);
        }
        return x[0];
    }

    float processChunk(const float* chunk, bool warmup)
    {
        // keep the last 1760 samples
        std::memmove(raw.data(), raw.data() + kChunk, (raw.size() - kChunk) * sizeof(float));
        std::memcpy(raw.data() + raw.size() - kChunk, chunk, kChunk * sizeof(float));
        double e = 0;
        for (int i = 0; i < kChunk; ++i) e += (double)chunk[i] * chunk[i];
        const float db = 10.0f * (float)std::log10(e / kChunk / (32768.0 * 32768.0) + 1e-12);
        quietChunks = db < quietDb ? quietChunks + 1 : 0;

        float m8[8 * 32];
        melFrames(raw.data(), m8);
        mel.erase(mel.begin(), mel.begin() + 8 * kMelBins);
        mel.insert(mel.end(), m8, m8 + 8 * kMelBins);

        float f[kFeat];
        const bool skip = !warmup && quietChunks > kFeatWin + 4 && feats.size() >= (size_t)kFeat;
        if (skip) std::copy(feats.end() - kFeat, feats.end(), f);
        else embed(mel.data(), f);
        feats.insert(feats.end(), f, f + kFeat);
        if (feats.size() > (size_t)kFeat * 120) feats.erase(feats.begin(), feats.end() - kFeat * 60);
        if (warmup || feats.size() < (size_t)kFeat * kFeatWin) return 0.0f;
        if (skip) return 0.0f;
        const float sc = runHead();
        return ++predictions <= 5 ? 0.0f : sc;     // openWakeWord ignores its first 5
    }
};

} // namespace ww
