// Clarus - open-source microphone processing
// DSP chain: input gain -> room echo and noise reduction (RNNoise, or DeepFilterNet for high
// quality) -> low cut -> noise gate -> voice changer -> EQ and voice colour -> compressor
// -> de-esser -> output gain -> limiter. The steps between the two gains can be put in
// another order (ChainOrder).
#pragma once

#include <juce_dsp/juce_dsp.h>
#include <rnnoise.h>
#include "DeepFilter.h"
#include "AiVoice.h"
#include <atomic>
#include <array>
#include <cmath>
#include <complex>
#include <vector>

namespace clarus
{

//==============================================================================
/** The order of the steps between the mic gain and the output gain, packed into one number
    (4 bits a step) so the audio thread can read it at once. */
struct ChainOrder
{
    enum Stage { clean, lowCut, gate, changer, tone, comp, deess, numStages };
    static constexpr juce::uint32 standard = 0x6543210;   // the first step in the lowest 4 bits

    static int at (juce::uint32 order, int place) noexcept { return (int) ((order >> (4 * place)) & 15); }

    /** "clean,lowcut,gate,changer,tone,comp,deess" in any order. A list that leaves one out,
        or names one twice, gives the standard order. */
    static juce::uint32 parse (const juce::String& text)
    {
        static const char* const names[] = { "clean", "lowcut", "gate", "changer", "tone", "comp", "deess" };
        const auto list = juce::StringArray::fromTokens (text, ",", {});
        if (list.size() != numStages) return standard;
        juce::uint32 order = 0;
        int seen = 0;
        for (int i = 0; i < numStages; ++i)
        {
            int stage = 0;
            while (stage < numStages && list[i].trim() != names[stage]) ++stage;
            if (stage == numStages || (seen & (1 << stage)) != 0) return standard;
            seen |= 1 << stage;
            order |= (juce::uint32) stage << (4 * i);
        }
        return order;
    }
};

//==============================================================================
/** One point of the Equalizer. The five that were there before the others keep their names,
    places and shapes, so older settings sound the same. */
struct EqPoint
{
    static constexpr int count = 10;
    static constexpr const char* names[count] = { "sub", "low", "mud", "body", "mid", "nose", "clarity", "edge", "high", "top" };
    enum Shape { bell, lowShelf, highShelf };

    EqPoint (float f, float width = 1.0f, int s = bell) : hz (f), q (width), shape (s) {}
    std::atomic<float> db { 0.0f }, hz, q;
    std::atomic<int>   shape;
};

//==============================================================================
/** All user-facing settings. Written from the control thread, read from the
    audio thread. `version` is bumped on every change so the audio thread knows
    when to recompute filter coefficients. */
struct ChainParams
{
    std::atomic<float> inputGainDb   { 0.0f };
    std::atomic<float> outputGainDb  { 0.0f };
    std::atomic<bool>  mute          { false };

    std::atomic<bool>  lowCutEnabled { true };
    std::atomic<float> lowCutHz      { 70.0f };
    std::atomic<bool>  lowCutSteep   { false };   // 24 dB per octave instead of 12

    std::atomic<bool>  gateEnabled     { false };
    std::atomic<float> gateThresholdDb { -50.0f };
    std::atomic<float> gateRangeDb     { 18.0f }; // how far the sound between words is turned down

    std::atomic<bool>  humEnabled    { true };
    std::atomic<float> humHz         { 50.0f };   // 50 (most of the world) or 60 (Americas)
    std::atomic<int>   humHarmonics  { 3 };       // how many multiples of the mains frequency get a notch

    std::atomic<bool>  denoiseEnabled { true };
    std::atomic<float> denoiseAmount  { 0.5f };   // 0..1
    std::atomic<float> denoiseTestVad { -2.0f };  // testing only: >= -1 replaces the voice detector's output
    std::atomic<int>   denoiseMode    { 0 };      // 0 = noise profile + voice model, 1 = noise profile only, 2 = voice model only
    std::atomic<int>   denoiseQuality { 0 };      // 0 = standard (RNNoise), 1 = high quality (DeepFilterNet 3, replaces both stages)

    std::atomic<bool>  dereverbEnabled { false };
    std::atomic<float> dereverbAmount  { 0.5f };  // 0..1

    std::atomic<bool>  eqEnabled { false };
    EqPoint eq[EqPoint::count] { { 40.0f }, { 120.0f, 1.0f, EqPoint::lowShelf }, { 300.0f }, { 600.0f }, { 1200.0f, 0.9f },
                                 { 2000.0f }, { 3000.0f }, { 5000.0f }, { 8000.0f, 1.0f, EqPoint::highShelf }, { 13000.0f } };

    std::atomic<bool>  colorEnabled { false };
    std::atomic<float> colorX       { 0.0f };     // -1 warm .. +1 bright
    std::atomic<float> colorY       { 0.0f };     // -1 echo .. +1 presence
    std::atomic<float> colorRadio   { 0.0f };     // 0..1 fuller, denser "radio host" voice
    std::atomic<float> colorRoom    { 0.0f };     // 0..1 small natural room around the voice
    std::atomic<float> colorPitch   { 0.0f };     // semitones, -4..+4

    std::atomic<bool>  changerEnabled { false };
    std::atomic<int>   changerEffect  { 0 };      // see VoiceChanger::Effect
    std::atomic<float> changerAmount  { 0.6f };   // 0..1
    std::atomic<float> aiVoicePitch   { 0.0f };   // semitones, for the AI voice (changer effect 16)
    std::atomic<float> aiVoiceTarget  { 0.0f };   // Hz: the ready voice's usual pitch; the key then follows the speaker (0 = off)
    std::atomic<int>   aiVoiceFor     { -1 };     // a built-in voice the AI voice stands in for, once it's ready (-1 = none)
    std::atomic<int>   aiVoiceStyle   { 0 };      // AiVoiceStyle: 0 none, 1 elder, 2 goth

    std::atomic<bool>  deessEnabled { false };
    std::atomic<float> deessAmount  { 0.5f };     // 0..1

    std::atomic<bool>  compEnabled     { false };
    std::atomic<float> compThresholdDb { -18.0f };
    std::atomic<float> compRatio       { 3.0f };
    std::atomic<float> compAttackMs    { 10.0f };
    std::atomic<float> compReleaseMs   { 120.0f };
    std::atomic<float> compMakeupDb    { 0.0f };

    std::atomic<bool>  limiterEnabled     { true };
    std::atomic<float> limiterThresholdDb { -1.0f };
    std::atomic<float> limiterReleaseMs   { 120.0f };

    std::atomic<juce::uint32> order { ChainOrder::standard };

    std::atomic<int>   version { 1 };
    void touch() noexcept { version.fetch_add (1); }
};

//==============================================================================
/** Plain biquad (RBJ cookbook formulas, transposed direct form II).
    Coefficients are computed without allocating, so it is safe to retune
    from the audio thread. */
class Biquad
{
public:
    void reset() noexcept { z1 = z2 = 0.0; }

    inline float process (float x) noexcept
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return (float) y;
    }

    /** The other filter's response, but this one's sound so far. */
    void copyShape (const Biquad& o) noexcept { b0 = o.b0; b1 = o.b1; b2 = o.b2; a1 = o.a1; a2 = o.a2; }

    void setBypass() noexcept { b0 = 1.0; b1 = b2 = a1 = a2 = 0.0; }

    /** |H|^2 at one frequency (for working out what the EQ does to loudness). */
    double powerAt (double sampleRate, double freq) const noexcept
    {
        const double w = juce::MathConstants<double>::twoPi * freq / sampleRate;
        const std::complex<double> z1i = std::polar (1.0, -w), z2i = std::polar (1.0, -2.0 * w);
        const auto h = (b0 + b1 * z1i + b2 * z2i) / (1.0 + a1 * z1i + a2 * z2i);
        return std::norm (h);
    }

    void setNotch (double sampleRate, double freq, double q) noexcept
    {
        const double w = omega (sampleRate, freq), cs = std::cos (w), alpha = std::sin (w) / (2.0 * q);
        set (1.0, -2.0 * cs, 1.0, 1.0 + alpha, -2.0 * cs, 1.0 - alpha);
    }

    void setHighPass (double sampleRate, double freq, double q) noexcept
    {
        const double w = omega (sampleRate, freq), cs = std::cos (w), alpha = std::sin (w) / (2.0 * q);
        set ((1.0 + cs) * 0.5, -(1.0 + cs), (1.0 + cs) * 0.5, 1.0 + alpha, -2.0 * cs, 1.0 - alpha);
    }

    void setLowPass (double sampleRate, double freq, double q) noexcept
    {
        const double w = omega (sampleRate, freq), cs = std::cos (w), alpha = std::sin (w) / (2.0 * q);
        set ((1.0 - cs) * 0.5, 1.0 - cs, (1.0 - cs) * 0.5, 1.0 + alpha, -2.0 * cs, 1.0 - alpha);
    }

    void setPeak (double sampleRate, double freq, double q, double gainDb) noexcept
    {
        const double A = std::pow (10.0, gainDb / 40.0);
        const double w = omega (sampleRate, freq), cs = std::cos (w), alpha = std::sin (w) / (2.0 * q);
        set (1.0 + alpha * A, -2.0 * cs, 1.0 - alpha * A, 1.0 + alpha / A, -2.0 * cs, 1.0 - alpha / A);
    }

    void setLowShelf (double sampleRate, double freq, double gainDb) noexcept
    {
        const double A = std::pow (10.0, gainDb / 40.0);
        const double w = omega (sampleRate, freq), cs = std::cos (w), sn = std::sin (w);
        const double beta = 2.0 * std::sqrt (A) * (sn / 2.0 * std::sqrt (2.0));
        set (A * ((A + 1) - (A - 1) * cs + beta),
             2 * A * ((A - 1) - (A + 1) * cs),
             A * ((A + 1) - (A - 1) * cs - beta),
             (A + 1) + (A - 1) * cs + beta,
             -2 * ((A - 1) + (A + 1) * cs),
             (A + 1) + (A - 1) * cs - beta);
    }

    void setHighShelf (double sampleRate, double freq, double gainDb) noexcept
    {
        const double A = std::pow (10.0, gainDb / 40.0);
        const double w = omega (sampleRate, freq), cs = std::cos (w), sn = std::sin (w);
        const double beta = 2.0 * std::sqrt (A) * (sn / 2.0 * std::sqrt (2.0));
        set (A * ((A + 1) + (A - 1) * cs + beta),
             -2 * A * ((A - 1) + (A + 1) * cs),
             A * ((A + 1) + (A - 1) * cs - beta),
             (A + 1) - (A - 1) * cs + beta,
             2 * ((A - 1) - (A + 1) * cs),
             (A + 1) - (A - 1) * cs - beta);
    }

private:
    static double omega (double sampleRate, double freq) noexcept
    {
        return juce::MathConstants<double>::twoPi * juce::jlimit (1.0, sampleRate * 0.49, freq) / sampleRate;
    }

    void set (double nb0, double nb1, double nb2, double na0, double na1, double na2) noexcept
    {
        b0 = nb0 / na0; b1 = nb1 / na0; b2 = nb2 / na0; a1 = na1 / na0; a2 = na2 / na0;
    }

    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0, z1 = 0.0, z2 = 0.0;
};

//==============================================================================
/** Removes mains hum: one narrow notch on the mains frequency and one on each
    harmonic. The notches keep a roughly constant width in Hz, so the voice
    around them is left alone. */
class HumRemover
{
public:
    static constexpr int maxHarmonics = 12;

    void prepare (double sr) noexcept { sampleRate = sr; for (auto& f : filters) f.reset(); }

    void setFrequency (double mainsHz, int numHarmonics) noexcept
    {
        active = 0;
        for (int h = 1; h <= juce::jlimit (1, maxHarmonics, numHarmonics); ++h)
        {
            const double f = mainsHz * h;
            if (f > sampleRate * 0.45)
                break;

            const double bandwidthHz = 3.0 + 0.012 * f;   // a little wider higher up, to follow mains drift
            filters[(size_t) active++].setNotch (sampleRate, f, f / bandwidthHz);
        }
    }

    inline float process (float x) noexcept
    {
        for (int i = 0; i < active; ++i)
            x = filters[(size_t) i].process (x);
        return x;
    }

private:
    std::array<Biquad, maxHarmonics> filters;
    double sampleRate = 48000.0;
    int active = 0;
};

//==============================================================================
/** Noise-profile suppressor: removes steady noise (hiss, whine, electrical
    buzz) even while you are talking.

    The signal is cut into overlapping frames and moved to the frequency
    domain. For every frequency bin we keep an estimate of how loud the noise
    is there, and turn the bin down by a Wiener gain according to how far the
    signal stands above that noise. Bins that carry voice pass; bins that only
    carry noise are turned down, also in the middle of a word.

    The noise estimate is learned automatically:
      - when a voice detector is available (the RNNoise stage reports how
        likely the current sound is speech), the estimate is averaged over the
        moments nobody is talking;
      - otherwise, and until enough silence has been heard, it falls back to
        tracking the minimum level each bin reaches ("minimum statistics").

    The gain uses the decision-directed rule (Ephraim & Malah), which avoids
    the watery "musical noise" of plain spectral subtraction.

    Adds fftSize samples of delay (about 10 ms at 48 kHz). */
class Denoiser
{
public:
    void prepare (double sampleRate)
    {
        order   = sampleRate > 50000.0 ? 10 : 9;
        fftSize = 1 << order;
        hop     = fftSize / 4;
        bins    = fftSize / 2 + 1;

        fft = std::make_unique<juce::dsp::FFT> (order);

        window.assign ((size_t) fftSize, 0.0f);
        for (int i = 0; i < fftSize; ++i)   // sqrt-Hann: used on the way in and on the way out
            window[(size_t) i] = (float) std::sqrt (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / fftSize));

        inBuf.assign ((size_t) fftSize, 0.0f);
        outBuf.assign ((size_t) fftSize, 0.0f);
        fftData.assign ((size_t) fftSize * 2, 0.0f);
        power.assign ((size_t) bins, 0.0f);
        smooth.assign ((size_t) bins, 0.0f);
        minCur.assign ((size_t) bins, 0.0f);
        minPrev.assign ((size_t) bins, 0.0f);
        learned.assign ((size_t) bins, 0.0f);
        prevClean.assign ((size_t) bins, 0.0f);
        gain.assign ((size_t) bins, 1.0f);

        const double framesPerSecond = sampleRate / hop;
        framesPerMinWindow = juce::jmax (8, (int) (0.6 * framesPerSecond));
        learnRate          = (float) (1.0 / (0.5 * framesPerSecond));     // half-second average
        framesToTrust      = (int) (0.4 * framesPerSecond);               // silence needed before the learned profile is used
        hangFrames         = (int) (0.12 * framesPerSecond);              // wait this long after speech before learning again
        presenceRelease    = (float) (1.0 / (0.15 * framesPerSecond));
        presence           = 0.0f;

