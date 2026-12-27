// Clarus - open-source microphone processing
// High quality noise removal with DeepFilterNet 3, loaded at run time.
#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <chrono>
#include <atomic>
#include <cmath>
#include <mutex>

namespace clarus
{

//==============================================================================
/** DeepFilterNet 3 (https://github.com/Rikorose/DeepFilterNet, MIT or Apache-2.0)
    lives in its own library, clarus_df.dll, next to clarus_engine.exe. It is
    built from Rust (see engine/thirdparty/deepfilternet). Loading it at run
    time keeps the engine buildable without Rust, and if the file is missing or
    broken, Clarus simply keeps using RNNoise. */
class DeepFilterLibrary
{
public:
    struct State;

    using CreateFn  = State* (*) (float);
    using SizeFn    = size_t (*) (const State*);
    using SetFn     = void (*) (State*, float);
    using ProcessFn = float (*) (State*, const float*, float*);
    using FreeFn    = void (*) (State*);

    CreateFn  create = nullptr;
    SizeFn    frameLength = nullptr, sampleRate = nullptr;
    SetFn     setAttenLim = nullptr;
    ProcessFn process = nullptr;
    FreeFn    destroy = nullptr;

    static DeepFilterLibrary& get()
    {
        static DeepFilterLibrary instance;
        return instance;
    }

    /** Loads the library once. Not for the audio thread. */
    bool load()
    {
        std::lock_guard<std::mutex> lock (mutex);

        if (tried)
            return loaded;

        tried = true;

       #if JUCE_WINDOWS
        const juce::String fileName ("clarus_df.dll");
       #elif JUCE_MAC
        const juce::String fileName ("libclarus_df.dylib");
       #else
        const juce::String fileName ("libclarus_df.so");
       #endif

        const auto file = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile (fileName);

        if (! file.existsAsFile() || ! lib.open (file.getFullPathName()))
            return false;

        create      = (CreateFn)  lib.getFunction ("clarus_df_create");
        frameLength = (SizeFn)    lib.getFunction ("clarus_df_frame_length");
        sampleRate  = (SizeFn)    lib.getFunction ("clarus_df_sample_rate");
        setAttenLim = (SetFn)     lib.getFunction ("clarus_df_set_atten_lim");
        process     = (ProcessFn) lib.getFunction ("clarus_df_process");
        destroy     = (FreeFn)    lib.getFunction ("clarus_df_free");

        loaded = create != nullptr && frameLength != nullptr && sampleRate != nullptr
              && setAttenLim != nullptr && process != nullptr && destroy != nullptr;
        return loaded;
    }

private:
    DeepFilterLibrary() = default;

    juce::DynamicLibrary lib;   // never closed: the engine keeps it until it exits
    std::mutex mutex;
    bool tried = false, loaded = false;
};

//==============================================================================
/** Noise removal with DeepFilterNet 3: removes more than RNNoise (keyboards,
    fans, voices in the background) and keeps the voice more natural, for more
    CPU and a little more delay.

    Works at 48 kHz, in blocks of 480 samples, like RNNoise. "Amount" sets how
    far the noise may be turned down (the model's own attenuation limit):
    0 % = untouched, 50 % = up to 20 dB, 100 % = no limit. */
class DeepFilterDenoiser
{
public:
    static constexpr int frameSize  = 480;
    static constexpr int modelDelay = 1440;   // the model's own delay, measured (30 ms)

    ~DeepFilterDenoiser()
    {
        if (auto* s = state.exchange (nullptr))
            DeepFilterLibrary::get().destroy (s);
    }

    /** Loads the model the first time (takes a fraction of a second). Control
        thread only. Returns true when it is ready to use. */
    bool load()
    {
        if (state.load() != nullptr)
            return true;

        auto& lib = DeepFilterLibrary::get();

        if (! lib.load())
            return false;

        auto* s = lib.create (100.0f);

        if (s == nullptr)
            return false;

        if (lib.frameLength (s) != (size_t) frameSize || lib.sampleRate (s) != 48000)
        {
            lib.destroy (s);
            return false;
        }

        state.store (s);
        return true;
    }

    bool isReady() const noexcept { return state.load() != nullptr; }

    int getLatencySamples() const noexcept { return frameSize + modelDelay; }

    void prepare() noexcept
    {
        in.fill (0.0f);
        out.fill (0.0f);
        pos = 0;
        frameEnergy = 0.0f;
        levelDb = -26.0f;                              // a typical USB mic, until the voice is heard
        gainDb = 12.0f;
        preGain = juce::Decibels::decibelsToGain (gainDb);
        gains.fill (preGain);
        curGain = preGain; gainStep = 0.0f;
        dryMix = dryTarget = 0.0f; snrDb = 0.0f;
        delayGain.fill (preGain); delayPos = 0;
        frameIndex = 0;
        slowFrames.store (0);
        restart();
    }

    /** Call when the stage is switched back on: the model may still hold sound
        from the last time it ran, so its output fades in once that has passed. */
    void restart() noexcept
    {
        fadeWait = frameSize + modelDelay;
        fadeGain = 0.0f;
    }

    /** Audio thread. */
    void setAmount (float amount01) noexcept
    {
        const float a = juce::jlimit (0.0f, 1.0f, amount01);
        const float limitDb = a >= 0.999f ? 100.0f : juce::jmax (0.01f, 40.0f * a);
        // How much of the clear-voice mix (see blend()) is used: a little less above
        // 50 %, so 100 % leans on the model most and pauses come out cleanest. Kept
        // small: the Standard clean-up is duller than the model's.
        maxDry = 0.425f - 0.25f * juce::jmax (0.0f, a - 0.5f);

        if (auto* s = state.load (std::memory_order_acquire))
            DeepFilterLibrary::get().setAttenLim (s, limitDb);
    }

