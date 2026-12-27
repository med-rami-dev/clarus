/*
  Clarus - "Hear myself" and the mixer's listen outputs.

  Plays a stereo mix (the cleaned voice and/or mixer tracks) on a second
  output, usually your headphones, while the main output goes to the virtual
  cable. The two devices run on separate clocks, so the sound is passed through
  a lock-free buffer and read back with
  a tiny, inaudible speed correction (at most 0.2 %) that keeps the buffer at
  its target size. If the buffer ever runs dry, the monitor goes quiet for a
  moment and starts again instead of crackling.

  Thread use:
    open(), close(), setGainDb()  message thread
    push()                        the main device's audio thread (stereo)
    render()                      the monitor device's audio thread
*/

#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

namespace clarus
{

class Monitor : private juce::AudioIODeviceCallback
{
public:
    Monitor() : fifo (fifoSize)
    {
        fifoData.resize ((size_t) fifoSize * 2, 0.0f);   // interleaved left, right
        stage.resize (stageSize * 2, 0.0f);
    }

    ~Monitor() override { close(); }

    /** Opens `deviceName` from `type` and starts playing what push() receives.
        Returns an empty string on success, or the reason it failed. */
    juce::String open (juce::AudioIODeviceType& type, const juce::String& deviceName,
                       double sampleRate, int mainBlockSize)
    {
        close();

        std::unique_ptr<juce::AudioIODevice> created (type.createDevice (deviceName, {}));
        if (created == nullptr)
            return "the device was not found";

        juce::BigInteger outs;
        outs.setRange (0, 2, true);
        const auto error = created->open ({}, outs, sampleRate, 0);
        if (error.isNotEmpty())
            return error;

        prepare (sampleRate, mainBlockSize, created->getCurrentBufferSizeSamples());
        outputLatency = created->getOutputLatencyInSamples();
        device = std::move (created);
        device->start (this);
        return {};
    }

    void close()
    {
        active = false;

        if (device != nullptr)
        {
            device->stop();
            device->close();
            device.reset();
        }
    }

    bool isOpen() const noexcept { return device != nullptr; }
    juce::String getDeviceName() const { return device != nullptr ? device->getName() : juce::String(); }

    void setGainDb (float db) noexcept { gain = juce::Decibels::decibelsToGain (db, -60.0f); }

    /** Extra delay this path adds on top of the voice processing, in samples. */
    int getLatencySamples() const noexcept { return targetFill + outputLatency; }

    /** True once if the device reported an error (unplugged headphones, say). */
    bool takeErrorFlag() noexcept { return failed.exchange (false); }

    /** Main audio thread: hands over the sound to play (left and right). */
    void push (const float* left, const float* right, int numSamples) noexcept
    {
        if (! active.load (std::memory_order_acquire))
            return;

        if (fifo.getFreeSpace() < numSamples)
            return;   // the monitor is not keeping up (or not started yet): drop rather than block

        int s1, n1, s2, n2;
        fifo.prepareToWrite (numSamples, s1, n1, s2, n2);
        int read = 0;
        for (int part = 0; part < 2; ++part)
        {
            const int start = part == 0 ? s1 : s2, count = part == 0 ? n1 : n2;
            float* dst = fifoData.data() + 2 * (size_t) start;
            for (int i = 0; i < count; ++i, ++read)
            {
                dst[2 * i]     = left[read];
                dst[2 * i + 1] = right[read];
            }
        }
        fifo.finishedWrite (n1 + n2);
    }

    /** Mono version: the same sound on both sides. */
    void push (const float* mono, int numSamples) noexcept { push (mono, mono, numSamples); }

    //==============================================================================
    // The parts below are public so that the test program can drive them without a device.

    void prepare (double sampleRate, int mainBlockSize, int monitorBlockSize)
    {
        rate = sampleRate;
        // Enough to ride out one block from each side plus a little jitter
        targetFill = mainBlockSize + monitorBlockSize + juce::roundToInt (0.005 * sampleRate);
        resetReader();
        fifo.reset();
        active.store (true, std::memory_order_release);
    }

    /** Monitor audio thread: fills `numChannels` outputs with the delayed sound. */
    void render (float* const* outputs, int numChannels, int numSamples) noexcept
    {
        const float g = gain.load (std::memory_order_relaxed);
        float* first  = numChannels > 0 ? outputs[0] : nullptr;
        float* second = numChannels > 1 ? outputs[1] : nullptr;

        for (int i = 0; i < numSamples; ++i)
        {
            float l = 0.0f, r = 0.0f;

            if (priming)
            {
                // Wait until the buffer holds the target amount, then start
                if (available() >= targetFill + 4)
                {
                    priming = false;
                    for (int k = 0; k < 4; ++k) next (histL[k], histR[k]);
                    frac = 0.0;
                }
            }

            if (! priming)
            {
                while (frac >= 1.0)
                {
                    if (available() == 0) { startPriming(); break; }
                    for (int k = 0; k < 3; ++k) { histL[k] = histL[k + 1]; histR[k] = histR[k + 1]; }
                    next (histL[3], histR[3]);
                    frac -= 1.0;
                }

                if (! priming)
                {
                    l = g * hermite (histL, (float) frac);
                    r = g * hermite (histR, (float) frac);
                    frac += ratio;
                }
            }

            if (first != nullptr)  first[i]  = second != nullptr ? l : 0.5f * (l + r);
            if (second != nullptr) second[i] = r;
        }

        // Any further channels (surround outputs) get the left side
        if (first != nullptr)
            for (int ch = 2; ch < numChannels; ++ch)
                if (outputs[ch] != nullptr)
                    juce::FloatVectorOperations::copy (outputs[ch], first, numSamples);

        updateRatio();
        ++blocksRendered;
    }