        writePos = hopCount = frameCount = learnedFrames = quietFrames = 0;
        primed = false;
        speechProbability = -1.0f;
    }

    int getLatencySamples() const noexcept { return fftSize; }

    void setAmount (float amount01) noexcept
    {
        const float a = juce::jlimit (0.0f, 1.0f, amount01);
        // above 50 % it digs deeper still, so 100 % really takes hiss and buzz away
        const float beyond = juce::jmax (0.0f, a - 0.5f);
        floorGain    = std::pow (10.0f, -(6.0f + 22.0f * a + 10.0f * beyond) / 20.0f);   // how far a noise-only bin is turned down
        overEstimate = 1.0f + 1.0f * a;                                  // treat the noise as a bit louder than measured
        speechFloorGain = std::pow (10.0f, -(5.0f + 12.0f * a + 16.0f * beyond) / 20.0f); // the gentler limit used while you are speaking
    }

    /** 0..1 from the voice detector, or a negative number when there is none. */
    void setSpeechProbability (float p) noexcept { speechProbability = p; }

    inline float process (float x) noexcept
    {
        inBuf[(size_t) writePos] = x;
        const float y = outBuf[(size_t) writePos];
        outBuf[(size_t) writePos] = 0.0f;

        if (++writePos == fftSize)
            writePos = 0;

        if (++hopCount == hop)
        {
            hopCount = 0;
            processFrame();
        }

        return y;
    }

private:
    void processFrame() noexcept
    {
        for (int i = 0; i < fftSize; ++i)
        {
            fftData[(size_t) i] = inBuf[(size_t) ((writePos + i) & (fftSize - 1))] * window[(size_t) i];
            fftData[(size_t) (fftSize + i)] = 0.0f;
        }

        fft->performRealOnlyForwardTransform (fftData.data(), true);

        // Power per bin, a smoothed copy, and the running minimum of that copy
        float framePower = 0.0f;

        for (int k = 0; k < bins; ++k)
        {
            const float re = fftData[(size_t) (2 * k)], im = fftData[(size_t) (2 * k + 1)];
            const float p = re * re + im * im;
            power[(size_t) k] = p;
            framePower += p;

            auto& sm = smooth[(size_t) k];
            sm = primed ? 0.8f * sm + 0.2f * p : p;

            if (! primed) { minCur[(size_t) k] = sm; minPrev[(size_t) k] = sm; }
            else if (sm < minCur[(size_t) k]) minCur[(size_t) k] = sm;
        }

        primed = true;

        if (++frameCount >= framesPerMinWindow)
        {
            frameCount = 0;
            for (int k = 0; k < bins; ++k)
            {
                minPrev[(size_t) k] = minCur[(size_t) k];
                minCur[(size_t) k]  = smooth[(size_t) k];
            }
        }

        // Total noise according to the minimum tracker, and from it a simple
        // "someone is talking" measure for when there is no voice detector.
        float floorSum = 0.0f;
        for (int k = 0; k < bins; ++k)
            floorSum += minBias * juce::jmin (minCur[(size_t) k], minPrev[(size_t) k]);

        const float talking = speechProbability >= 0.0f ? speechProbability
                                                        : (framePower > 8.0f * floorSum ? 1.0f : 0.0f);

        // presence: 0 in silence, 1 while speaking; rises at once, falls over about 150 ms
        presence = talking > presence ? talking : presence + presenceRelease * (talking - presence);

        // While speaking, hold back: a quieter cut and no over-estimate, so the
        // breath and "air" of the voice are not thrown out with the noise.
        const float floorNow = floorGain + presence * (juce::jmax (floorGain, speechFloorGain) - floorGain);
        const float overNow  = overEstimate + presence * (1.0f - overEstimate);

        // Learn the noise profile while nobody is talking. Two conditions:
        // the voice detector says "no speech" and has said so for a moment,
        // and the frame is not much louder than the noise we already know
        // (so a word the detector misses cannot be learned as noise).
        if (speechProbability >= 0.0f)
        {
            quietFrames = speechProbability < 0.25f ? quietFrames + 1 : 0;

            if (quietFrames > hangFrames)
            {
                // The yardstick is the minimum-tracking estimate, which cannot be
                // fooled by a voice the detector fails to recognise.
                if (framePower < 4.0f * floorSum)
                {
                    const float rate = learnedFrames == 0 ? 1.0f : learnRate;
                    for (int k = 0; k < bins; ++k)
                        learned[(size_t) k] += rate * (power[(size_t) k] - learned[(size_t) k]);

                    ++learnedFrames;
                }
            }
        }

        const bool useLearned = learnedFrames >= framesToTrust;

        // Wiener gain per bin with decision-directed SNR smoothing
        for (int k = 0; k < bins; ++k)
        {
            const float noise = overNow * (useLearned ? learned[(size_t) k]
                                                           : minBias * juce::jmin (minCur[(size_t) k], minPrev[(size_t) k]))
                                + 1.0e-20f;

            const float post  = power[(size_t) k] / noise;
            const float prio  = 0.98f * (prevClean[(size_t) k] / noise) + 0.02f * juce::jmax (0.0f, post - 1.0f);
            const float g     = juce::jmax (floorNow, prio / (1.0f + prio));

            gain[(size_t) k]      = g;
            prevClean[(size_t) k] = g * g * power[(size_t) k];
        }

        for (int k = 0; k < bins; ++k)
        {
            // a light blur across neighbouring bins keeps single bins from chirping
            const float a = gain[(size_t) juce::jmax (0, k - 1)];
            const float b = gain[(size_t) k];
            const float c = gain[(size_t) juce::jmin (bins - 1, k + 1)];
            const float g = 0.2f * a + 0.6f * b + 0.2f * c;

            fftData[(size_t) (2 * k)]     *= g;
            fftData[(size_t) (2 * k + 1)] *= g;
        }

        fft->performRealOnlyInverseTransform (fftData.data());

        // Overlap-add. sqrt-Hann twice = Hann, and four overlapping Hann
        // windows add up to 2, hence the 0.5.
        for (int i = 0; i < fftSize; ++i)
            outBuf[(size_t) ((writePos + i) & (fftSize - 1))] += 0.5f * fftData[(size_t) i] * window[(size_t) i];
    }

    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> window, inBuf, outBuf, fftData, power, smooth, minCur, minPrev, learned, prevClean, gain;
    int order = 9, fftSize = 512, hop = 128, bins = 257;
    int writePos = 0, hopCount = 0, frameCount = 0, framesPerMinWindow = 200;
    int learnedFrames = 0, quietFrames = 0, framesToTrust = 150, hangFrames = 45;
    bool primed = false;
    float floorGain = 0.1f, overEstimate = 1.5f, learnRate = 0.01f, speechProbability = -1.0f;
    float presence = 0.0f, presenceRelease = 0.02f, speechFloorGain = 0.4f;   // 0.4 = about -8 dB
    static constexpr float minBias = 2.5f;   // the minimum of a smoothed power underestimates the mean
};

//==============================================================================
/** Room echo reduction (de-reverb) for a bare or empty room.

    In such a room the voice is followed by a tail of reflections that dies away
    over half a second or more. That tail is what makes a voice sound far away;
    the first reflections, within about 20 ms, are part of a natural voice and
    are kept.

    The echo is modelled the way a room makes it: each band of the voice heard
    now comes back later, a set amount quieter, and dies away at the room's rate
    (a statistical late-reverb model in the style of Habets). Only the cleaned
    voice feeds the model, so the echo does not count itself twice. A band is
    then turned down by the share of it that the model says is echo, gently
    (power subtraction), and only a little where the voice is clearly louder
    than the echo, so steady vowels, soft words and word endings stay whole.
    Gains are blurred across neighbouring bands, come back up at once when the
    voice starts and fall back over about 30 ms, so nothing chops.

    "Amount" sets how loud and how long the echo is assumed to be (12 dB under
    the voice with 0.35 s of decay, up to 1 dB under with 0.95 s), and how far a
    band that is only echo may be turned down (4 to 18 dB).
    Adds fftSize samples of delay (about 10 ms at 48 kHz) while it is on. */
class Dereverb
{
public:
    void prepare (double sr)
    {
        sampleRate = sr;
        order   = sr > 50000.0 ? 10 : 9;
        fftSize = 1 << order;
        hop     = fftSize / 4;
        bins    = fftSize / 2 + 1;

        fft = std::make_unique<juce::dsp::FFT> (order);

        window.assign ((size_t) fftSize, 0.0f);
        for (int i = 0; i < fftSize; ++i)   // sqrt-Hann in and out, as in the Denoiser
            window[(size_t) i] = (float) std::sqrt (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / fftSize));

        delayFrames = juce::jmax (2, (int) std::lround (0.02 * sr / hop));   // the echo counts from about 20 ms on

        const double hopSeconds = hop / sr;
        rise = (float) std::exp (-hopSeconds / 0.002);   // gain comes back up in about 2 ms
        fall = (float) std::exp (-hopSeconds / 0.030);   // and goes down over about 30 ms

        inBuf.assign ((size_t) fftSize, 0.0f);
        outBuf.assign ((size_t) fftSize, 0.0f);
        fftData.assign ((size_t) fftSize * 2, 0.0f);
        history.assign ((size_t) (bins * delayFrames), 0.0f);
        smooth.assign ((size_t) bins, 0.0f);
        echo.assign ((size_t) bins, 0.0f);
        blurPower.assign ((size_t) bins, 0.0f);
        blurEcho.assign ((size_t) bins, 0.0f);
        gainDb.assign ((size_t) bins, 0.0f);
        setAmount (amount);
        reset();
    }

    /** Forgets the sound heard so far. Does not allocate: safe on the audio thread. */
    void reset() noexcept
    {
        std::fill (inBuf.begin(), inBuf.end(), 0.0f);
        std::fill (outBuf.begin(), outBuf.end(), 0.0f);
        std::fill (history.begin(), history.end(), 0.0f);
        std::fill (smooth.begin(), smooth.end(), 0.0f);
        std::fill (echo.begin(), echo.end(), 0.0f);
        std::fill (gainDb.begin(), gainDb.end(), 0.0f);
        writePos = hopCount = historyPos = 0;
    }

    int getLatencySamples() const noexcept { return fftSize; }

    void setAmount (float amount01) noexcept
    {
        amount = juce::jlimit (0.0f, 1.0f, amount01);
        const double t60     = 0.35 + 0.6 * amount;                  // assumed decay time of the room, seconds
        const double echoDb  = -12.0 + 11.0 * amount;                // assumed loudness of the whole echo vs the voice
        const double perHop  = std::exp (-13.8155 * hop / sampleRate / t60);   // power left after one hop
        decay     = (float) perHop;
        echoInput = (float) (std::pow (10.0, echoDb / 10.0) * std::pow (perHop, delayFrames) * (1.0 - perHop));
        floorPower = std::pow (10.0f, -(4.0f + 14.0f * amount) / 10.0f);
    }

    inline float process (float x) noexcept
    {
        inBuf[(size_t) writePos] = x;
        const float y = outBuf[(size_t) writePos];
        outBuf[(size_t) writePos] = 0.0f;

        if (++writePos == fftSize)
            writePos = 0;

        if (++hopCount == hop)
        {
            hopCount = 0;
            processFrame();
        }

        return y;
    }

private:
    void processFrame() noexcept
    {
        for (int i = 0; i < fftSize; ++i)
        {
            fftData[(size_t) i] = inBuf[(size_t) ((writePos + i) & (fftSize - 1))] * window[(size_t) i];
            fftData[(size_t) (fftSize + i)] = 0.0f;
        }

        fft->performRealOnlyForwardTransform (fftData.data(), true);

        // The voice that went into the room delayFrames ago now starts coming back as echo
        float* past = history.data() + (size_t) historyPos * (size_t) bins;

        for (int k = 0; k < bins; ++k)
        {
            const float re = fftData[(size_t) (2 * k)], im = fftData[(size_t) (2 * k + 1)];
            const float p = re * re + im * im;
            smooth[(size_t) k] = 0.5f * smooth[(size_t) k] + 0.5f * p;
            echo[(size_t) k]   = decay * echo[(size_t) k] + echoInput * past[k];
        }

        // Echo is smooth across frequency, the voice's harmonics are not: compare both over 5 bands
        static constexpr float blur[5] = { 0.1f, 0.2f, 0.4f, 0.2f, 0.1f };
        for (int k = 0; k < bins; ++k)
        {
            float sp = 0.0f, se = 0.0f;
            for (int j = -2; j <= 2; ++j)
            {
                const auto b = (size_t) juce::jlimit (0, bins - 1, k + j);
                sp += blur[j + 2] * smooth[b];
                se += blur[j + 2] * echo[b];
            }
            blurPower[(size_t) k] = sp;
            blurEcho[(size_t) k]  = se;
        }

        for (int k = 0; k < bins; ++k)
        {
            // Share of the band that is echo. Where the voice is clearly louder, take away
            // just the echo; where the band is mostly echo, take away a little more.
            const float share = blurEcho[(size_t) k] / (blurPower[(size_t) k] + 1.0e-20f);
            const float over  = 1.0f + juce::jmin (share, 1.0f);
            const float g2    = juce::jlimit (floorPower, 1.0f, 1.0f - over * share);

            // The cleaned voice is what will turn into echo later
            past[k] = juce::jmin (fftData[(size_t) (2 * k)] * fftData[(size_t) (2 * k)]
                                    + fftData[(size_t) (2 * k + 1)] * fftData[(size_t) (2 * k + 1)],
                                  g2 * smooth[(size_t) k]);

            const float target = 10.0f * std::log10 (g2);
            auto& gd = gainDb[(size_t) k];
            const float a = target > gd ? rise : fall;
            gd = a * gd + (1.0f - a) * target;

            const float g = std::pow (10.0f, gd * 0.05f);
            fftData[(size_t) (2 * k)]     *= g;
            fftData[(size_t) (2 * k + 1)] *= g;
        }

        if (++historyPos == delayFrames)
            historyPos = 0;

        fft->performRealOnlyInverseTransform (fftData.data());

        for (int i = 0; i < fftSize; ++i)
            outBuf[(size_t) ((writePos + i) & (fftSize - 1))] += 0.5f * fftData[(size_t) i] * window[(size_t) i];
    }

    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> window, inBuf, outBuf, fftData, history, smooth, echo, blurPower, blurEcho, gainDb;
    double sampleRate = 48000.0;
    int order = 9, fftSize = 512, hop = 128, bins = 257, delayFrames = 8;
    int writePos = 0, hopCount = 0, historyPos = 0;
    float amount = 0.5f, decay = 0.9f, echoInput = 0.0f, floorPower = 0.1f, rise = 0.0f, fall = 0.9f;
};

//==============================================================================
/** Noise reduction with RNNoise, a small neural network trained to tell speech
    from noise. It copes with noise that changes and with hiss that sits right
    on top of the voice, which the classic method cannot do cleanly.

    RNNoise only works at 48 kHz, in blocks of 480 samples. "Amount" limits how
    far the noise may be turned down, by blending the cleaned signal with the
    (equally delayed) original. */
