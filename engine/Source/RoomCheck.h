// Clarus - "Check my room": one click, about 8 seconds of normal talking, and Room echo
// is set for the room by itself.
//
// While you talk, the mic's sound (before any effect) is kept in memory. Then, once, it is
// split into 12 bands from 300 Hz to 6 kHz in 10 ms steps, and the Room echo filter's own
// model of the echo is run over it at two strengths. The model predicts how much echo
// should still be ringing after each sound. In a dry room the prediction is often higher
// than what the mic really heard (the sound stops quicker than the model expects); in an
// echoey room it fits. How often it overshoots says how much echo the room has, and so how
// strong the filter can be without cutting into your voice. No AI model and nothing to
// download: the check takes a fraction of a second, and afterwards only the light Room
// echo filter runs, as before.
//
// Calibrated on two voices in simulated rooms (echo dying away in 0.3 to 1 second, echo 6
// to 10 dB under the voice), scored with tools/room_echo_test.py: the strength it picks
// takes away most of the echo while the quietest parts of the voice lose about 2 dB or less.
#pragma once
#include <juce_dsp/juce_dsp.h>
#include <atomic>
#include <cmath>
#include <vector>

namespace clarus
{

struct RoomResult
{
    bool ok = false;
    bool littleEcho = false;   // the room is already dry: Room echo can stay off
    float amount = 0.0f;       // the Room echo strength to use, 0..1
    float voiceSeconds = 0.0f; // how much talking was heard
    float overshootDry = 0.0f, overshootQuarter = 0.0f;   // for the log
    juce::String message;
};

class RoomCheck
{
public:
    /** Control thread: get ready for `seconds` of sound at this rate. Allocates. */
    void start (double sampleRate, double seconds)
    {
        active = false;
        sr = sampleRate;
        buffer.assign ((size_t) juce::jmax (1.0, seconds * sampleRate), 0.0f);
        filled = 0;
        full = false;
        active = true;
    }

    void cancel() noexcept { active = false; }
    bool isActive() const noexcept { return active.load(); }
    bool isFull() const noexcept { return full.load(); }
    double secondsHeard() const noexcept { return (double) filled.load() / sr; }
    double sampleRate() const noexcept { return sr; }

    /** Audio thread: the mic as it comes in. No allocation, no locks. */
    void push (const float* x, int n) noexcept
    {
        if (! active.load (std::memory_order_relaxed) || full.load (std::memory_order_relaxed)) return;
        const size_t at = filled.load (std::memory_order_relaxed);
        const size_t take = juce::jmin ((size_t) n, buffer.size() - at);
        std::copy (x, x + take, buffer.begin() + (long) at);
        filled.store (at + take, std::memory_order_release);
        if (at + take >= buffer.size()) full.store (true, std::memory_order_release);
    }

    /** Any thread, once the buffer is full (or for a file): works out the room. */
    static RoomResult analyse (const float* x, size_t n, double rate)
    {
        RoomResult r;
        const auto bands = bandPowers (x, n, rate);
        const int frames = bands.empty() ? 0 : (int) bands[0].size();

        // How much talking was there? A frame counts when most bands are well above
        // their quietest level.
        std::vector<float> floor (numBands), top (numBands);
        for (int b = 0; b < numBands; ++b)
        {
            floor[(size_t) b] = percentile (bands[(size_t) b], 0.10f);
            top[(size_t) b]   = percentile (bands[(size_t) b], 0.99f);
        }
        int talking = 0;
        for (int t = 0; t < frames; ++t)
        {
            int on = 0;
            for (int b = 0; b < numBands; ++b)
                if (bands[(size_t) b][(size_t) t] > floor[(size_t) b] * 10.0f && bands[(size_t) b][(size_t) t] > top[(size_t) b] * 1.0e-4f) ++on;
            if (on >= numBands / 2) ++talking;
        }
        r.voiceSeconds = (float) talking * hopSeconds;
        if (r.voiceSeconds < 2.0f)
        {
            r.message = "Clarus heard too little talking. Talk normally for the whole check, as you would to your friends.";
            return r;
        }

        r.overshootDry     = overshoot (bands, floor, top, 0.0f);
        r.overshootQuarter = overshoot (bands, floor, top, 0.25f);
        r.ok = true;
        if (r.overshootDry >= 0.08f)
        {
            r.littleEcho = true;
            r.amount = 0.0f;
            r.message = "Your room has very little echo, so Room echo isn't needed.";
        }
        else
        {
            const float o = juce::jmax (r.overshootQuarter * 100.0f, 0.1f);
            r.amount = juce::jlimit (0.15f, 1.0f, 0.9f - 0.2f * std::log2 (o / 3.0f));
            r.message = r.amount < 0.45f ? "Your room has a little echo. Room echo is set gently."
                      : r.amount < 0.75f ? "Your room has a clear echo. Room echo is set to take most of it away."
                                         : "Your room has a lot of echo. Room echo is set strong.";
        }
        return r;
    }