    // Counters for the test program
    int underruns = 0, skips = 0;
    long blocksRendered = 0;
    double currentRatio() const noexcept { return ratio; }
    int currentFill() const noexcept { return available(); }
    int getTargetFill() const noexcept { return targetFill; }

private:
    //==============================================================================
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* outputs, int numOutputs,
                                           int numSamples, const juce::AudioIODeviceCallbackContext&) override
    {
        juce::ScopedNoDenormals noDenormals;
        render (outputs, numOutputs, numSamples);
    }

    void audioDeviceAboutToStart (juce::AudioIODevice*) override {}
    void audioDeviceStopped() override {}
    void audioDeviceError (const juce::String&) override { failed = true; }

    //==============================================================================
    int available() const noexcept { return fifo.getNumReady() + (stageCount - stagePos); }

    /** Takes one stereo frame, refilling the small local stage from the shared buffer. */
    void next (float& l, float& r) noexcept
    {
        if (stagePos >= stageCount)
        {
            stagePos = 0;
            stageCount = 0;
            const int want = juce::jmin ((int) stageSize, fifo.getNumReady());
            if (want <= 0) { l = r = 0.0f; return; }

            int s1, n1, s2, n2;
            fifo.prepareToRead (want, s1, n1, s2, n2);
            if (n1 > 0) std::copy (fifoData.begin() + 2 * s1, fifoData.begin() + 2 * (s1 + n1), stage.begin());
            if (n2 > 0) std::copy (fifoData.begin() + 2 * s2, fifoData.begin() + 2 * (s2 + n2), stage.begin() + 2 * n1);
            fifo.finishedRead (n1 + n2);
            stageCount = n1 + n2;
        }

        l = stage[2 * (size_t) stagePos];
        r = stage[2 * (size_t) stagePos + 1];
        ++stagePos;
    }

    void skip (int count) noexcept
    {
        const int fromStage = juce::jmin (count, stageCount - stagePos);
        stagePos += fromStage;
        count -= fromStage;

        if (count > 0)
        {
            int s1, n1, s2, n2;
            fifo.prepareToRead (juce::jmin (count, fifo.getNumReady()), s1, n1, s2, n2);
            fifo.finishedRead (n1 + n2);
        }
    }

    /** 4-point Hermite between h[1] and h[2]. */
    static float hermite (const float* h, float t) noexcept
    {
        const float xm1 = h[0], x0 = h[1], x1 = h[2], x2 = h[3];
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + x0;
    }

    void startPriming() noexcept
    {
        priming = true;
        ++underruns;
    }

    void resetReader() noexcept
    {
        priming = true;
        frac = 0.0;
        ratio = 1.0;
        smoothedFill = -1.0;
        stagePos = stageCount = 0;
        for (auto& h : histL) h = 0.0f;
        for (auto& h : histR) h = 0.0f;
    }

    /** Nudges the reading speed so the buffer stays near its target size. */
    void updateRatio() noexcept
    {
        if (priming)
            return;

        const int fill = available();

        // Far too much waiting (a stall on the main side): jump back to the target
        if (fill > targetFill + juce::roundToInt (0.1 * rate))
        {
            skip (fill - targetFill);
            smoothedFill = targetFill;
            ++skips;
            return;
        }

        smoothedFill = smoothedFill < 0.0 ? fill : smoothedFill + 0.02 * (fill - smoothedFill);
        const double errorSeconds = (smoothedFill - targetFill) / rate;
        ratio = 1.0 + juce::jlimit (-0.002, 0.002, errorSeconds * 0.2);
    }

    //==============================================================================
    static constexpr int fifoSize = 65536;
    static constexpr size_t stageSize = 256;

    std::unique_ptr<juce::AudioIODevice> device;
    juce::AbstractFifo fifo;
    std::vector<float> fifoData, stage;
    int stagePos = 0, stageCount = 0;

    std::atomic<bool> active { false }, failed { false };
    std::atomic<float> gain { 1.0f };

    double rate = 48000.0, frac = 0.0, ratio = 1.0, smoothedFill = -1.0;
    float histL[4] {}, histR[4] {};
    bool priming = true;
    int targetFill = 2400, outputLatency = 0;
};

} // namespace clarus