class VoiceModelDenoiser
{
public:
    static constexpr int frameSize = 480;
    static constexpr int modelDelay = 480;   // RNNoise's own look-ahead, measured

    ~VoiceModelDenoiser() { if (state != nullptr) rnnoise_destroy (state); }

    static bool supports (double sampleRate) noexcept { return std::abs (sampleRate - 48000.0) < 1.0; }

    void prepare()
    {
        if (state != nullptr)
            rnnoise_destroy (state);

        state = rnnoise_create (nullptr);
        in.fill (0.0f);
        out.fill (0.0f);
        dry.fill (0.0f);
        pos = dryPos = 0;
        speech = talking = 0.0f;
        wetNow = wet;
    }

    int getLatencySamples() const noexcept { return frameSize + modelDelay; }

    /** How likely the last block was speech, 0..1 (RNNoise's own voice detector). */
    float getSpeechProbability() const noexcept { return speech; }

    void setAmount (float amount01) noexcept
    {
        const float a = juce::jlimit (0.0f, 1.0f, amount01);
        // 0 % = untouched, 50 % = noise down by up to 20 dB, 100 % = everything the model removes
        wet = a >= 0.999f ? 1.0f : 1.0f - std::pow (10.0f, -(40.0f * a) / 20.0f);
        // low amounts stay natural; high amounts clean harder under the voice, and at
        // 100 % the model has the whole say while you talk too (before 1.7.24 a quarter
        // of the original, hiss and buzz included, still came through under words)
        speechEase = juce::jmin (0.75f, 1.0f - a);
    }

    inline float process (float x) noexcept
    {
        const float delayedDry = dry[(size_t) dryPos];
        dry[(size_t) dryPos] = x;
        if (++dryPos == (int) dry.size())
            dryPos = 0;

        in[(size_t) pos] = x * 32768.0f;   // RNNoise expects 16-bit scale
        const float cleaned = out[(size_t) pos] * (1.0f / 32768.0f);

        if (++pos == frameSize)
        {
            pos = 0;
            speech = rnnoise_process_frame (state, out.data(), in.data());

            // While you speak the model is eased off: it is at its best closing
            // the gaps between words, and at its worst it shaves the top off a
            // voice. "talking" rises at once and falls over about 200 ms.
            talking = speech > talking ? speech : talking + 0.05f * (speech - talking);
            wetNow  = wet * (1.0f - speechEase * juce::jlimit (0.0f, 1.0f, talking));
        }

        return wetNow * cleaned + (1.0f - wetNow) * delayedDry;
    }

private:
    DenoiseState* state = nullptr;
    std::array<float, frameSize> in {}, out {};
    std::array<float, frameSize + modelDelay> dry {};
    int pos = 0, dryPos = 0;
    float wet = 0.9f, wetNow = 0.9f, speech = 0.0f, talking = 0.0f;
    float speechEase = 0.5f;   // how far the model is eased off during speech
};

//==============================================================================
/** Voice colour: one two-way control for the character of the voice.

    x (-1..1): left makes the voice warmer and deeper, right makes it brighter
               and thinner. Done by tilting the spectrum around 1 kHz.
    y (-1..1): up adds presence (a lift around 3 kHz that helps speech cut
               through); down adds a short echo.

    At x = 0, y = 0 it changes nothing. Adds no delay to the direct sound. */
/** Shifts the pitch up or down by a few semitones without changing the speed.

    Two read heads move through a short delay line slower or faster than it is
    written; each fades in and out (Hann window) while the other takes over, so
    the jumps back are never heard. Simple and low-delay (about 20 ms on
    average), with a slight grain at bigger shifts. Formants move with the
    pitch, so large shifts start to sound cartoonish: hence the small range. */
class PitchShifter
{
public:
    void prepare (double sr)
    {
        window = juce::jmax (64, (int) (0.040 * sr));
        buffer.assign ((size_t) juce::nextPowerOfTwo (window + 16), 0.0f);
        mask = (int) buffer.size() - 1;
        writePos = 0;
        phase = 0.0;
    }

    void setSemitones (float st) noexcept
    {
        step = (1.0 - std::pow (2.0, st / 12.0)) / window;   // how fast the delay grows per sample
    }

    inline float process (float x) noexcept
    {
        buffer[(size_t) writePos] = x;

        const double p1 = phase, p2 = phase + 0.5 < 1.0 ? phase + 0.5 : phase - 0.5;
        const float y = read (p1) * hann (p1) + read (p2) * hann (p2);

        phase += step;
        if (phase >= 1.0) phase -= 1.0;
        if (phase < 0.0)  phase += 1.0;
        writePos = (writePos + 1) & mask;
        return y;
    }

private:
    static float hann (double p) noexcept { return (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * p)); }

    float read (double p) const noexcept
    {
        const double delay = 4.0 + p * window;
        const double pos = writePos - delay;
        const int i = (int) std::floor (pos);
        const float t = (float) (pos - i);
        const float a = buffer[(size_t) (i & mask)], b = buffer[(size_t) ((i + 1) & mask)];
        return a + t * (b - a);
    }

    std::vector<float> buffer;
    int window = 1920, mask = 0, writePos = 0;
    double phase = 0.0, step = 0.0;
};

/** Changes pitch and voice character (formants) separately, for believable
    voices like a girl, a boy or a grandpa.

    How it works (pitch-synchronous overlap-add): a small pitch tracker finds
    the length of one vibration of the voice (its period). Two-period slices
    of the input are cut out exactly one period apart and laid down again
    closer together (higher voice) or further apart (lower voice). Each slice
    keeps its own shape, so the vowels stay natural; reading the slice a
    little faster or slower moves the formants up or down on their own, which
    is what makes a voice sound younger, older, female or male. Breathy and
    "s" sounds have no pitch and are passed through with only the formant move.

    It can also aim at a target voice instead of a fixed shift: it learns the
    speaker's average pitch over a few seconds and moves it to a typical pitch
    for the target (a woman about 210 Hz, a child about 280 Hz...), and moves
    the voice character by the typical difference between the two voices.
    The speaker's own intonation stays, and it works for low and high voices.

    Old voices get "jitter" and "shimmer": tiny random changes in the length
    and loudness of each vibration, which is what makes a voice sound aged
    and rough.

    Adds about 35 ms of delay. */
class FormantShifter
{
public:
    void prepare (double sr)
    {
        fs = sr;
        size = juce::nextPowerOfTwo ((int) (0.25 * sr));
        mask = size - 1;
        in.assign ((size_t) size, 0.0f);
        out.assign ((size_t) size, 0.0f);
        latency = (int) (0.035 * sr);
        unvoicedPeriod = 0.006 * sr;
        noiseSpacing = unvoicedPeriod;
        minPeriod = sr / 450.0;
        maxPeriod = sr / 75.0;
        t = 0;
        nextMark = (double) latency;
        lastA = -1.0;
        period = unvoicedPeriod;
        voiced = false;
        vibPhase = 0.0;
        speakerLog = std::log2 (120.0);
        voicedFrames = 0;
        decLp1.setLowPass (sr, 2200.0, 0.707); decLp2.setLowPass (sr, 2200.0, 0.707);
        decLp1.reset(); decLp2.reset();
        dec.assign (1024, 0.0f);
        decPos = 0;
        set (0.0f, 0.0f);
    }

    void set (float pitchSemis, float formantSemis, float vibratoSemis = 0.0f, float vibratoHz = 5.5f) noexcept
    {
        targetHz = 0.0;   // fixed shift
        ratio = std::pow (2.0, pitchSemis / 12.0);
        formant = std::pow (2.0, formantSemis / 12.0);
        vibDepth = vibratoSemis;
        vibRate = vibratoHz;
    }

    /** Aim at a voice: its typical pitch (Hz) and voice size (1 = adult man,
        about 1.17 = adult woman, 1.3 = child). `strength` 1 = all the way. */
    void setTarget (double pitchHz, double voiceSize, double strength,
                    float vibratoSemis = 0.0f, float vibratoHz = 5.5f, double intonationRange = 1.0) noexcept
    {
        intonation = intonationRange;
        targetHz = pitchHz;
        targetSize = voiceSize;
        targetStrength = strength;
        vibDepth = vibratoSemis;
        vibRate = vibratoHz;
        updateTarget();
    }

    /** Tiny random changes per vibration (fractions, e.g. 0.02 = 2 %). */
    void setRoughness (float jitterAmount, float shimmerAmount) noexcept
    {
        jitter = jitterAmount;
        shimmer = shimmerAmount;
    }

    double getSpeakerPitch() const noexcept { return std::pow (2.0, speakerLog); }
    // For the test program: what the tracker currently believes
    bool isVoiced() const noexcept { return voiced; }
    double currentPeriod() const noexcept { return period; }
    double currentRatio() const noexcept { return ratio; }
    double currentFormant() const noexcept { return formant; }

    int getLatencySamples() const noexcept { return latency; }

    inline float process (float x) noexcept
    {
        in[(size_t) (t & mask)] = x;
        fullPower += ((double) x * x - fullPower) * (1.0 / 1280.0);   // loudness of the whole band, about 27 ms

        // A quarter-rate copy for the pitch tracker, checked every 256 samples
        const float d = decLp2.process (decLp1.process (x));
        if ((t & 3) == 0)
        {
            dec[(size_t) (decPos & 1023)] = d;
            if ((++decPos & 63) == 0)
                trackPitch();
        }

        // Lay down every slice whose window starts now
        while (nextMark - outPeriod() <= (double) t)
            addGrain();

        const size_t o = (size_t) (t & mask);
        const float y = out[o];
        out[o] = 0.0f;
        ++t;
        return y;
    }

private:
    double outPeriod() const noexcept
    {
        if (! voiced) return noiseSpacing;
        const double vib = vibDepth != 0.0f ? std::pow (2.0, vibDepth * std::sin (vibPhase) / 12.0) : 1.0;

        if (targetHz > 0.0)
        {
            // Target voices: the speaker's ups and downs are kept, scaled by `intonation`
            // (below 1 = a narrower range), around the target's centre, and never far below it,
            // so a woman's voice does not dip into a man's range at the end of a sentence.
            const double inHz = fs / period;
            const double speaker = std::pow (2.0, speakerLog);
            const double centre = speaker * std::pow (targetHz / speaker, targetStrength);
            double outHz = centre * std::pow (inHz / speaker, intonation);
            outHz = juce::jmax (outHz, centre * floorShare);
            return fs / (outHz * vib) * periodJitter;
        }

        return period * periodJitter / (ratio * vib);
    }

    void updateTarget() noexcept
    {
        if (targetHz <= 0.0)
            return;

        // Pitch: from the speaker's average to the target's, keeping the speaker's ups and downs
        const double speaker = std::pow (2.0, speakerLog);
        const double semis = juce::jlimit (-12.0, 14.0, targetStrength * 12.0 * std::log2 (targetHz / speaker));
        ratio = std::pow (2.0, semis / 12.0);

        if (targetSize <= 0.0) { formant = 1.0; return; }   // keep the speaker's own voice size

        // Voice size: guess the speaker's from their pitch (120 Hz -> 1.0, 210 Hz -> 1.17)
        const double t = juce::jlimit (0.0, 1.0, std::log2 (speaker / 120.0) / std::log2 (210.0 / 120.0));
        const double speakerSize = std::pow (1.17, t);
        const double fSemis = juce::jlimit (-6.0, 6.0, targetStrength * 12.0 * std::log2 (targetSize / speakerSize));
        formant = std::pow (2.0, fSemis / 12.0);
    }

    float nextRandom() noexcept   // -1..1
    {
        randomState = randomState * 1664525u + 1013904223u;
        return (float) (randomState >> 8) / 8388608.0f - 1.0f;
    }

    void addGrain() noexcept
    {
        const double T0 = voiced ? period : noiseSpacing;
        periodJitter = voiced && jitter > 0.0f ? 1.0 + jitter * nextRandom() : 1.0;
        const float gain = voiced && shimmer > 0.0f ? 1.0f + shimmer * nextRandom() : 1.0f;
        const double h = outPeriod();                // half the slice length, in output samples
        const double s = nextMark;
        const double target = s - latency;

        // Step through the input in whole periods, staying as close as possible to real time
        double a;
        if (! voiced || lastA < 0.0 || std::abs (target - lastA) > 3.0 * T0)
            a = target;   // breath, "s" and "f" are noise: read them as they come, never repeat a piece
        else
            a = lastA + std::max (0.0, std::round ((target - lastA) / T0)) * T0;

        const double newest = (double) t - formant * h - 2.0;   // input that exists already
        while (a > newest) a -= T0;

        // Line the new slice up with the last one. The pitch tracker's period is only
        // accurate to a few samples, so stepping whole periods drifts a little each time,
        // and two overlapping slices that are a few samples apart partly cancel: the
        // voice sounds phasey, rough and dull. Looking around the guess for the spot
        // where the waveform best matches the last slice keeps every slice in step
        // with the real vibrations of the voice.
        if (voiced && lastA >= 0.0 && a != lastA && std::abs (a - lastA) < 3.5 * T0 && lastWasVoiced)
            a = alignTo (lastA, a, T0, newest);
        else if (voiced && (! lastWasVoiced || a != lastA))
            a = pulseNear (a, T0, newest);   // a new vowel: start on the strongest beat of a vibration
        lastA = a;
        lastWasVoiced = voiced;

        const int start = (int) std::ceil (s - h), end = (int) std::floor (s + h);
        for (int n = juce::jmax (start, (int) t); n <= end; ++n)
        {
            const double j = n - s;
            const float w = gain * (0.5f + 0.5f * (float) std::cos (juce::MathConstants<double>::pi * j / h));
            const double src = a + j * formant;
            const auto i0 = (int64_t) std::floor (src);
            const float frac = (float) (src - (double) i0);
            const float s0 = in[(size_t) (i0 & mask)], s1 = in[(size_t) ((i0 + 1) & mask)];
            out[(size_t) (n & mask)] += w * (s0 + frac * (s1 - s0));
        }

        // Noise slices at a fixed spacing would add a faint buzz at that rate to "s" sounds:
        // vary the spacing a little from slice to slice
        noiseSpacing = unvoicedPeriod * (0.75 + 0.25 * (nextRandom() + 1.0f));

        vibPhase += juce::MathConstants<double>::twoPi * vibRate * h / fs;
        if (vibPhase > juce::MathConstants<double>::twoPi) vibPhase -= juce::MathConstants<double>::twoPi;
        nextMark = s + h;
    }

    /** The middle of the strongest beat within half a period of `guess`: where the
        vocal folds close and each vibration starts. A slice centred there holds one
        whole beat, so laying slices down closer together or further apart gives clean
        new vibrations instead of half beats that sound buzzy. */
    double pulseNear (double guess, double T0, double newest) const noexcept
    {
        const int range = juce::jmax (2, (int) (0.5 * T0));
        const int w = juce::jmax (2, (int) (0.06 * T0));
        const auto g0 = (int64_t) std::llround (guess);
        const auto hi = (int64_t) std::floor (newest);
        int64_t best = g0;
        double bestEnergy = -1.0;
        for (int d = -range; d <= range; ++d)
        {
            const int64_t c = g0 + d;
            if (c > hi) break;
            double e = 0.0;
            for (int j = -w; j <= w; ++j) { const float v = in[(size_t) ((c + j) & mask)]; e += (double) v * v; }
            if (e > bestEnergy) { bestEnergy = e; best = c; }
        }
        return (double) best;
    }

