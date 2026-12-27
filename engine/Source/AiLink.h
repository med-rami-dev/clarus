// Link between the engine and clarus_ai (voice commands), plus the sound
// player behind "Clarus, play <sound>".
//
// The audio thread hands the untouched mic to push(); a background thread
// sends it to clarus_ai at 16 kHz over 127.0.0.1 and reads back short lines:
//   "mute" / "unmute"  hold the voice while a command is spoken (5 ms fades)
//   "erase <ms>"       blank the newest <ms> of the hide-word delay
//
// Hide the word "Clarus" (off by default): the voice is held back by 0.8 s,
// so by the time the wake word is recognised, "Clarus" has not reached your
// friends yet and can be blanked. The price is that your voice is 0.8 s late
// all the time, which is why it is a choice and not the default.
#pragma once
#include <juce_core/juce_core.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <atomic>
#include <thread>
#include <mutex>
#include <memory>

namespace clarus {

class AiLink
{
public:
    ~AiLink() { disconnect(); }

    void prepare (double sampleRate)
    {
        sr = sampleRate > 0 ? sampleRate : 48000.0;
        ratio = sr / 16000.0;
        delay.assign ((size_t) (sr * 1.0) + 1, 0.0f);
        delayWrite = 0;
        interp.reset();
        inCount = 0;
        fade = held.load() ? 0.0f : 1.0f;
    }

    void connect (int port)
    {
        disconnect();
        stopFlag = false;
        worker = std::thread ([this, port] { run (port); });
    }

    void disconnect()
    {
        stopFlag = true;
        {
            // the worker owns the socket; closing it under the lock means it can't be
            // freed while this thread is closing it
            const std::lock_guard<std::mutex> g (socketLock);
            if (socket != nullptr) socket->close();
        }
        if (worker.joinable()) worker.join();
        held = false;
    }

    bool isConnected() const { return connected.load(); }
    void setHideWord (bool on) { hideWord = on; }   // the delay is worked out from the current sample rate

    // ---- audio thread ----
    void push (const float* mono, int n) noexcept
    {
        if (! connected.load (std::memory_order_relaxed)) return;
        // resample to 16 kHz: collect input, turn what is enough into output
        for (int done = 0; done < n;)
        {
            const int take = juce::jmin (n - done, inCap - inCount);
            std::memcpy (inBuf + inCount, mono + done, (size_t) take * sizeof (float));
            inCount += take; done += take;
            const int outN = juce::jmin (1024, (int) ((inCount - 8) / ratio));
            if (outN > 0)
            {
                float tmp[1024];
                const int used = interp.process (ratio, inBuf, tmp, outN, inCount, 0);
                write16k (tmp, outN);
                std::memmove (inBuf, inBuf + used, (size_t) (inCount - used) * sizeof (float));
                inCount -= used;
            }
            else if (inCount >= inCap) inCount = 0;   // cannot happen at sane rates
        }
    }

    // The voice after the effects: optional delay, then the command hold.
    void applyHold (float* x, int n) noexcept
    {
        const int size = (int) delay.size();
        // 0.8 s at the current rate, never longer than the buffer (the rate can change
        // after the setting was made)
        const int d = (hideWord.load() && size > 1) ? juce::jmin ((int) (sr * 0.8), size - 1) : 0;
        if (d > 0)
        {
            const int eraseNow = eraseRequest.exchange (0);
            if (eraseNow > 0)    // blank what has not been heard yet
                for (int i = 1; i <= juce::jmin (eraseNow, d); ++i)
                    delay[(size_t) ((delayWrite - i + size) % size)] = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                delay[(size_t) delayWrite] = x[i];
                x[i] = delay[(size_t) ((delayWrite - d + size) % size)];
                delayWrite = (delayWrite + 1) % size;
            }
        }
        const float target = held.load (std::memory_order_relaxed) ? 0.0f : 1.0f;
        const float step = 1.0f / (float) (sr * 0.005);
        for (int i = 0; i < n; ++i)
        {
            fade += juce::jlimit (-step, step, target - fade);
            x[i] *= fade;
        }
    }

    bool isHeld() const { return held.load(); }

private:
    void write16k (const float* x, int n) noexcept
    {
        int s1, n1, s2, n2;
        fifo.prepareToWrite (n, s1, n1, s2, n2);
        if (n1 > 0) std::memcpy (ring + s1, x, (size_t) n1 * sizeof (float));
        if (n2 > 0) std::memcpy (ring + s2, x + n1, (size_t) n2 * sizeof (float));
        fifo.finishedWrite (n1 + n2);    // when full, the newest audio is dropped
    }