    /** 0..1: how much of the Standard clean-up to mix with the model's output for the
        sample just returned. Before 1.7.24 this mixed in the untouched original instead,
        so on a mic with hiss or buzz, up to 85 % of that noise came back under every
        clear word: High quality sounded noisier than Standard. Never mix the original
        in, not even for a mic that seems silent: this stage hears the sound after the
        noise profile, so it can't tell a silent mic from a hissy one. Audio thread. */
    float blend() const noexcept { return dryMix; }

    /** How many 10 ms frames took longer than 6 ms to clean since the last call (a
        frame that slow risks gaps in the sound). Control thread. */
    int readSlowFrames() noexcept { return slowFrames.exchange (0); }

    inline float process (float x) noexcept
    {
        // DeepFilterNet judges what is voice partly by how loud it is: a quiet mic
        // (most USB mics peak around -20 to -30 dBFS) makes it treat the voice as
        // noise, so it cuts words and leaves a buzzy rest. So the voice goes in at
        // the level the model was trained on, and the same gain is taken off again
        // on the way out, sample by sample, so the level you hear doesn't change.
        frameEnergy += x * x;
        // the gain glides sample by sample to the new frame's value: a step every
        // 10 ms, undone after the model's overlapping windows, left a 100 Hz buzz
        curGain += gainStep;
        in[(size_t) pos] = x * curGain;
        // the same glide, delayed like the sound, is taken off again
        const float g = delayGain[(size_t) delayPos];
        delayGain[(size_t) delayPos] = curGain;
        if (++delayPos == (int) delayGain.size()) delayPos = 0;
        float y = out[(size_t) pos] / g;
        dryMix += 0.0005f * (dryTarget - dryMix);   // glides over about 40 ms

        if (++pos == frameSize)
        {
            pos = 0;
            gains[(size_t) (frameIndex % gainHistory)] = preGain;

            if (auto* s = state.load (std::memory_order_acquire))
            {
                const auto t0 = std::chrono::steady_clock::now();
                const float lsnr = DeepFilterLibrary::get().process (s, in.data(), out.data());
                if (lsnr > -999.0f)
                    snrDb += (lsnr > snrDb ? 0.5f : 0.15f) * (lsnr - snrDb);   // quick up, slower down
                // A clear voice keeps its natural sound: the model is mixed with the
                // Standard clean-up of the same sound (see blend()), more the clearer the
                // voice is. In noise the model gets the whole say.
                // (measured on a clean voice: the model's SNR sits around 28 dB in words;
                // with keyboard, fan and hiss under it, around 7 dB)
                const float clear = juce::jlimit (0.0f, 1.0f, (snrDb - 15.0f) / (30.0f - 15.0f));
                dryTarget = clear * maxDry;
                if (std::chrono::steady_clock::now() - t0 > std::chrono::microseconds (6000))
                    slowFrames.fetch_add (1, std::memory_order_relaxed);

            }
            else
            {
                out.fill (0.0f);
            }

            ++frameIndex;
            updateGain();
            gainStep = (preGain - curGain) / (float) frameSize;
        }

        if (fadeWait > 0)
        {
            --fadeWait;
            return 0.0f;
        }

        if (fadeGain < 1.0f)
        {
            fadeGain = juce::jmin (1.0f, fadeGain + 1.0f / 480.0f);   // 10 ms fade in
            y *= fadeGain;
        }

        return y;
    }

private:
    static constexpr int gainHistory = 8;
    static constexpr float targetDb = -14.0f;   // loudest 10 ms of speech, as RMS: about -5 dBFS peaks

    /** Follows the voice level (quick to rise, slow to fall, 3 dB a second) and sets
        the gain for the next frame: up to +30 dB for a quiet mic, down to -6 dB for
        a very hot one. The gain rises slowly and falls quickly, so a sudden shout
        never goes in far too loud. */
    void updateGain() noexcept
    {
        const float rmsDb = 10.0f * std::log10 (frameEnergy / (float) frameSize + 1.0e-12f);
        frameEnergy = 0.0f;

        if (rmsDb > levelDb)
            levelDb += (rmsDb - levelDb) * 0.35f;
        else
            levelDb = juce::jmax (-50.0f, levelDb - 0.03f);

        const float wanted = juce::jlimit (-6.0f, 30.0f, targetDb - levelDb);
        gainDb = wanted > gainDb ? juce::jmin (wanted, gainDb + 0.2f) : juce::jmax (wanted, gainDb - 2.0f);
        preGain = juce::Decibels::decibelsToGain (gainDb);
    }

    std::atomic<DeepFilterLibrary::State*> state { nullptr };
    std::array<float, frameSize> in {}, out {};
    std::array<float, gainHistory> gains {};
    std::array<float, frameSize + modelDelay> delayGain {};   // the input gain, delayed like the sound
    int delayPos = 0;
    float curGain = 1.0f, gainStep = 0.0f;
    float dryMix = 0.0f, dryTarget = 0.0f, snrDb = 0.0f, maxDry = 0.85f;
    int pos = 0, fadeWait = 0;
    float fadeGain = 1.0f;
    float frameEnergy = 0.0f, levelDb = -40.0f, gainDb = 0.0f, preGain = 1.0f;
    juce::int64 frameIndex = 0;
    std::atomic<int> slowFrames { 0 };
};

} // namespace clarus