    /** Searches up to a quarter period either side of `guess` for the start that best
        matches the slice at `previous` (normalised cross-correlation over one period),
        first coarsely, then sample by sample around the best. */
    double alignTo (double previous, double guess, double T0, double newest) const noexcept
    {
        const int range = juce::jmax (2, (int) (0.25 * T0));
        const int half = juce::jmax (8, (int) (0.5 * T0));
        const auto p0 = (int64_t) std::llround (previous);
        const auto g0 = (int64_t) std::llround (guess);

        auto score = [&] (int64_t c, int stride) noexcept
        {
            double xy = 0.0, yy = 0.0;
            for (int j = -half; j <= half; j += stride)
            {
                const float u = in[(size_t) ((p0 + j) & mask)], v = in[(size_t) ((c + j) & mask)];
                xy += (double) u * v;
                yy += (double) v * v;
            }
            return yy > 1.0e-12 ? xy / std::sqrt (yy) : -1.0e30;
        };

        int64_t best = g0;
        double bestScore = -1.0e30;
        const auto hi = (int64_t) std::floor (newest);
        for (int d = -range; d <= range; d += 2)
        {
            const int64_t c = g0 + d;
            if (c > hi || c - half < (int64_t) t - (int64_t) size + 8) continue;
            const double sc = score (c, 3);
            if (sc > bestScore) { bestScore = sc; best = c; }
        }
        const int64_t centre = best;
        for (int d = -2; d <= 2; ++d)
        {
            const int64_t c = centre + d;
            if (c > hi) continue;
            const double sc = score (c, 1);
            if (d == -2 || sc > bestScore) { bestScore = sc; best = c; }
        }
        return (double) best;
    }

    /** YIN pitch detection on the quarter-rate copy (75 to 450 Hz). */
    void trackPitch() noexcept
    {
        constexpr int W = 320;
        const double fsd = fs / 4.0;
        const int tauMin = (int) (fsd / 450.0), tauMax = juce::jmin (180, (int) (fsd / 75.0));
        float x[W + 184];
        const int n = W + tauMax + 1;
        double energy = 0.0;
        for (int k = 0; k < n; ++k)
        {
            x[k] = dec[(size_t) ((decPos - n + k) & 1023)];
            if (k < W) energy += (double) x[k] * x[k];
        }

        if (energy / W < 1.0e-6)   // about -60 dB: silence
        {
            voiced = false;
            holdHops = 0;
            return;
        }

        // Vowels carry most of their energy below about 2 kHz; "s", "f" and breath do not.
        // When the sound is mostly low, accept a less perfect pitch match.
        const bool mostlyLow = fullPower > 1.0e-12 && (energy / W) / fullPower > 0.45;

        float diff[184];
        double running = 0.0;
        int best = -1;
        float bestValue = 1.0f;
        diff[0] = 1.0f;

        for (int tau = 1; tau <= tauMax; ++tau)
        {
            double sum = 0.0;
            for (int k = 0; k < W; ++k)
            {
                const double e = x[k] - x[k + tau];
                sum += e * e;
            }
            running += sum;
            diff[tau] = running > 0.0 ? (float) (sum * tau / running) : 1.0f;
        }

        for (int tau = tauMin; tau <= tauMax; ++tau)
            if (diff[tau] < 0.15f)
            {
                while (tau + 1 <= tauMax && diff[tau + 1] < diff[tau]) ++tau;
                best = tau;
                bestValue = diff[tau];
                break;
            }

        if (best < 0)
            for (int tau = tauMin; tau <= tauMax; ++tau)
                if (diff[tau] < bestValue) { bestValue = diff[tau]; best = tau; }

        if (best < 0 || bestValue > (mostlyLow ? 0.5f : 0.3f))
        {
            // Never drop the pitch for a moment in the middle of a vowel: hold it for up to about 20 ms
            if (voiced && mostlyLow && holdHops < 4)
            {
                ++holdHops;
                return;
            }
            voiced = false;
            holdHops = 0;
            return;
        }
        holdHops = 0;

        double tauF = best;
        if (best > tauMin && best < tauMax)
        {
            const double l = diff[best - 1], c = diff[best], r = diff[best + 1];
            const double den = l - 2.0 * c + r;
            if (den > 0.0) tauF += 0.5 * (l - r) / den;
        }

        // A short median removes the odd octave mistake
        const double raw = juce::jlimit (minPeriod, maxPeriod, tauF * 4.0);
        recent[recentPos++ % 3] = raw;
        const double a = recent[0], b = recent[1], c = recent[2];
        const double found = voiced ? std::max (std::min (a, b), std::min (std::max (a, b), c)) : raw;
        period = voiced && std::abs (found - period) < 0.2 * period ? 0.5 * (period + found) : found;
        voiced = true;

        // Learn the speaker's average pitch: quickly at first, then over a couple of seconds
        const double alpha = voicedFrames < 150 ? 0.05 : 0.004;
        ++voicedFrames;
        speakerLog += alpha * (std::log2 (fs / period) - speakerLog);
        updateTarget();
    }

    double fs = 48000.0, ratio = 1.0, formant = 1.0, period = 288.0, unvoicedPeriod = 288.0, noiseSpacing = 288.0;
    double minPeriod = 100.0, maxPeriod = 640.0, nextMark = 0.0, lastA = -1.0, vibPhase = 0.0;
    float vibDepth = 0.0f, vibRate = 5.5f, jitter = 0.0f, shimmer = 0.0f;
    double targetHz = 0.0, targetSize = 1.0, targetStrength = 1.0, speakerLog = 6.9, periodJitter = 1.0;
    double intonation = 1.0, floorShare = 0.8;   // narrower pitch range; lowest pitch as a share of the target
    double recent[3] { 288.0, 288.0, 288.0 };
    int recentPos = 0, voicedFrames = 0, holdHops = 0;
    double fullPower = 0.0;
    uint32_t randomState = 12345u;
    bool voiced = false, lastWasVoiced = false;
    int size = 0, latency = 1680;
    int64_t t = 0, mask = 0, decPos = 0;
    std::vector<float> in, out, dec;
    Biquad decLp1, decLp2;
};

/** A small, natural-sounding room: four damped feedback delays in parallel,
    then two allpass diffusers (the classic Schroeder layout), with a short
    pre-delay and the low end kept out so the voice does not get muddy. */
class SmallRoom
{
public:
    /** size 0.62 = a small room; bigger numbers give longer echoes (a cave is about 1.7). */
    void prepare (double sr, double size = 0.62, double preDelaySeconds = 0.010, float decay = 0.74f)
    {
        feedback = decay;
        const double scale = sr / 44100.0 * size;
        const int combLen[]    = { 1116, 1188, 1277, 1356 };
        const int allpassLen[] = { 556, 441 };

        for (int i = 0; i < 4; ++i) { combs[i].assign ((size_t) juce::roundToInt (combLen[i] * scale), 0.0f); combPos[i] = 0; combStore[i] = 0.0f; }
        for (int i = 0; i < 2; ++i) { allpasses[i].assign ((size_t) juce::roundToInt (allpassLen[i] * scale), 0.0f); allpassPos[i] = 0; }
        preDelay.assign ((size_t) juce::jmax (1, juce::roundToInt (preDelaySeconds * sr)), 0.0f);
        prePos = 0;
        lowCut.setHighPass (sr, 220.0, 0.707);
        lowCut.reset();
    }

    /** Returns only the room sound (the wet part). */
    inline float process (float x) noexcept
    {
        const float in = preDelay[prePos];
        preDelay[prePos] = lowCut.process (x) * inputGain;
        if (++prePos == preDelay.size()) prePos = 0;

        float out = 0.0f;
        for (int i = 0; i < 4; ++i)
        {
            auto& line = combs[i];
            const float y = line[combPos[i]];
            combStore[i] = y * (1.0f - damping) + combStore[i] * damping;   // high frequencies die away faster
            line[combPos[i]] = in + combStore[i] * feedback;
            if (++combPos[i] == line.size()) combPos[i] = 0;
            out += y;
        }

        for (int i = 0; i < 2; ++i)
        {
            auto& line = allpasses[i];
            const float buffered = line[allpassPos[i]];
            line[allpassPos[i]] = out + buffered * 0.5f;
            out = buffered - out;
            if (++allpassPos[i] == line.size()) allpassPos[i] = 0;
        }

        return out;
    }

private:
    static constexpr float damping = 0.35f, inputGain = 0.25f;
    float feedback = 0.74f;
    std::vector<float> combs[4], allpasses[2], preDelay;
    size_t combPos[4] {}, allpassPos[2] {}, prePos = 0;
    float combStore[4] {};
    Biquad lowCut;
};

//==============================================================================
class VoiceColor
{
public:
    void prepare (double sr)
    {
        sampleRate = sr;
        low.reset(); high.reset(); presence.reset();
        body.reset(); mud.reset(); bite.reset(); air.reset();
        env = 0.0f;
        attack  = (float) std::exp (-1.0 / (0.003 * sr));
        release = (float) std::exp (-1.0 / (0.120 * sr));
        speechUp   = (float) (1.0 - std::exp (-1.0 / (0.3 * sr)));
        speechDown = (float) (1.0 - std::exp (-1.0 / (4.0 * sr)));
        speechDb = -30.0f;
        setRadio (0.0f);
        pitch.prepare (sr);
        room.prepare (sr);
        setRoom (0.0f);
        setPitch (0.0f);
        echoBuffer.assign ((size_t) juce::jmax (1, (int) (0.110 * sr)), 0.0f);   // 110 ms between repeats
        echoPos = 0;
        set (0.0f, 0.0f);
    }

    void set (float x, float y) noexcept
    {
        toneX = juce::jlimit (-1.0f, 1.0f, x);
        toneY = juce::jlimit (-1.0f, 1.0f, y);
        echoMix = toneY < 0.0f ? 0.45f * -toneY : 0.0f;
        applyTone();
    }

    /** 0..1: how much of the colour's tone filters (warm/bright, presence and the
        radio voice's EQ) is used. The chain turns this down when the Equalizer
        already boosts the same sounds, so the two never stack into a harsh or
        boomy voice. 1 = as set. */
    void setToneScale (float k) noexcept
    {
        k = juce::jlimit (0.0f, 1.0f, k);
        if (k != toneScale) { toneScale = k; applyTone(); }
    }

    /** Power gain of the colour's tone filters at freq (what they do to a steady sound). */
    double tonePowerAt (double freq) const noexcept
    {
        double h = low.powerAt (sampleRate, freq) * high.powerAt (sampleRate, freq) * presence.powerAt (sampleRate, freq);
        if (radio > 0.0f)
            h *= body.powerAt (sampleRate, freq) * mud.powerAt (sampleRate, freq)
               * bite.powerAt (sampleRate, freq) * air.powerAt (sampleRate, freq);
        return h;
    }

    /** Radio voice, 0..1. Adds body and presence, and a parallel compressor that
        lifts the quieter parts of words so the voice sounds close, dense and
        steady. Pauses are left alone: below about -45 dB the lift fades out quickly, so
        the leftover background noise is not pulled up. 0 = exactly bypassed. */
    void setRadio (float amount) noexcept
    {
        radio = juce::jlimit (0.0f, 1.0f, amount);
        parallel = 0.5f * radio;
        applyTone();
    }

    /** Room sound, 0..1. */
    void setRoom (float amount) noexcept { roomMix = roomScale * juce::jlimit (0.0f, 1.0f, amount); }

    /** Deeper or higher voice, in semitones. 0 = exactly bypassed. */
    void setPitch (float semitones) noexcept
    {
        semis = juce::jlimit (-4.0f, 4.0f, semitones);
        pitch.setSemitones (semis);
    }

    inline float process (float x) noexcept
    {
        if (semis != 0.0f)
            x = pitch.process (x);

        x = presence.process (high.process (low.process (x)));

        if (radio > 0.0f)
        {
            x = air.process (bite.process (mud.process (body.process (x))));

            // Parallel compression: a heavily squeezed copy is mixed under the voice.
            const float level = std::abs (x);
            env = level > env ? attack * env + (1.0f - attack) * level
                              : release * env + (1.0f - release) * level;

            const float envDb = juce::Decibels::gainToDecibels (env, -120.0f);
            // How loud you talk, followed slowly (up in about 0.3 s, down in about 4 s), so
            // "a pause" means quiet for this voice and mic. A fixed -45 dB lifted the hiss
            // and the noise reduction's leftovers of louder mics along with the voice.
            speechDb += (envDb - speechDb) * (envDb > speechDb ? speechUp : speechDown);
            const float gate = juce::jmax (gateDb, speechDb - 16.0f);
            float gainDb = makeupDb;
            if (envDb > thresholdDb)  gainDb -= (envDb - thresholdDb) * (1.0f - 1.0f / ratio);   // squeeze loud parts
            if (envDb < gate)         gainDb -= (gate - envDb) * 6.0f;                           // leave pauses alone

            // The squeezed copy makes the voice denser; this keeps it from also making
            // it louder: at the level you usually talk, the sum comes out where it went in.
            const float usualDb = juce::jmax (speechDb, thresholdDb);
            const float usual = parallel * juce::Decibels::decibelsToGain (makeupDb - (usualDb - thresholdDb) * (1.0f - 1.0f / ratio));
            x = (x + parallel * x * juce::Decibels::decibelsToGain (gainDb)) / (1.0f + usual);
        }

        // The room keeps running at 0 so its tail fades out naturally when turned down
        if (roomMix > 0.0f || roomTail > 0)
        {
            const float wet = room.process (x);
            x += wet * roomMix;
            roomTail = roomMix > 0.0f ? tailSamples : roomTail - 1;
        }

        // Feedback delay. It keeps running when the echo is turned down, so it fades out naturally.
        const float delayed = echoBuffer[echoPos];
        echoBuffer[echoPos] = x * (echoMix > 0.0f ? 1.0f : 0.0f) + delayed * 0.35f;
        if (++echoPos == echoBuffer.size())
            echoPos = 0;

        return x + delayed * echoMix;
    }

private:
    void applyTone() noexcept
    {
        const double k = toneScale;
        low.setLowShelf    (sampleRate, 220.0,   -6.0 * toneX * k);
        high.setHighShelf  (sampleRate, 4500.0,   6.0 * toneX * k);
        presence.setPeak   (sampleRate, 3000.0, 0.9, toneY > 0.0f ? 7.0 * toneY * k : 0.0);
        body.setPeak       (sampleRate, 150.0,   0.8,  4.5 * radio * k);
        mud.setPeak        (sampleRate, 420.0,   1.0, -2.5 * radio * k);
        bite.setPeak       (sampleRate, 4000.0,  0.8,  3.0 * radio * k);
        air.setHighShelf   (sampleRate, 10000.0,       2.0 * radio * k);
    }