    void run (int port)
    {
        while (! stopFlag)
        {
            auto owned = std::make_unique<juce::StreamingSocket>();
            auto& s = *owned;
            {
                const std::lock_guard<std::mutex> g (socketLock);
                if (stopFlag) break;
                socket = owned.get();
            }
            if (! s.connect ("127.0.0.1", port, 1000))
            {
                { const std::lock_guard<std::mutex> g (socketLock); socket = nullptr; }
                for (int i = 0; i < 10 && ! stopFlag; ++i) juce::Thread::sleep (50);
                continue;
            }
            fifo.reset();
            connected = true;
            std::string lineBuf;
            float out[1024];
            while (! stopFlag)
            {
                // send what the audio thread collected
                int s1, n1, s2, n2;
                const int ready = fifo.getNumReady();
                if (ready > 0)
                {
                    fifo.prepareToRead (juce::jmin (ready, 1024), s1, n1, s2, n2);
                    std::memcpy (out, ring + s1, (size_t) n1 * sizeof (float));
                    if (n2 > 0) std::memcpy (out + n1, ring + s2, (size_t) n2 * sizeof (float));
                    fifo.finishedRead (n1 + n2);
                    if (s.write (out, (int) ((n1 + n2) * sizeof (float))) < 0) break;
                }
                // read any control lines
                const int r = s.waitUntilReady (true, ready > 0 ? 0 : 20);
                if (r < 0) break;
                if (r > 0)
                {
                    char buf[256];
                    const int got = s.read (buf, sizeof (buf), false);
                    if (got <= 0) break;
                    for (int i = 0; i < got; ++i)
                    {
                        if (buf[i] != '\n') { lineBuf += buf[i]; continue; }
                        handleLine (lineBuf);
                        lineBuf.clear();
                    }
                }
            }
            connected = false;
            held = false;            // never leave the mic muted if the helper goes away
            const std::lock_guard<std::mutex> g (socketLock);
            socket = nullptr;        // `owned` is freed after this, outside anyone's reach
        }
    }

    void handleLine (const std::string& l)
    {
        if (l == "mute") held = true;
        else if (l == "unmute") held = false;
        else if (l.rfind ("erase ", 0) == 0)
            eraseRequest = (int) (std::atoi (l.c_str() + 6) * sr / 1000.0);
    }

    double sr = 48000, ratio = 3;
    static constexpr int inCap = 4096;
    float inBuf[inCap] {};
    int inCount = 0;
    juce::LagrangeInterpolator interp;
    static constexpr int ringSize = 16000 * 2;
    float ring[ringSize] {};
    juce::AbstractFifo fifo { ringSize };
    std::vector<float> delay;
    int delayWrite = 0;
    std::atomic<int> eraseRequest { 0 };
    std::atomic<bool> held { false }, connected { false }, stopFlag { false }, hideWord { false };
    float fade = 1.0f;
    std::mutex socketLock;
    juce::StreamingSocket* socket = nullptr;
    std::thread worker;
};

//==============================================================================
// Plays a short sound into what your friends hear ("Clarus, play airhorn").
class SoundPlayer
{
public:
    void prepare (double sampleRate) { sr = sampleRate; }

    // control thread: decode the whole file now, the audio thread only copies
    bool load (const juce::File& f, float gain, juce::String& err)
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
        if (! r) { err = "Can't read " + f.getFileName(); return false; }
        const auto maxLen = (juce::int64) (r->sampleRate * 15);    // 15 s at most
        const int len = (int) juce::jmin (r->lengthInSamples, maxLen);
        juce::AudioBuffer<float> b ((int) r->numChannels, len);
        r->read (&b, 0, len, 0, true, true);
        std::vector<float> mono ((size_t) len);
        for (int c = 0; c < b.getNumChannels(); ++c)
            for (int i = 0; i < len; ++i) mono[(size_t) i] += b.getSample (c, i) / (float) b.getNumChannels();
        const double ratio = r->sampleRate / sr;
        auto next = std::make_shared<std::vector<float>> ((size_t) (len / ratio));
        juce::LagrangeInterpolator li;
        li.process (ratio, mono.data(), next->data(), (int) next->size());
        for (auto& v : *next) v *= gain;
        std::atomic_store (&queued, next);
        return true;
    }

    void stop() { stopRequest = true; }

    // audio thread: add to the voice
    void mixInto (float* x, int n) noexcept
    {
        if (stopRequest.exchange (false)) { current.reset(); }
        if (auto q = std::atomic_exchange (&queued, std::shared_ptr<std::vector<float>>())) { current = q; pos = 0; }
        if (! current) return;
        const int left = (int) current->size() - pos;
        const int k = juce::jmin (left, n);
        for (int i = 0; i < k; ++i) x[i] += (*current)[(size_t) (pos + i)];
        pos += k;
        if (pos >= (int) current->size()) current.reset();   // freed on the audio thread: small, rare
    }

private:
    double sr = 48000;
    std::shared_ptr<std::vector<float>> queued, current;
    int pos = 0;
    std::atomic<bool> stopRequest { false };
};

} // namespace clarus