    RoomResult analyse() const { return analyse (buffer.data(), filled.load(), sr); }

private:
    static constexpr int numBands = 12;
    static constexpr float hopSeconds = 0.01f;

    /** The Room echo filter's settings for a strength, as in Dereverb::setAmount. */
    static void model (float amount, float& t60, float& echoDb) { t60 = 0.35f + 0.6f * amount; echoDb = -12.0f + 11.0f * amount; }

    /** Share of active band-frames where the filter's echo model, at this strength,
        predicts more than 1 dB above what the mic heard. */
    static float overshoot (const std::vector<std::vector<float>>& bands, const std::vector<float>& floor,
                            const std::vector<float>& top, float amount)
    {
        float t60, echoDb;
        model (amount, t60, echoDb);
        constexpr int delay = 2;   // the echo counts from about 20 ms on, as in the filter
        const double d = std::exp (-13.8155 * hopSeconds / t60);
        const double c = std::pow (10.0, echoDb / 10.0) * std::pow (d, delay) * (1.0 - d);
        const int frames = (int) bands[0].size();
        long over = 0, active = 0;
        for (int b = 0; b < numBands; ++b)
        {
            const auto& p = bands[(size_t) b];
            double e = 0.0, past[delay] = {};
            for (int t = 0; t < frames; ++t)
            {
                e = d * e + c * past[t % delay];
                const double clean = juce::jmax ((double) p[(size_t) t] - e, 0.05 * p[(size_t) t]);
                past[t % delay] = clean;
                if (p[(size_t) t] > floor[(size_t) b] * 10.0f && p[(size_t) t] > top[(size_t) b] * 1.0e-4f)
                {
                    ++active;
                    if (e > 1.26 * p[(size_t) t]) ++over;
                }
            }
        }
        return active > 0 ? (float) over / (float) active : 0.0f;
    }

    /** Power in 12 bands (300 Hz to 6 kHz, equal steps on a log scale), every 10 ms. */
    static std::vector<std::vector<float>> bandPowers (const float* x, size_t n, double rate)
    {
        const int hop = juce::jmax (1, (int) std::lround (hopSeconds * rate));
        int order = 1;
        while ((1 << order) < 2 * hop) ++order;
        const int size = 1 << order;
        std::vector<std::vector<float>> out ((size_t) numBands);
        if (n < (size_t) size) return out;
        juce::dsp::FFT fft (order);
        std::vector<float> win ((size_t) size), buf ((size_t) size * 2);
        for (int i = 0; i < size; ++i) win[(size_t) i] = (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / size));
        std::vector<int> edge (numBands + 1);
        for (int b = 0; b <= numBands; ++b)
            edge[(size_t) b] = (int) std::ceil (300.0 * std::pow (6000.0 / 300.0, b / (double) numBands) * size / rate);
        for (size_t start = 0; start + (size_t) size <= n; start += (size_t) hop)
        {
            for (int i = 0; i < size; ++i) { buf[(size_t) i] = x[start + (size_t) i] * win[(size_t) i]; buf[(size_t) (size + i)] = 0.0f; }
            fft.performRealOnlyForwardTransform (buf.data(), true);
            for (int b = 0; b < numBands; ++b)
            {
                double s = 0.0;
                for (int k = edge[(size_t) b]; k < edge[(size_t) b + 1] && k <= size / 2; ++k)
                    s += (double) buf[(size_t) (2 * k)] * buf[(size_t) (2 * k)] + (double) buf[(size_t) (2 * k + 1)] * buf[(size_t) (2 * k + 1)];
                out[(size_t) b].push_back ((float) s);
            }
        }
        return out;
    }

    static float percentile (std::vector<float> v, float q)
    {
        if (v.empty()) return 0.0f;
        const auto k = (size_t) juce::jlimit (0, (int) v.size() - 1, (int) std::lround (q * (float) (v.size() - 1)));
        std::nth_element (v.begin(), v.begin() + (long) k, v.end());
        return v[k];
    }

    double sr = 48000.0;
    std::vector<float> buffer;
    std::atomic<size_t> filled { 0 };
    std::atomic<bool> active { false }, full { false };
};

} // namespace clarus