    double sampleRate = 48000.0;
    float toneX = 0.0f, toneY = 0.0f, toneScale = 1.0f;
    float speechDb = -30.0f, speechUp = 0.0f, speechDown = 0.0f;
    Biquad low, high, presence;
    Biquad body, mud, bite, air;
    PitchShifter pitch;
    SmallRoom room;
    float semis = 0.0f, roomMix = 0.0f;
    int roomTail = 0;
    static constexpr int tailSamples = 96000;   // keep the room running 2 s after it is turned off
    static constexpr float roomScale = 0.2f;    // at 100 % the room sits about 10 dB under the voice
    float radio = 0.0f, parallel = 0.0f, env = 0.0f, attack = 0.0f, release = 0.0f;
    static constexpr float thresholdDb = -30.0f, ratio = 5.0f, makeupDb = 10.0f, gateDb = -45.0f;
    std::vector<float> echoBuffer;
    size_t echoPos = 0;
    float echoMix = 0.0f;
};

//==============================================================================
/** Voice changer: turns the voice into a character. One effect at a time.

    Robot      one steady note (110 Hz) and a metal tube tuned to it
    Monster    pitch down 4 to 9 semitones, extra low end and a little grit
    Chipmunk   pitch up 4 to 10 semitones
    Alien      higher, smaller-headed voice with a pitch wobble and a metallic shimmer
    Telephone  narrow phone band (300 Hz to 3.4 kHz) with light distortion
    Walkie     narrower band with heavy distortion, like a two-way radio
    Megaphone  mid band, hard clipping and a short horn resonance
    Cave       your voice in a big stone cave
    Woman      a typical adult woman's pitch and voice size, a little breathy
    Goth Mommy a lower, husky, breathy woman's voice with a dark tone and a little room
    Girl, Boy  a child's pitch and smaller voice, breathy
    Man        lower pitch with a bigger, darker voice character
    Grandpa    an old man: shaky, rough and breathy
    Grandma    an old woman: shaky, rough and breathy
    Ghost      airy, wavering and far away, in a cold empty room

    "Amount" makes each effect stronger. The voices that change pitch (the
    people voices, Robot, Monster, Chipmunk, Alien and Ghost) add about 35 ms
    of delay; Telephone, Walkie, Megaphone and Cave add none. Each voice's
    loudness is matched to your own voice at every Amount, so switching voices
    never jumps in level.

    1.7.25: the slices the pitch shifter lays down now start on a real beat of
    the voice and follow it beat by beat (they used to drift a few samples and
    land between beats, which made every pitch voice buzzy, rough and about
    2 dB quieter); "s" and breath sounds are read as they come instead of in
    repeated 6 ms pieces; Robot and Alien use the formant shifter instead of
    ring modulation, which garbled the words. */
class VoiceChanger
{
public:
    enum Effect { robot = 0, monster, chipmunk, alien, telephone, walkie, megaphone, cave,
                  girl, boy, man, grandpa, grandma, ghost, woman, goth, numEffects };

    static bool usesFormantShifter (int e) noexcept
    {
        return (e >= girl && e <= goth) || e == monster || e == chipmunk || e == robot || e == alien;
    }

    void prepare (double sr)
    {
        sampleRate = sr;
        shifter.prepare (sr);
        voice.prepare (sr);
        room.prepare (sr, 1.7, 0.045, 0.84f);
        smallRoom.prepare (sr);
        tremolo = 0.0;
        comb.assign ((size_t) juce::jmax (8, (int) (0.012 * sr)), 0.0f);
        combPos = 0;
        ring = wobble = 0.0;
        level = 0.0f;
        levelCoeffUp   = (float) std::exp (-1.0 / (0.005 * sr));
        levelCoeffDown = (float) std::exp (-1.0 / (0.250 * sr));
        for (auto* f : { &hp1, &hp2, &lp1, &lp2, &shape, &tone, &tone2, &breathHp, &breathLp, &breathLp2,
                         &bodyHp, &bodyLp, &airHp }) f->reset();
        // The breath itself: 1.8 to 6 kHz, where real breathiness sits. Above that is only "ssss".
        breathHp.setHighPass (sr, 1800.0, 0.707);
        breathLp.setLowPass (sr, 6000.0, 0.707);
        breathLp2.setLowPass (sr, 6000.0, 0.707);
        // What decides when and how much: the body of the voice (vowels) against its top ("s", hiss)
        bodyHp.setHighPass (sr, 150.0, 0.707);
        bodyLp.setLowPass (sr, 1500.0, 0.707);
        airHp.setHighPass (sr, 3000.0, 0.707);
        bodyEnv = airEnv = bodyPeak = 0.0f;
        breathGate = 0.0f;
        envUp     = (float) std::exp (-1.0 / (0.002 * sr));
        envDown   = (float) std::exp (-1.0 / (0.030 * sr));
        peakDown  = (float) std::exp (-1.0 / (3.0 * sr));
        gateSpeed = (float) (1.0 - std::exp (-1.0 / (0.010 * sr)));
        effect = -1;
        set (robot, 0.6f);
    }

    void set (int newEffect, float newAmount) noexcept
    {
        newEffect = juce::jlimit (0, (int) numEffects - 1, newEffect);
        amount = juce::jlimit (0.0f, 1.0f, newAmount);

        if (newEffect != effect)
        {
            effect = newEffect;
            for (auto* f : { &hp1, &hp2, &lp1, &lp2, &shape, &tone, &tone2 }) f->reset();
            std::fill (comb.begin(), comb.end(), 0.0f);
        }

        switch (effect)
        {
            case telephone: band (300.0, 3400.0);  shape.setPeak (sampleRate, 1500.0, 1.0, 3.0); break;
            case walkie:    band (450.0, 2600.0);  shape.setPeak (sampleRate, 1800.0, 1.2, 5.0); break;
            case megaphone: band (500.0, 4000.0);  shape.setPeak (sampleRate, 2000.0, 1.0, 6.0); break;
            case monster:   band (20.0, 9000.0);   shape.setLowShelf (sampleRate, 180.0, 5.0); break;
            default:        band (20.0, 20000.0);  shape.setBypass(); break;
        }

        // The people voices aim at a typical pitch (Hz) and voice size (1 = adult man,
        // 1.17 = adult woman, 1.3 = child). Amount sets how far: 0 % = halfway, 60 % = the
        // target voice itself, 100 % = a third beyond it.
        const float a = amount;
        const double far = 0.5 + 0.8333 * a;
        breath = 0.0f; shake = 0.0f;
        voice.setRoughness (0.0f, 0.0f);
        tone.setBypass(); tone2.setBypass();

        switch (effect)
        {
            case woman:
                voice.setTarget (210.0, 1.20, far, 0.0f, 5.5f, 0.75);
                breath = 0.07f + 0.08f * a;
                tone.setLowShelf (sampleRate, 220.0, -3.0);          // less chest
                tone2.setLowPass (sampleRate, 12000.0, 0.707);       // a raised voice also raises any hiss: keep the very top calm
                break;
            case goth:
                voice.setTarget (190.0, 1.19, far, 0.0f, 5.5f, 0.7);   // a little lower than a typical woman
                voice.setRoughness (0.006f, 0.04f);                    // a slight husk
                breath = 0.16f + 0.10f * a;                            // sultry: breathy rather than chesty
                tone.setLowShelf (sampleRate, 220.0, -3.5);            // no man's chest
                tone2.setHighShelf (sampleRate, 6000.0, -1.5);         // a little dark
                break;
            case girl:
                voice.setTarget (265.0, 1.30, far, 0.0f, 5.5f, 0.75);
                breath = 0.14f + 0.12f * a;
                tone.setLowShelf (sampleRate, 250.0, -5.0);
                tone2.setLowPass (sampleRate, 12000.0, 0.707);
                break;
            case boy:
                voice.setTarget (255.0, 1.28, far, 0.0f, 5.5f, 0.8);
                breath = 0.08f + 0.08f * a;
                tone.setLowShelf (sampleRate, 250.0, -4.0);
                break;
            case man:
                voice.setTarget (100.0, 0.95, far);
                tone.setLowShelf (sampleRate, 160.0, 2.5);           // more chest
                tone2.setHighShelf (sampleRate, 6000.0, -2.0);
                break;
            case grandpa:
                voice.setTarget (112.0, 0.97, far, 0.25f + 0.35f * a, 5.0f);   // tremor
                voice.setRoughness (0.015f + 0.025f * a, 0.08f + 0.12f * a);   // jitter, shimmer
                breath = 0.12f + 0.12f * a;
                shake = 0.05f + 0.08f * a;
                tone.setHighShelf (sampleRate, 3500.0, -3.0);        // older voices lose brightness
                tone2.setLowPass (sampleRate, 6500.0, 0.707);
                break;
            case grandma:
                voice.setTarget (185.0, 1.16, far, 0.3f + 0.4f * a, 5.5f, 0.8);
                voice.setRoughness (0.012f + 0.02f * a, 0.07f + 0.1f * a);
                breath = 0.14f + 0.12f * a;
                shake = 0.05f + 0.08f * a;
                tone.setLowShelf (sampleRate, 250.0, -3.0);
                tone2.setLowPass (sampleRate, 7500.0, 0.707);
                break;
            case ghost:
                voice.set (1.0f, 1.0f, 0.6f + 0.6f * a, 2.5f);
                breath = 0.25f;
                tone.setHighPass (sampleRate, 300.0, 0.707);
                break;
            case robot:
                // A machine speaks on one note: the pitch is held at 110 Hz (a little of your
                // own melody is left at low Amount), the voice itself is kept
                voice.setTarget (110.0, 0.0, 1.0, 0.0f, 5.5f, 0.35 * (1.0 - a));
                tone.setHighPass (sampleRate, 140.0, 0.707);
                tone2.setPeak (sampleRate, 1800.0, 1.2, 3.0);
                break;
            case alien:
                // Higher, with a smaller head and a slow wobble in the pitch
                voice.set (3.0f + 2.0f * a, 2.0f + 2.0f * a, 0.8f + 1.2f * a, 6.0f);
                break;
            case monster:
                voice.set (-(5.0f + 4.0f * a), -(3.0f + 3.0f * a));
                break;
            case chipmunk:
                voice.set (5.0f + 5.0f * a, 4.0f + 3.0f * a);
                break;
            default: break;
        }

        semis = 0.0f;   // every voice that moves the pitch now uses the formant shifter
        shifter.setSemitones (semis);

        // Same loudness as your own voice, measured on speech at Amount 0, 60 and 100 %,
        // so switching voices or moving Amount never jumps in level
        float trimDb = 0.0f;
        switch (effect)
        {
            case robot:     trimDb = -(0.5f + 1.0f * a + 3.0f * a * a); break;
            case monster:   trimDb = -2.0f; break;
            case chipmunk:  trimDb = 0.3f; break;
            case alien:     trimDb = 0.3f + 1.9f * a; break;
            case telephone: trimDb = -2.4f; break;
            case walkie:    trimDb = -(2.1f - 1.2f * a); break;
            case megaphone: trimDb = -(1.8f - 0.7f * a); break;
            case cave:      trimDb = -(0.2f + 1.7f * a); break;
            case girl: case boy: trimDb = -(0.1f + 1.6f * a); break;
            case man:       trimDb = 0.4f; break;
            case grandpa:   trimDb = 0.4f - 0.4f * a; break;
            case grandma:   trimDb = -1.0f * a; break;
            case ghost:     trimDb = 1.0f - 2.8f * a; break;
            case woman:     trimDb = -1.3f * a; break;
            case goth:      trimDb = -1.2f * a; break;
            default: break;
        }
        outTrim = std::pow (10.0f, trimDb / 20.0f);
    }

    inline float process (float x) noexcept { return outTrim * render (x); }

private:
    inline float render (float x) noexcept
    {
        switch (effect)
        {
            case robot:
            {
                // One note, then a metal tube tuned to that note: every harmonic rings a little,
                // which is the classic robot. (Before 1.7.25 this was ring modulation, which
                // scrambled the words into a garble rather than a machine voice.)
                const float y = tone2.process (tone.process (voice.process (x)));
                return combFilter (y, 1.0 / 110.0, 0.3f + 0.35f * amount);
            }

            case monster:
                return saturate (shape.process (voice.process (x)), 1.5f + 2.5f * amount, 1.13f);

            case chipmunk:
                return voice.process (x);

            case alien:
            {
                // A thin metallic shimmer on top of the wobbling voice
                const float y = voice.process (x);
                const float mod = (float) std::sin (ring);
                ring += juce::MathConstants<double>::twoPi * 420.0 / sampleRate;
                if (ring > juce::MathConstants<double>::twoPi) ring -= juce::MathConstants<double>::twoPi;
                return y * (1.0f - 0.2f * amount) + y * mod * 0.2f * amount;
            }

            case telephone: return saturate (bandpass (x), 1.0f + 3.0f * amount, 1.13f);
            case walkie:    return saturate (bandpass (x), 4.0f + 8.0f * amount, 1.13f);
            case megaphone: return combFilter (saturate (bandpass (x), 3.0f + 7.0f * amount, 1.24f), 0.0025, 0.3f);

            case cave:
                return x + room.process (x) * (0.12f + 0.28f * amount);

            case woman: case girl: case boy: case man:
                return breathe (tone2.process (tone.process (voice.process (x))));

            case goth:
            {
                const float y = breathe (tone2.process (tone.process (voice.process (x))));
                return y + smallRoom.process (y) * (0.08f + 0.08f * amount);
            }

            case grandpa: case grandma:
            {
                // An old voice shakes in loudness a little, about 5 times a second
                const float y = breathe (tone2.process (tone.process (voice.process (x))));
                tremolo += juce::MathConstants<double>::twoPi * 5.2 / sampleRate;
                if (tremolo > juce::MathConstants<double>::twoPi) tremolo -= juce::MathConstants<double>::twoPi;
                return y * (1.0f - shake * (0.5f + 0.5f * (float) std::sin (tremolo))) * (1.0f + 0.5f * shake);
            }

            case ghost:
            {
                const float y = breathe (tone.process (voice.process (x)));
                return y * (0.75f - 0.25f * amount) + room.process (y) * (0.35f + 0.35f * amount);
            }

            default:
                return x;
        }
    }

public:
    /** Adds breath, as in women's, children's and older voices where the vocal
        folds close less firmly: soft noise between 1.8 and 6 kHz that rides on
        the vowels only.

        It follows the body of the voice (150 Hz to 1.5 kHz), not its whole
        loudness, and is let in only while that body is clearly there: on a
        vowel, well above the quiet between words, and louder than the top of
        the sound. So "s" and "f" sounds, pauses and any noise the noise
        removal left behind get no added breath. (Before 1.6.1 the breath
        followed everything, which added a steady "ssss" over the voice and in
        the pauses.) */
    inline float breathe (float y) noexcept
    {
        if (breath <= 0.0f)
            return y;

        const float body = std::abs (bodyLp.process (bodyHp.process (y)));
        const float air  = std::abs (airHp.process (y));
        bodyEnv = body > bodyEnv ? envUp * bodyEnv + (1.0f - envUp) * body : envDown * bodyEnv + (1.0f - envDown) * body;
        airEnv  = air  > airEnv  ? envUp * airEnv  + (1.0f - envUp) * air  : envDown * airEnv  + (1.0f - envDown) * air;
        bodyPeak = juce::jmax (bodyEnv, peakDown * bodyPeak);

        const bool vowel = bodyEnv > 0.06f * bodyPeak       // within about 24 dB of the loudest recent vowel
                        && bodyEnv > 1.0e-4f                 // not the quiet between words
                        && bodyEnv > 1.5f * airEnv;          // a vowel, not an "s"
        breathGate += ((vowel ? 1.0f : 0.0f) - breathGate) * gateSpeed;

        noiseState = noiseState * 1664525u + 1013904223u;
        const float noise = (float) (noiseState >> 8) / 8388608.0f - 1.0f;
        const float shaped = breathLp2.process (breathLp.process (breathHp.process (noise)));
        return y + shaped * bodyEnv * breathGate * breath * 0.9f;
    }

