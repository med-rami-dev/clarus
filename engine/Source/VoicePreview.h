// Clarus - voice preview: keeps a few seconds of your mic, untouched and cleaned, so the app
// can play both back to you. The sound stays in memory and is dropped once it is sent.
#pragma once
#include <juce_core/juce_core.h>
#include <atomic>
#include <vector>

namespace clarus
{

class VoicePreview
{
public:
    /** Control thread. `delay` is how many samples the cleaned sound comes after the untouched one. */
    void start (double sampleRate, double seconds, int delay)
    {
        active = false;
        rate = sampleRate;
        late = juce::jmax (0, delay);
        const auto size = (size_t) (seconds * sampleRate) + (size_t) late;
        raw.assign (size, 0.0f);
        clean.assign (size, 0.0f);
        filled = 0;
        active = true;
    }

    /** Control thread, never while the audio thread may still be in push(): stopping only
        ends the recording, the memory goes with the next start. */
    void cancel() noexcept { active = false; }
    bool isActive() const noexcept { return active.load(); }
    bool isFull() const noexcept { return isActive() && filled.load() >= raw.size(); }
    double secondsHeard() const noexcept { return (double) filled.load() / rate; }
    double sampleRate() const noexcept { return rate; }

    /** Audio thread: no allocation, no locks. */
    void push (const float* before, const float* after, int n) noexcept
    {
        if (! active.load (std::memory_order_acquire)) return;
        const size_t at = filled.load (std::memory_order_relaxed);
        if (at >= raw.size()) return;
        const size_t take = juce::jmin ((size_t) n, raw.size() - at);
        std::copy (before, before + take, raw.begin() + (long) at);
        std::copy (after,  after + take,  clean.begin() + (long) at);
        filled.store (at + take, std::memory_order_release);
    }

    /** Once it is full: 16-bit samples as base64, both lined up. */
    juce::String rawData() const   { return pack (raw, 0); }
    juce::String cleanData() const { return pack (clean, late); }

private:
    juce::String pack (const std::vector<float>& x, int from) const
    {
        const size_t n = x.size() - (size_t) late;
        std::vector<juce::int16> out (n);
        for (size_t i = 0; i < n; ++i)
            out[i] = (juce::int16) juce::roundToInt (juce::jlimit (-1.0f, 1.0f, x[i + (size_t) from]) * 32767.0f);
        return juce::Base64::toBase64 (out.data(), out.size() * sizeof (juce::int16));
    }

    std::vector<float> raw, clean;
    std::atomic<size_t> filled { 0 };
    std::atomic<bool> active { false };
    double rate = 48000.0;
    int late = 0;
};

} // namespace clarus