    int getLatencySamples() const noexcept
    {
        return usesFormantShifter (effect) ? voice.getLatencySamples()
             : semis != 0.0f ? (int) (0.020 * sampleRate) : 0;
    }

private:
    void band (double lowHz, double highHz) noexcept
    {
        hp1.setHighPass (sampleRate, lowHz, 0.707);  hp2.setHighPass (sampleRate, lowHz, 0.707);
        lp1.setLowPass  (sampleRate, highHz, 0.707); lp2.setLowPass  (sampleRate, highHz, 0.707);
    }

    inline float bandpass (float x) noexcept
    {
        return shape.process (lp2.process (lp1.process (hp2.process (hp1.process (x)))));
    }

    /** Distortion that sounds the same at any mic level: the voice is first
        brought to a steady level (quiet pauses are not pulled up), then shaped. */
    inline float saturate (float x, float drive, float makeup) noexcept
    {
        const float a = std::abs (x);
        level = a > level ? levelCoeffUp * level + (1.0f - levelCoeffUp) * a
                          : levelCoeffDown * level + (1.0f - levelCoeffDown) * a;
        const float pre = 0.25f / juce::jmax (level, 0.04f);   // at most +16 dB
        const float y = std::tanh (x * pre * drive) / std::tanh (drive);
        // More drive packs more energy into the same peaks: turn it down to keep the loudness steady
        return y * makeup * std::pow (drive, -0.6f) * juce::jmin (1.0f, level / 0.04f) * 0.35f;
    }

    inline float combFilter (float x, double seconds, float feedbackAmount) noexcept
    {
        const size_t length = juce::jlimit<size_t> (1, comb.size(), (size_t) (seconds * sampleRate));
        size_t readPos = combPos + comb.size() - length;
        if (readPos >= comb.size()) readPos -= comb.size();
        const float y = x + comb[readPos] * feedbackAmount;
        comb[combPos] = y;
        if (++combPos == comb.size()) combPos = 0;
        return y * (1.0f - 0.5f * feedbackAmount);
    }

    double sampleRate = 48000.0, ring = 0.0, wobble = 0.0, tremolo = 0.0;
    float shake = 0.0f, breath = 0.0f;
    float bodyEnv = 0.0f, airEnv = 0.0f, bodyPeak = 0.0f, breathGate = 0.0f;
    float envUp = 0.0f, envDown = 0.0f, peakDown = 0.0f, gateSpeed = 0.0f;
    uint32_t noiseState = 987654321u;
    FormantShifter voice;
    Biquad tone, tone2, breathHp, breathLp, breathLp2, bodyHp, bodyLp, airHp;
    int effect = -1;
    unsigned wobbleCounter = 0;
    float amount = 0.6f, semis = 0.0f, outTrim = 1.0f;
    float level = 0.0f, levelCoeffUp = 0.0f, levelCoeffDown = 0.0f;
    PitchShifter shifter;
    SmallRoom room, smallRoom;
    Biquad hp1, hp2, lp1, lp2, shape;
    std::vector<float> comb;
    size_t combPos = 0;
};

//==============================================================================
/** De-esser: tames piercing "s" and "sh" sounds.

    A side path measures how loud the top of the spectrum (above about
    4.5 kHz) is compared with the body of the voice (below about 3 kHz). An
    "s" is the moment the top wins. While that lasts, a high-shelf filter
    turns the top down, and lets go again as soon as the "s" is over. Vowels
    and the general brightness of the voice are left alone.

    It compares the two bands with each other and not with a fixed threshold,
    so it behaves the same at any mic level. Adds no delay. */
class DeEsser
{
public:
    void prepare (double sr) noexcept
    {
        sampleRate = sr;
        detectHigh1.setHighPass (sr, 4500.0, 0.707);
        detectHigh2.setHighPass (sr, 4500.0, 0.707);
        detectLow1.setLowPass (sr, 3000.0, 0.707);
        detectLow2.setLowPass (sr, 3000.0, 0.707);
        detectHigh1.reset(); detectHigh2.reset(); detectLow1.reset(); detectLow2.reset();
        shelf.reset();
        shelf.setHighShelf (sr, shelfHz, 0.0);
        envHigh = envLow = 0.0f;
        reductionDb = appliedDb = 0.0f;
        countdown = 0;
        attack     = std::exp (-1.0f / (0.0015f * (float) sr));
        release    = std::exp (-1.0f / (0.060f  * (float) sr));
        envAttack  = std::exp (-1.0f / (0.002f  * (float) sr));
        envRelease = std::exp (-1.0f / (0.030f  * (float) sr));
    }

    void setAmount (float amount01) noexcept
    {
        const float a = juce::jlimit (0.0f, 1.0f, amount01);
        maxReductionDb = 4.0f + 14.0f * a;    // the most an "s" is ever turned down
        marginDb       = -4.0f - 8.0f * a;    // how bright a sound must be before it counts as an "s"
    }

    inline float process (float x) noexcept
    {
        envHigh = follow (envHigh, std::abs (detectHigh2.process (detectHigh1.process (x))));
        envLow  = follow (envLow,  std::abs (detectLow2.process (detectLow1.process (x))));

        float target = 0.0f;

        if (envHigh > 0.0015f)   // about -56 dB: ignore hiss and silence
        {
            const float brightnessDb = 20.0f * std::log10 ((envHigh + 1.0e-9f) / (envLow + 1.0e-9f));
            target = juce::jlimit (0.0f, maxReductionDb, 0.9f * (brightnessDb - marginDb));
        }

        const float c = target > reductionDb ? attack : release;
        reductionDb = c * reductionDb + (1.0f - c) * target;

        // Retune the shelf a few times per millisecond, and only when it moved
        if (--countdown <= 0)
        {
            countdown = 16;

            if (std::abs (reductionDb - appliedDb) > 0.05f)
            {
                appliedDb = reductionDb;
                shelf.setHighShelf (sampleRate, shelfHz, -(double) appliedDb);
            }
        }

        return shelf.process (x);
    }

private:
    inline float follow (float env, float in) const noexcept
    {
        const float c = in > env ? envAttack : envRelease;
        return c * env + (1.0f - c) * in;
    }

    static constexpr double shelfHz = 4800.0;

    double sampleRate = 48000.0;
    Biquad detectHigh1, detectHigh2, detectLow1, detectLow2, shelf;
    float envHigh = 0.0f, envLow = 0.0f, reductionDb = 0.0f, appliedDb = 0.0f;
    float attack = 0.0f, release = 0.0f, envAttack = 0.0f, envRelease = 0.0f;
    float maxReductionDb = 11.0f, marginDb = -8.0f;
    int countdown = 0;
};

//==============================================================================
/** Noise gate: turns the sound down by a set amount while it stays under the threshold.
    It opens within about 2 ms, waits 150 ms after the last sound above the threshold (less
    4 dB, so a level right at the edge can't flutter), then closes gently: word endings
    are not cut. */
class NoiseGate
{
public:
    void prepare (double sr) noexcept
    {
        envRelease = std::exp (-1.0f / (0.030f * (float) sr));
        opening    = 1.0f - std::exp (-1.0f / (0.0007f * (float) sr));
        closing    = 1.0f - std::exp (-1.0f / (0.080f  * (float) sr));
        holdLength = (int) (0.150 * sr);
        hold = holdLength;
        env = 0.0f;
        gain = 1.0f;
    }

    void set (float thresholdDb, float rangeDb) noexcept
    {
        openAt  = std::pow (10.0f, thresholdDb / 20.0f);
        closeAt = openAt * 0.631f;
        floor   = std::pow (10.0f, -juce::jmax (0.0f, rangeDb) / 20.0f);
    }

    inline float process (float x) noexcept
    {
        env = juce::jmax (std::abs (x), env * envRelease);
        if (env >= openAt || (hold > 0 && env >= closeAt)) hold = holdLength;
        else if (hold > 0) --hold;
        const float target = hold > 0 ? 1.0f : floor;
        gain += (target > gain ? opening : closing) * (target - gain);
        return x * gain;
    }

    float getReductionDb() const noexcept { return -20.0f * std::log10 (juce::jmax (1.0e-4f, gain)); }

private:
    float envRelease = 0.0f, opening = 1.0f, closing = 1.0f, env = 0.0f, gain = 1.0f;
    float openAt = 0.0f, closeAt = 0.0f, floor = 1.0f;
    int holdLength = 0, hold = 0;
};

//==============================================================================
/** The Equalizer: ten points, each with its own frequency, gain, width (Q) and shape.
    A changed point glides to its new place in about 100 ms instead of jumping, so dragging
    one while you talk makes no clicks. `powerAt` answers for where the points are going. */
class Equalizer
{
public:
    void prepare (double sr) noexcept { sampleRate = sr; snap(); }

    /** Go straight to the settings that come next (the sound is starting, or it was off). */
    void snap() noexcept
    {
        jump = true;
        for (auto& b : bands) b.run.reset();
    }

    void set (int i, float db, float hz, float q, int shape) noexcept
    {
        auto& b = bands[(size_t) i];
        b.goal = { db, std::log (hz), std::log (q), shape };
        design (b.target, b.goal);
        if (jump) { b.now = b.goal; b.run.copyShape (b.target); }
        else if (! (b.now == b.goal)) moving = true;
    }

    /** After every point was set. */
    void ready() noexcept { if (jump) moving = false; jump = false; }

    double powerAt (double f) const noexcept
    {
        double h = 1.0;
        for (const auto& b : bands) h *= b.target.powerAt (sampleRate, f);
        return h;
    }

    inline float process (float x) noexcept
    {
        if (moving && ++count >= stepSize) { count = 0; step(); }
        for (auto& b : bands) x = b.run.process (x);
        return x;
    }

private:
    struct Point
    {
        float db = 0.0f, logHz = 6.9f, logQ = 0.0f;
        int shape = 0;
        bool operator== (const Point& o) const noexcept
        {
            return juce::exactlyEqual (db, o.db) && juce::exactlyEqual (logHz, o.logHz)
                && juce::exactlyEqual (logQ, o.logQ) && shape == o.shape;
        }
    };
    struct Band { Point now, goal; Biquad run, target; };

    void design (Biquad& f, const Point& p) const noexcept
    {
        const double hz = std::exp ((double) p.logHz);
        if      (p.shape == 1) f.setLowShelf  (sampleRate, hz, p.db);
        else if (p.shape == 2) f.setHighShelf (sampleRate, hz, p.db);
        else                   f.setPeak      (sampleRate, hz, std::exp ((double) p.logQ), p.db);
    }

    void step() noexcept
    {
        const float k = 1.0f - std::exp (-(float) stepSize / (float) (0.020 * sampleRate));
        moving = false;
        for (auto& b : bands)
        {
            if (b.now == b.goal) continue;
            const bool reshape = b.now.shape != b.goal.shape;   // through 0 dB, where every shape sounds the same
            const float db = reshape ? 0.0f : b.goal.db;
            b.now.db += (db - b.now.db) * k;
            if (reshape && std::abs (b.now.db) < 0.02f)
            {
                b.now = b.goal;
                b.now.db = 0.0f;
            }
            else if (! reshape)
            {
                b.now.logHz += (b.goal.logHz - b.now.logHz) * k;
                b.now.logQ  += (b.goal.logQ  - b.now.logQ) * k;
                if (std::abs (b.now.db - b.goal.db) < 0.005f && std::abs (b.now.logHz - b.goal.logHz) < 0.0005f
                    && std::abs (b.now.logQ - b.goal.logQ) < 0.001f)
                    b.now = b.goal;
            }
            design (b.run, b.now);
            if (! (b.now == b.goal)) moving = true;
        }
    }

    static constexpr int stepSize = 16;
    std::array<Band, (size_t) EqPoint::count> bands;
    double sampleRate = 48000.0;
    int count = 0;
    bool jump = true, moving = false;
};

//==============================================================================
/** Evens out loud and quiet speech.

    The level is the loudest sample of the last 8 to 16 ms, longer than one swing of
    even a deep voice, so the gain follows words and not the waveform itself (that
    adds a buzzy edge). A soft knee eases it in around the threshold.

    The make-up gain is for the voice only: it fades out well below the level you
    usually talk at. Otherwise every pause and word ending came up with it, and with
    them what noise removal leaves behind, which sounds watery and robotic. */
class Compressor
{
public:
    void prepare (double sr) noexcept
    {
        sampleRate = sr;
        bucketSize = juce::jmax (1, (int) (0.008 * sr));
        bucketLeft = bucketSize;
        peakNow = peakBefore = 0.0f;
        grDb = lift = 0.0f;
        voiceDb = -24.0f;                  // a typical mic, until the voice is heard
        voiceUp    = 1.0f - coeff (300.0f);
        voiceDown  = 1.0f - coeff (4000.0f);
        voiceDrift = (float) (0.25 / sr);  // 0.25 dB a second
        liftOpen   = coeff (4.0f);
        liftClose  = coeff (120.0f);
    }

    void set (float thresholdDb, float ratio, float attackMs, float releaseMs, float makeupDb) noexcept
    {
        threshold = thresholdDb;
        slope     = 1.0f - 1.0f / juce::jmax (1.0f, ratio);
        attack    = coeff (attackMs);
        release   = coeff (releaseMs);
        makeup    = makeupDb;
    }

    inline float process (float x) noexcept
    {
        peakNow = juce::jmax (peakNow, std::abs (x));
        const float levelDb = 20.0f * std::log10 (juce::jmax (peakNow, peakBefore) + 1.0e-9f);
        if (--bucketLeft <= 0)
        {
            bucketLeft = bucketSize;
            peakBefore = peakNow;
            peakNow = 0.0f;
        }

        // How loud you talk. Pauses don't count, or a long one would make the noise
        // look like the voice; only a slow drift lets it find a mic that got quieter.
        if (levelDb > voiceDb)                      voiceDb += voiceUp * (levelDb - voiceDb);
        else if (levelDb > voiceDb - fullLiftBelow) voiceDb += voiceDown * (levelDb - voiceDb);
        else                                        voiceDb = juce::jmax (-50.0f, voiceDb - voiceDrift);

        const float wantedLift = juce::jlimit (0.0f, 1.0f, (levelDb - voiceDb + noLiftBelow) / (noLiftBelow - fullLiftBelow));
        const float l = wantedLift > lift ? liftOpen : liftClose;
        lift = l * lift + (1.0f - l) * wantedLift;

        const float over = levelDb - detectorOffset - threshold;
        float target = 0.0f;
        if (over >= 0.5f * knee)       target = over * slope;
        else if (over > -0.5f * knee)  target = slope * (over + 0.5f * knee) * (over + 0.5f * knee) / (2.0f * knee);

        const float c = target > grDb ? attack : release;
        grDb = c * grDb + (1.0f - c) * target;
        return x * std::pow (10.0f, (makeup * lift - grDb) / 20.0f);
    }

    float getGainReductionDb() const noexcept { return grDb; }

private:
    float coeff (float ms) const noexcept
    {
        return std::exp (-1.0f / (0.001f * juce::jmax (0.1f, ms) * (float) sampleRate));
    }

    static constexpr float knee = 8.0f;
    static constexpr float detectorOffset = 5.5f;   // the held peak reads higher than single samples did: keeps the presets as strong as before
    static constexpr float fullLiftBelow = 15.0f;   // dB under the voice: down to here soft speech gets all the make-up gain...
    static constexpr float noLiftBelow   = 25.0f;   // ...and from here on down none

    double sampleRate = 48000.0;
    int bucketSize = 384, bucketLeft = 384;
    float peakNow = 0.0f, peakBefore = 0.0f;
    float voiceDb = -24.0f, voiceUp = 0.0f, voiceDown = 0.0f, voiceDrift = 0.0f;
    float lift = 0.0f, liftOpen = 0.0f, liftClose = 0.0f;
    float threshold = -18.0f, slope = 0.66f, attack = 0.0f, release = 0.0f, makeup = 0.0f, grDb = 0.0f;
};

//==============================================================================
/** Peak limiter: a safety ceiling so loud moments never clip. It looks 1.5 ms
    ahead: the gain is set from the loudest sample that is about to come out, and
    reaches it before that sample does, so peaks are turned down smoothly instead
    of being cut off flat (which sounds like a crackle). It waits 10 ms before it
    lets go, so a short release can't follow the waveform of a deep voice, then lets
    go over about 120 ms unless set otherwise. Adds no make-up gain. */
class Limiter
{
public:
    void prepare (double sr)
    {
        sampleRate = sr;
        delay.assign ((size_t) juce::jmax (8, (int) (0.0015 * sr)), 0.0f);
        pos = 0;
        gain = 1.0f;
        attack  = std::exp (-6.0f / (float) delay.size());   // within 0.3 % of the target by the time the peak comes out
        setReleaseMs (120.0f);
        peakLeft = 0;
        heldPeak = 0.0f;
        holdLength = (int) (0.010 * sr);
        holdLeft = 0;
    }

    int getLatencySamples() const noexcept { return (int) delay.size(); }

    void setThresholdDb (float db) noexcept { ceiling = std::pow (10.0f, db / 20.0f); }
    void setReleaseMs (float ms) noexcept { release = std::exp (-1.0f / (0.001f * juce::jmax (10.0f, ms) * (float) sampleRate)); }

    inline float process (float x) noexcept
    {
        const float level = std::abs (x);

        // the loudest sample still waiting in the look-ahead window
        if (level >= heldPeak) { heldPeak = level; peakLeft = (int) delay.size(); }
        else if (--peakLeft <= 0) { heldPeak = 0.0f; for (auto v : delay) heldPeak = juce::jmax (heldPeak, std::abs (v)); heldPeak = juce::jmax (heldPeak, level); peakLeft = (int) delay.size(); }

        const float target = heldPeak > ceiling ? ceiling / heldPeak : 1.0f;
        if (target < gain * 1.001f && target < 1.0f)
        {
            holdLeft = holdLength;
            if (target < gain) gain = attack * gain + (1.0f - attack) * target;
        }
        else if (holdLeft > 0) --holdLeft;
        else gain = release * gain + (1.0f - release) * target;

        const float delayed = delay[pos];
        delay[pos] = x;
        if (++pos == delay.size())
            pos = 0;

        return juce::jlimit (-ceiling, ceiling, delayed * gain);   // a last guard; rarely reached now
    }

private:
    double sampleRate = 48000.0;
    std::vector<float> delay;
    size_t pos = 0;
    int peakLeft = 0, holdLength = 480, holdLeft = 0;
    float heldPeak = 0.0f, gain = 1.0f, ceiling = 0.89f, attack = 0.0f, release = 0.0f;
};

//==============================================================================
/** Keeps the most recent audio so the interface can draw a live spectrum.
    push() is called from the audio thread; analyse() from the control thread.
    The two are not locked against each other: a display can tolerate reading
    a block that is a few samples stale. */
class SpectrumTap
{
public:
    static constexpr int fftOrder = 11, fftSize = 1 << fftOrder, capacity = fftSize * 2, numBands = 40;

    SpectrumTap() { buffer.fill (0.0f); }

    inline void push (float x) noexcept
    {
        const auto p = position.load (std::memory_order_relaxed);
        buffer[(size_t) (p & (capacity - 1))] = x;
        position.store (p + 1, std::memory_order_relaxed);
    }

    /** Fills bandsDb[numBands] with levels in dB for bands spaced evenly in pitch from 60 Hz to 16 kHz. */
    void analyse (juce::dsp::FFT& fft, double sampleRate, float* bandsDb, float* scratch /* 2 * fftSize */) const noexcept
    {
        const auto p = position.load (std::memory_order_relaxed);

        for (int i = 0; i < fftSize; ++i)
        {
            const float w = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) fftSize);
            scratch[i] = buffer[(size_t) ((p - (unsigned) fftSize + (unsigned) i) & (unsigned) (capacity - 1))] * w;
        }

        std::fill (scratch + fftSize, scratch + 2 * fftSize, 0.0f);
        fft.performFrequencyOnlyForwardTransform (scratch);

        const double lowHz = 60.0, highHz = 16000.0;
        const float fullScale = (float) fftSize / 4.0f;   // what a full-level sine reads after the Hann window

        for (int b = 0; b < numBands; ++b)
        {
            const double f0 = lowHz * std::pow (highHz / lowHz, (double) b / numBands);
            const double f1 = lowHz * std::pow (highHz / lowHz, (double) (b + 1) / numBands);
            const int k0 = juce::jlimit (1, fftSize / 2 - 1, (int) std::floor (f0 * fftSize / sampleRate));
            const int k1 = juce::jlimit (k0, fftSize / 2 - 1, (int) std::ceil (f1 * fftSize / sampleRate) - 1);

            float peak = 0.0f;
            for (int k = k0; k <= k1; ++k)
                peak = juce::jmax (peak, scratch[k]);

            bandsDb[b] = 20.0f * std::log10 (peak / fullScale + 1.0e-7f);
        }
    }

private:
    std::array<float, capacity> buffer;
    std::atomic<unsigned> position { 0 };
};

//==============================================================================
/** The whole mono processing chain. */
/** A touch on top of Clarus's ready AI voices, for the voices built from them:
    elder (Grandma, Grandpa): a slow, small shake in pitch and loudness and a softer top;
    goth (Goth Mommy): a darker, closer tone. 0 = none. The voice itself, and its key,
    come from the AI voice; this only colours it. */
class AiVoiceStyle
{
public:
    enum Style { none = 0, elder = 1, goth = 2 };

    void prepare (double sr)
    {
        fs = sr;
        line.assign ((size_t) juce::nextPowerOfTwo ((int) (0.02 * sr)), 0.0f);
        mask = (int) line.size() - 1;
        pos = 0;
        phase = drift = 0.0;
        for (auto* f : { &f1, &f2, &f3 }) f->reset();
        set (current);
    }

    void set (int s) noexcept
    {
        s = juce::jlimit (0, 2, s);
        if (s != current)
            for (auto* f : { &f1, &f2, &f3 }) f->reset();
        current = s;
        switch (current)
        {
            case elder:   // older voices lose some top, and a little brightness in the presence range
                f1.setLowPass (fs, 7000.0, 0.707);
                f2.setPeak (fs, 2800.0, 1.0, -1.5);
                f3.setLowShelf (fs, 160.0, -1.5);
                break;
            case goth:    // darker and closer: more body, less sparkle
                f1.setLowShelf (fs, 200.0, 2.5);
                f2.setPeak (fs, 2500.0, 0.9, -2.0);
                f3.setHighShelf (fs, 6000.0, -3.0);
                break;
            default: break;
        }
    }

    int get() const noexcept { return current; }

    inline float process (float x) noexcept
    {
        if (current == none) return x;
        x = f3.process (f2.process (f1.process (x)));
        if (current != elder) return x;

        // A gentle tremor: about 5.5 Hz, drifting a little, +-0.4 semitone in pitch
        // (a moving delay of a fraction of a millisecond) and +-8 % in loudness
        drift += 0.0002 * (rnd() - 0.5) - 0.00001 * drift;
        const double rate = 5.5 * (1.0 + juce::jlimit (-0.15, 0.15, drift));
        phase += juce::MathConstants<double>::twoPi * rate / fs;
        if (phase > juce::MathConstants<double>::twoPi) phase -= juce::MathConstants<double>::twoPi;
        const double s = std::sin (phase);
        line[(size_t) pos] = x;
        const double delay = (0.0022 + 0.00065 * s) * fs;   // 0.65 ms swing -> about +-2.2 % pitch at 5.5 Hz
        double rp = (double) pos - delay;
        if (rp < 0.0) rp += (double) (mask + 1);
        const int i0 = (int) rp;
        const float fr = (float) (rp - i0);
        const float a = line[(size_t) (i0 & mask)], b = line[(size_t) ((i0 + 1) & mask)];
        pos = (pos + 1) & mask;
        return (a + fr * (b - a)) * (float) (1.0 + 0.08 * std::cos (phase));
    }

private:
    double rnd() noexcept { seed = seed * 1664525u + 1013904223u; return (double) (seed >> 8) / 16777216.0; }
    double fs = 48000.0, phase = 0.0, drift = 0.0;
    std::vector<float> line;
    int mask = 0, pos = 0, current = 0;
    uint32_t seed = 777u;
    Biquad f1, f2, f3;
};

class DspChain
{
public:
    ChainParams params;
    SpectrumTap spectrumIn, spectrumOut;   // what goes in and what comes out, for the display

    void prepare (double sr, int maxBlockSize)
    {
        sampleRate = sr;
        lowCut.reset(); lowCut2.reset();
        gate.prepare (sr);
        order = params.order.load();
        swapGain = 1.0f;
        hum.prepare (sr);
        denoiser.prepare (sr);
        voiceModel.prepare();
        voiceModelAvailable = VoiceModelDenoiser::supports (sr);
        highQuality.prepare();
        hqAlignInput.prepare (4096);
        hqAlignModel.prepare (4096);
        hqTalkHold = 0;
        hqTalk = 0.0f;
        hqAlignStandard.prepare (4096);
        dereverb.prepare (sr);
        equalizer.prepare (sr);
        toneTrimNow = -1.0f;
        comp.prepare (sr);
        deesser.prepare (sr);
        color.prepare (sr);
        changer.prepare (sr);
        aiVoice.prepare (sr);
        aiStyle.prepare (sr);

        limiter.prepare (sr);
        juce::ignoreUnused (maxBlockSize);

        seenVersion = -1;   // force a coefficient update on the first block
        inPeak = outPeak = 0.0f;
        gainReduction = 0.0f;
        gateReduction = 0.0f;
    }

    int getLatencySamples() const noexcept
    {
        const int mode = params.denoiseMode.load();
        const bool hq      = isHighQualityActive();
        const bool model   = voiceModelAvailable && mode != 1 && ! hq;
        const bool profile = (mode != 2 || ! voiceModelAvailable) && ! hq;
        if (hq)   // High quality: the model and the Standard stages side by side, lined up
            return juce::jmax (highQuality.getLatencySamples() + (mode != 2 || ! voiceModelAvailable ? denoiser.getLatencySamples() : 0), standardLatency())
                     + (params.dereverbEnabled.load() ? dereverb.getLatencySamples() : 0)
                     + limiter.getLatencySamples();
        return (profile ? denoiser.getLatencySamples() : 0) + (model ? voiceModel.getLatencySamples() : 0)
                 + (hq ? highQuality.getLatencySamples() : 0)
                 + (params.dereverbEnabled.load() ? dereverb.getLatencySamples() : 0)
                 + limiter.getLatencySamples();
    }

    /** False when the device does not run at 48 kHz; the classic method is used instead. */
    bool isVoiceModelAvailable() const noexcept { return voiceModelAvailable; }

    /** Loads DeepFilterNet for the high quality setting. Control thread only;
        call it before setting denoise.quality to 1. False if it can't be used
        (clarus_df.dll missing or broken). */
    bool loadHighQuality() { return highQuality.load(); }
    /** Frames the High quality denoiser took over 6 ms on, since the last call. */
    int readHighQualitySlowFrames() { return highQuality.readSlowFrames(); }

    /** True when high quality is chosen and actually running (the model loaded
        and the device at 48 kHz). */
    bool isHighQualityActive() const noexcept
    {
        return params.denoiseQuality.load() == 1 && highQuality.isReady() && voiceModelAvailable;
    }

    /** Processes one block of mono audio in place. Audio thread only. */
    void process (float* data, int numSamples) noexcept
    {
        const int v = params.version.load();
        if (v != seenVersion)
        {
            seenVersion = v;
            updateFromParams();
        }
        // A ready AI voice takes over its built-in voice (Woman, Man...) once it has loaded;
        // until then the built-in one plays, so there is never a gap.
        useAiNow = useAiVoice || (aiFor >= 0 && aiVoice.getState() == AiVoice::State::ready);

        // The voice model hears the signal a few milliseconds after the profile
        // stage, which is close enough to tell that stage when nobody is talking.
        const float testVad = params.denoiseTestVad.load (std::memory_order_relaxed);
        const float speechNow = testVad >= -1.0f ? testVad
                                  : (useDenoise && useVoiceModel ? voiceModel.getSpeechProbability() : -1.0f);
        denoiser.setSpeechProbability (speechNow);

        // For the "is the mic working" line: the highest value since the last read
        if (speechNow > speechMeter.load (std::memory_order_relaxed))
            speechMeter.store (speechNow, std::memory_order_relaxed);

        float peakIn = 0.0f, peakOut = 0.0f;
        const auto wantedOrder = params.order.load (std::memory_order_relaxed);
        const float swapStep = 1.0f / (0.005f * (float) sampleRate);

        for (int i = 0; i < numSamples; ++i)
        {
            float x = data[i] * inGain;
            peakIn = juce::jmax (peakIn, std::abs (x));
            spectrumIn.push (x);

            for (int place = 0; place < ChainOrder::numStages; ++place)
                x = processStage (ChainOrder::at (order, place), x, speechNow);

            // Another order: fade out, change over in silence, fade in (5 ms each), so it can't click
            if (order != wantedOrder)
            {
                swapGain -= swapStep;
                if (swapGain <= 0.0f) { swapGain = 0.0f; order = wantedOrder; }
            }
            else if (swapGain < 1.0f)
                swapGain = juce::jmin (1.0f, swapGain + swapStep);

            x *= outGain * swapGain;
            if (useLimiter) x = limiter.process (x);

            data[i] = x;
        }

        if (muted)
            juce::FloatVectorOperations::clear (data, numSamples);

        for (int i = 0; i < numSamples; ++i)
        {
            peakOut = juce::jmax (peakOut, std::abs (data[i]));
            spectrumOut.push (data[i]);
        }

        // Meters: keep the highest value until the control thread reads it.
        if (peakIn  > inPeak.load())  inPeak  = peakIn;
        if (peakOut > outPeak.load()) outPeak = peakOut;
        gainReduction = useComp ? comp.getGainReductionDb() : 0.0f;
        gateReduction = useGate ? gate.getReductionDb() : 0.0f;
    }

    float readInputPeak()  noexcept { return inPeak.exchange (0.0f); }
    float readOutputPeak() noexcept { return outPeak.exchange (0.0f); }
    float readGainReductionDb() const noexcept { return gainReduction.load(); }
    float readGateReductionDb() const noexcept { return gateReduction.load(); }

    /** Highest speech likelihood (0..1) since the last call; -1 when the voice
        detector is not running (Denoiser off, or the device is not at 48 kHz). */
    float readSpeech() noexcept { return speechMeter.exchange (-1.0f); }

private:
    /** One step of the chain, on one sample. */
    inline float processStage (int stage, float x, float speechNow) noexcept
    {
        switch (stage)
        {
            case ChainOrder::clean:
                return processClean (x, speechNow);
            case ChainOrder::lowCut:
                if (useLowCut) { x = lowCut.process (x); if (useLowCut2) x = lowCut2.process (x); }
                return useHum ? hum.process (x) : x;
            case ChainOrder::gate:
                return useGate ? gate.process (x) : x;
            case ChainOrder::changer:
                if (useAiNow) return aiStyle.process (aiVoice.process (x));   // an AI voice (RVC) in place of the built-in voices
                return useChanger ? changer.process (x) : x;
            case ChainOrder::tone:
                if (useEq || useColor) x *= (toneTrimNow += (toneTrim - toneTrimNow) * toneTrimStep);
                if (useEq)    x = equalizer.process (x);
                if (useColor) x = color.process (x);
                return x;
            case ChainOrder::comp:
                return useComp ? comp.process (x) : x;
            case ChainOrder::deess:
                return useDeEss ? deesser.process (x) : x;
            default:
                return x;
        }
    }

    /** Room echo and noise reduction. */
    inline float processClean (float x, float speechNow) noexcept
    {
        if (useDereverb) x = dereverb.process (x);   // before noise reduction: it needs the room as it is
        if (useDenoise)
        {
            if (useHighQuality)
            {
                // The Standard stages run too, on the same sound. Their detector drives
                // the "is the mic working" line, switching back to Standard picks up
                // without a blip, and for a clear voice their result is mixed with the
                // model's: it keeps the voice natural and takes steady hiss and buzz
                // away, which the model leaves partly in place.
                // While you talk, the model hears the voice as it is: the noise profile
                // shaves the quiet treble off a voice (s, f, breath), and the model can't
                // bring it back, so the voice came out muffled. In pauses it gets the
                // sound after the noise profile, which keeps bursts of hiss out.
                float standard = x;
                if (useProfile)    standard = denoiser.process (standard);
                const float profiled = standard;
                if (useVoiceModel) standard = voiceModel.process (standard);
                const float unprofiled = hqAlignInput.push (x, hqInputWait);
                if (speechNow > 0.5f)      hqTalkHold = 2400;    // 50 ms: longer let a tail of hiss follow each word
                else if (hqTalkHold > 0)   --hqTalkHold;
                const float talk = hqTalkHold > 0 ? 1.0f : 0.0f;
                hqTalk += (talk > hqTalk ? 0.004f : 0.0003f) * (talk - hqTalk);   // in over 5 ms, out over 70 ms
                float model = highQuality.process (profiled + hqTalk * (unprofiled - profiled));
                // line them up: each path has its own delay
                model    = hqAlignModel.push (model, hqModelWait);
                standard = hqAlignStandard.push (standard, hqStandardWait);
                x = model + highQuality.blend() * (standard - model);
            }
            else
            {
                if (useProfile)    x = denoiser.process (x);
                if (useVoiceModel) x = voiceModel.process (x);
            }
        }
        return x;
    }

    void updateFromParams() noexcept
    {
        auto& p = params;
        inGain  = juce::Decibels::decibelsToGain (p.inputGainDb.load());
        outGain = juce::Decibels::decibelsToGain (p.outputGainDb.load());
        muted   = p.mute.load();

        useLowCut = p.lowCutEnabled.load();
        useLowCut2 = p.lowCutSteep.load();
        // one filter with a flat top, or two that make a flat top together (4th-order Butterworth)
        lowCut.setHighPass  (sampleRate, p.lowCutHz.load(), useLowCut2 ? 0.541 : 0.707);
        lowCut2.setHighPass (sampleRate, p.lowCutHz.load(), 1.307);

        const bool gateOn = p.gateEnabled.load();
        if (gateOn && ! useGate) gate.prepare (sampleRate);   // starts open
        useGate = gateOn;
        gate.set (p.gateThresholdDb.load(), p.gateRangeDb.load());

        useHum = p.humEnabled.load();
        hum.setFrequency (p.humHz.load(), p.humHarmonics.load());

        useDenoise = p.denoiseEnabled.load();
        const int mode = p.denoiseMode.load();
        const bool hq = p.denoiseQuality.load() == 1 && highQuality.isReady() && voiceModelAvailable;
        if (hq && ! useHighQuality)
            highQuality.restart();   // fade in once sound from the last time it ran has passed
        useHighQuality = hq;
        useVoiceModel = voiceModelAvailable && mode != 1;
        useProfile    = mode != 2 || ! voiceModelAvailable;
        {
            const int standard = standardLatency(), model = highQuality.getLatencySamples() + (useProfile ? denoiser.getLatencySamples() : 0);
            hqInputWait    = useProfile ? denoiser.getLatencySamples() : 0;
            hqModelWait    = juce::jlimit (0, 4095, standard - model);
            hqStandardWait = juce::jlimit (0, 4095, model - standard);
        }
        denoiser.setAmount (p.denoiseAmount.load());
        voiceModel.setAmount (p.denoiseAmount.load());
        highQuality.setAmount (p.denoiseAmount.load());

        const bool dereverbOn = p.dereverbEnabled.load();
        if (dereverbOn && ! useDereverb)
            dereverb.reset();   // start clean, not from sound heard before it was switched off
        useDereverb = dereverbOn;
        dereverb.setAmount (p.dereverbAmount.load());

        useEq = p.eqEnabled.load();
        if (! useEq) equalizer.snap();
        for (int i = 0; i < EqPoint::count; ++i)
            equalizer.set (i, p.eq[i].db.load(), p.eq[i].hz.load(), p.eq[i].q.load(), p.eq[i].shape.load());
        equalizer.ready();

        useColor = p.colorEnabled.load();
        useChanger = p.changerEnabled.load();
        useAiVoice = useChanger && p.changerEffect.load() == aiVoiceEffect;
        aiFor = useChanger ? p.aiVoiceFor.load() : -1;
        if (aiFor != p.changerEffect.load()) aiFor = -1;   // only for the voice that's picked
        changer.set (useAiVoice ? 0 : p.changerEffect.load(), p.changerAmount.load());
        aiVoice.setPitch (p.aiVoicePitch.load());
        aiVoice.setTargetPitch (p.aiVoiceTarget.load());
        aiStyle.set (useAiVoice || aiFor >= 0 ? p.aiVoiceStyle.load() : 0);
        color.set (p.colorX.load(), p.colorY.load());
        color.setRadio (p.colorRadio.load());
        color.setRoom (p.colorRoom.load());
        color.setPitch (p.colorPitch.load());
        color.setToneScale (useEq && useColor ? sharedToneScale() : 1.0f);
        toneTrim = toneLoudnessTrim();
        toneTrimStep = (float) (1.0 / (0.020 * sampleRate));   // follows the points of the Equalizer
        if (toneTrimNow < 0.0f || ! (useEq || useColor)) toneTrimNow = toneTrim;

        useDeEss = p.deessEnabled.load();
        deesser.setAmount (p.deessAmount.load());

        useComp = p.compEnabled.load();
        comp.set (p.compThresholdDb.load(), p.compRatio.load(), p.compAttackMs.load(),
                  p.compReleaseMs.load(), p.compMakeupDb.load());

        useLimiter = p.limiterEnabled.load();
        limiter.setThresholdDb (p.limiterThresholdDb.load());
        limiter.setReleaseMs (p.limiterReleaseMs.load());
    }

    double sampleRate = 48000.0;
    int seenVersion = -1;

    /** A plain delay of 0 to 4095 samples, to line up two paths. */
    struct Align
    {
        std::vector<float> buf;
        int pos = 0;
        void prepare (int size) { buf.assign ((size_t) size, 0.0f); pos = 0; }
        inline float push (float v, int delay) noexcept
        {
            if (delay <= 0 || buf.empty()) return v;
            const int n = (int) buf.size();
            buf[(size_t) pos] = v;
            const float out = buf[(size_t) ((pos - delay + n) % n)];
            pos = (pos + 1) % n;
            return out;
        }
    };
    Align hqAlignInput, hqAlignModel, hqAlignStandard;
    int hqInputWait = 0, hqModelWait = 0, hqStandardWait = 0;
    int hqTalkHold = 0;      // samples left until the voice counts as over
    float hqTalk = 0.0f;     // 0..1: how much of the model's input skips the noise profile

    /** Delay of the Standard stages as they are set now. */
    int standardLatency() const noexcept
    {
        const int mode = params.denoiseMode.load();
        const bool model   = voiceModelAvailable && mode != 1;
        const bool profile = mode != 2 || ! voiceModelAvailable;
        return (profile ? denoiser.getLatencySamples() : 0) + (model ? voiceModel.getLatencySamples() : 0);
    }

    Biquad lowCut, lowCut2;
    Equalizer equalizer;
    float toneTrim = 1.0f, toneTrimNow = -1.0f, toneTrimStep = 0.002f;

    double eqPowerAt (double f) const noexcept { return equalizer.powerAt (f); }

    /** Biggest boost, in dB, from 60 Hz to 16 kHz, of the EQ, the colour, or both. */
    float maxBoostDb (bool eq, bool col) const noexcept
    {
        double best = 0.0;
        for (int i = 0; i < 48; ++i)
        {
            const double f = 60.0 * std::pow (16000.0 / 60.0, i / 47.0);
            double h = 1.0;
            if (eq)  h *= eqPowerAt (f);
            if (col) h *= color.tonePowerAt (f);
            best = juce::jmax (best, 10.0 * std::log10 (h));
        }
        return (float) best;
    }

    /** The Equalizer and Voice colour often boost the same sounds (Clarity and presence
        at 3 kHz, Bass and a warm or radio voice at 100 to 200 Hz). Stacked, that made the
        voice harsh or boomy and pulled the mic's hiss up with it. Together, they may boost
        any one sound no more than the stronger of the two does alone (and at least 6 dB):
        the colour's tone is scaled down until they fit. */
    float sharedToneScale() noexcept
    {
        color.setToneScale (1.0f);
        const float limit = juce::jmax (6.0f, maxBoostDb (true, false), maxBoostDb (false, true));
        if (maxBoostDb (true, true) <= limit + 0.05f) return 1.0f;
        float lo = 0.0f, hi = 1.0f;
        for (int i = 0; i < 12; ++i)
        {
            const float mid = 0.5f * (lo + hi);
            color.setToneScale (mid);
            (maxBoostDb (true, true) <= limit ? lo : hi) = mid;
        }
        return lo;
    }

    /** Boosting makes a voice louder as well as brighter or fuller, and the extra level
        ran into the limiter (a flattened, crackly sound on loud words). So when the
        Equalizer and the colour's tone add up to more loudness on a typical voice (its
        average spectrum), the voice is turned down by that much before them. Cuts are
        left as they are: they never make anything clip. */
    float toneLoudnessTrim() const noexcept
    {
        if (! useEq && ! useColor) return 1.0f;
        // octave bands of an average speaking voice, in dB (long-term speech spectrum)
        static const double freqs[]  = { 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0 };
        static const double weights[] = { -2.0, 0.0, -1.0, -5.0, -10.0, -13.0, -16.0 };
        double before = 0.0, after = 0.0;
        for (int i = 0; i < 7; ++i)
        {
            const double w = std::pow (10.0, weights[i] / 10.0);
            double h = 1.0;
            if (useEq)    h *= eqPowerAt (freqs[i]);
            if (useColor) h *= color.tonePowerAt (freqs[i]);
            before += w;
            after  += w * h;
        }
        const double ratio = after / before;
        return ratio > 1.0 ? (float) (1.0 / std::sqrt (ratio)) : 1.0f;
    }

    HumRemover hum;
    Denoiser denoiser;
    VoiceModelDenoiser voiceModel;
    DeepFilterDenoiser highQuality;
    Dereverb dereverb;
    VoiceColor color;
    VoiceChanger changer;

public:
    /** The voice changer's effect number for "an AI voice": the voice itself is loaded with
        aiVoice.load (the engine's "aivoice.load" command). */
    static constexpr int aiVoiceEffect = 16;
    AiVoice aiVoice;
    AiVoiceStyle aiStyle;

private:
    bool useAiVoice = false, useAiNow = false;
    int aiFor = -1;   // the built-in voice that a ready AI voice stands in for, once it has loaded
    DeEsser deesser;
    NoiseGate gate;
    Compressor comp;
    Limiter limiter;
    juce::uint32 order = ChainOrder::standard;   // the order in use; follows params.order with a short fade
    float swapGain = 1.0f;

    float inGain = 1.0f, outGain = 1.0f;
    bool muted = false, useLowCut = true, useHum = true, useDenoise = true,
         useEq = false, useColor = false, useChanger = false, useDeEss = false, useComp = false, useLimiter = true,
         useVoiceModel = true, useProfile = true, voiceModelAvailable = true, useDereverb = false,
         useHighQuality = false, useLowCut2 = false, useGate = false;

    std::atomic<float> inPeak { 0.0f }, outPeak { 0.0f }, gainReduction { 0.0f }, gateReduction { 0.0f };

    std::atomic<float> speechMeter { -1.0f };
};

} // namespace clarus
