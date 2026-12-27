// Clarus - open-source microphone processing
// AI voices: RVC v2 voice models, run by rvc-native (clarus_rvc.dll) on the graphics card
// (DirectML) or the CPU.
#pragma once

#include <juce_core/juce_core.h>
#include <rvcn/rvcn.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace clarus
{

//==============================================================================
/** rvc-native (https://github.com/w-okada/voice-changer, src/engines/rvc, MIT) lives in
    its own library, clarus_rvc.dll, next to clarus_engine.exe. It is built with MinGW
    (see engine/thirdparty/rvc-native), not with the compiler that builds the engine, so
    it is loaded at run time and only its C functions are used. If it is missing, the AI
    voices say so and everything else keeps working. */
class RvcLibrary
{
public:
    decltype (&rvcn_abi_version)              abiVersion = nullptr;
    decltype (&rvcn_backend_status)           backendStatus = nullptr;
    decltype (&rvcn_stream_config_init)       configInit = nullptr;
    decltype (&rvcn_stream_create)            create = nullptr;
    decltype (&rvcn_stream_destroy)           destroy = nullptr;
    decltype (&rvcn_stream_process)           process = nullptr;
    decltype (&rvcn_stream_reset)             reset = nullptr;
    decltype (&rvcn_stream_set_pitch_shift)   setPitch = nullptr;
    decltype (&rvcn_stream_set_sample_rates)  setRates = nullptr;
    decltype (&rvcn_stream_get_info)          getInfo = nullptr;
    decltype (&rvcn_stream_output_bound)      outputBound = nullptr;
    decltype (&rvcn_probe_model)              probeModel = nullptr;
    decltype (&rvcn_last_error)               lastError = nullptr;

    static RvcLibrary& get()
    {
        static RvcLibrary instance;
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
        const juce::String fileName ("clarus_rvc.dll");
       #elif JUCE_MAC
        const juce::String fileName ("libclarus_rvc.dylib");
       #else
        const juce::String fileName ("libclarus_rvc.so");   // only for testing on Linux
       #endif

        const auto file = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile (fileName);
        if (! file.existsAsFile() || ! lib.open (file.getFullPathName()))
        {
            problem = fileName + " is missing next to the engine";
            return false;
        }

        const auto fn = [this] (const char* name) { return lib.getFunction (name); };
        abiVersion    = (decltype (abiVersion))    fn ("rvcn_abi_version");
        backendStatus = (decltype (backendStatus)) fn ("rvcn_backend_status");
        configInit    = (decltype (configInit))    fn ("rvcn_stream_config_init");
        create        = (decltype (create))        fn ("rvcn_stream_create");
        destroy       = (decltype (destroy))       fn ("rvcn_stream_destroy");
        process       = (decltype (process))       fn ("rvcn_stream_process");
        reset         = (decltype (reset))         fn ("rvcn_stream_reset");
        setPitch      = (decltype (setPitch))      fn ("rvcn_stream_set_pitch_shift");
        setRates      = (decltype (setRates))      fn ("rvcn_stream_set_sample_rates");
        getInfo       = (decltype (getInfo))       fn ("rvcn_stream_get_info");
        outputBound   = (decltype (outputBound))   fn ("rvcn_stream_output_bound");
        probeModel    = (decltype (probeModel))    fn ("rvcn_probe_model");
        lastError     = (decltype (lastError))     fn ("rvcn_last_error");

        loaded = abiVersion && backendStatus && configInit && create && destroy && process && reset
              && setPitch && setRates && getInfo && outputBound && probeModel && lastError;
        if (! loaded)
            problem = fileName + " is from another version";
        else if (abiVersion() != RVCN_ABI_VERSION)
        {
            loaded = false;
            problem = fileName + " is from another version (ABI " + juce::String (abiVersion()) + ")";
        }
        return loaded;
    }

    juce::String getProblem() const { return problem; }

    juce::String error() const
    {
        if (lastError == nullptr) return {};
        const char* e = lastError (nullptr);
        return e != nullptr ? juce::String (juce::CharPointer_UTF8 (e)) : juce::String();
    }

private:
    RvcLibrary() = default;
    juce::DynamicLibrary lib;   // never closed: the engine keeps it until it exits
    std::mutex mutex;
    bool tried = false, loaded = false;
    juce::String problem;
};

//==============================================================================
struct AiVoiceSettings
{
    juce::String voice;          // RVC v2 .pth
    juce::String index;          // optional .index next to it
    juce::String hubert, rmvpe;  // the shared models (downloaded once)
    int device = 0;              // 0 = graphics card if it works, else CPU; 1 = graphics card only; 2 = CPU only
    double chunkSec = 0.12;      // the delay setting: longer is steadier on slow PCs
};

//==============================================================================
/** Runs one RVC voice on the mic.

    The model works on chunks (0.08 to 0.24 s) and a chunk takes tens of milliseconds to
    convert, far more than one audio block, so it never runs on the audio thread. The audio
    thread only puts samples in a queue and takes converted ones out; a worker thread does
    the converting. Output starts once a little converted sound is queued ("primed"), and
    if the worker ever falls behind, the queue primes again rather than crackling.

    While the voice is loading or after an error, process() passes the voice through as it
    is, and the app says so. */
/** Follows the speaker's usual pitch (Hz), cheaply, on the audio thread: YIN on a
    quarter-rate copy every ~10 ms, then a slow average of the voiced frames. The AI voice
    uses it to set its own key, so a man and a woman both land on the voice's pitch. */
class SpeakerPitch
{
public:
    void prepare (double sr) noexcept
    {
        fs = sr;
        hopIn = juce::jmax (64, (int) std::lround (sr * 0.0107));
        lpCoeff = (float) std::exp (-2.0 * juce::MathConstants<double>::pi * 1400.0 / sr);
        reset();
    }
    void reset() noexcept { a1 = a2 = 0.0f; n = 0; pos = 0; frames = 0; logHz = std::log2 (120.0); std::fill (std::begin (dec), std::end (dec), 0.0f); }

    inline void push (float x) noexcept
    {
        a1 = x + lpCoeff * (a1 - x);
        a2 = a1 + lpCoeff * (a2 - a1);
        if ((++n & 3) == 0)
        {
            dec[pos & (size - 1)] = a2;
            ++pos;
            if ((pos % (hopIn / 4)) == 0)
                track();
        }
    }

    /** How many voiced frames it has heard (about 100 a second while talking). */
    int heard() const noexcept { return frames; }
    double hz() const noexcept { return std::pow (2.0, logHz); }

private:
    void track() noexcept
    {
        const double fsd = fs / 4.0;
        const int tauMin = (int) (fsd / 420.0), tauMax = juce::jmin (maxTau, (int) (fsd / 70.0));
        float x[win + maxTau + 1];
        const int len = win + tauMax + 1;
        double energy = 0.0;
        for (int k = 0; k < len; ++k)
        {
            x[k] = dec[(pos - len + k) & (size - 1)];
            if (k < win) energy += (double) x[k] * x[k];
        }
        if (energy / win < 3.0e-6) return;   // silence or very quiet

        float diff[maxTau + 1];
        double running = 0.0;
        diff[0] = 1.0f;
        for (int tau = 1; tau <= tauMax; ++tau)
        {
            double sum = 0.0;
            for (int k = 0; k < win; ++k) { const double e = x[k] - x[k + tau]; sum += e * e; }
            running += sum;
            diff[tau] = running > 0.0 ? (float) (sum * tau / running) : 1.0f;
        }
        int best = -1;
        for (int tau = tauMin; tau <= tauMax; ++tau)
            if (diff[tau] < 0.12f)
            {
                while (tau + 1 <= tauMax && diff[tau + 1] < diff[tau]) ++tau;
                best = tau;
                break;
            }
        if (best < 0) return;   // not clearly voiced: learn nothing

        double t = best;
        if (best > tauMin && best < tauMax)
        {
            const double l = diff[best - 1], c = diff[best], r = diff[best + 1], den = l - 2.0 * c + r;
            if (den > 0.0) t += 0.5 * (l - r) / den;
        }
        const double l2 = std::log2 (fsd / t);
        // quick at first, then steady; a single odd frame moves it very little
        const double alpha = frames < 60 ? 1.0 / (frames + 1) : 0.006;
        logHz += alpha * (juce::jlimit (logHz - 1.0, logHz + 1.0, l2) - logHz);
        ++frames;
    }

    static constexpr int size = 1024, win = 256, maxTau = 180;
    double fs = 48000.0, logHz = 6.9;
    float lpCoeff = 0.8f, a1 = 0.0f, a2 = 0.0f;
    float dec[size] {};
    int hopIn = 512, frames = 0;
    uint32_t n = 0, pos = 0;
};

class AiVoice
{
public:
    enum class State { off, loading, ready, failed };

    /** Events for the app: called on the worker thread. */
    std::function<void (const juce::var&)> report;

    AiVoice()
    {
        inFifo.setTotalSize (fifoSize);
        outFifo.setTotalSize (fifoSize);
        inBuf.resize ((size_t) fifoSize);
        outBuf.resize ((size_t) fifoSize);
    }

    ~AiVoice() { stopWorker(); }

    //==========================================================================
    // control thread

    /** Starts (or switches to) a voice. Returns at once; loading happens on the worker. */
    void load (const AiVoiceSettings& s)
    {
        {
            std::lock_guard<std::mutex> lock (settingsLock);
            pending = s;
            hasPending = true;
        }
        state = State::loading;
        startWorker();
    }

    /** File processing only: the voice for openOffline(). */
    void configure (const AiVoiceSettings& s)
    {
        std::lock_guard<std::mutex> lock (settingsLock);
        pending = s;
    }

    void unload()
    {
        stopWorker();
        state = State::off;
    }

    void setPitch (float semitones) noexcept { pitch.store (semitones, std::memory_order_relaxed); }

    /** The voice's own usual pitch (Hz), from Clarus's ready voices. When set (> 0), the key
        follows the speaker by itself: 12 * log2 (voice / speaker), on top of setPitch's
        semitones. 0 = only setPitch (voices you add yourself). */
    void setTargetPitch (float hz) noexcept { targetHz.store (hz, std::memory_order_relaxed); }

    /** The key the voice runs at now (the automatic part plus setPitch), for the app. */
    float currentKey() const noexcept { return keyNow(); }

    /** The device's rate. Called from the chain's prepare (audio setup, not the audio callback). */
    void prepare (double sr)
    {
        sampleRate.store ((int) std::lround (sr));
        primed = false;
        speaker.prepare (sr);
        sinceKey = 0;
        keyEvery = (int) std::lround (sr * 0.5);
    }

    State getState() const noexcept { return state.load(); }

    /** For file processing (clarus_engine --process): convert in the calling thread, so a file
        is converted fully instead of racing a worker. Call before load(). */
    void setOffline (bool on) noexcept { offline = on; }

    //==========================================================================
    // audio thread

    inline float process (float x) noexcept
    {
        followSpeaker (x);
        if (state.load (std::memory_order_acquire) != State::ready)
            return x;   // loading or failed: the voice goes out as it is

        if (offline)
            return processOffline (x);

        // input to the worker
        {
            int s1, n1, s2, n2;
            inFifo.prepareToWrite (1, s1, n1, s2, n2);
            if (n1 + n2 > 0)
            {
                inBuf[(size_t) (n1 > 0 ? s1 : s2)] = x;
                inFifo.finishedWrite (1);
            }
            else
                overruns.fetch_add (1, std::memory_order_relaxed);
        }

        // output from the worker, once enough is waiting
        if (! primed.load (std::memory_order_relaxed))
        {
            if (outFifo.getNumReady() < primeSamples.load (std::memory_order_relaxed))
                return 0.0f;
            primed.store (true, std::memory_order_relaxed);
        }

        int s1, n1, s2, n2;
        outFifo.prepareToRead (1, s1, n1, s2, n2);
        if (n1 + n2 == 0)
        {
            primed.store (false, std::memory_order_relaxed);   // fell behind: wait for a cushion again instead of crackling
            underruns.fetch_add (1, std::memory_order_relaxed);
            return 0.0f;
        }
        const float y = outBuf[(size_t) (n1 > 0 ? s1 : s2)];
        outFifo.finishedRead (1);
        return y;
    }

    /** Chunks that took longer to convert than they last, and times the sound ran dry,
        since the last call. Not the audio thread. */
    int readSlowChunks()  { return slowChunks.exchange (0); }
    int readUnderruns()   { return underruns.exchange (0); }

private:
    static constexpr int fifoSize = 192000 * 2;   // 2 s at the highest rate

    //==========================================================================
    void startWorker()
    {
        if (worker.joinable())
            return;   // the running worker picks up the new settings
        quit = false;
        worker = std::thread ([this] { run(); });
    }

    void stopWorker()
    {
        quit = true;
        if (worker.joinable())
            worker.join();
    }

    void run()
    {
        rvcn_stream* stream = nullptr;
        auto& lib = RvcLibrary::get();
        float lastPitch = 1000.0f;
        int lastRate = 0;
        double chunkSec = 0.12;
        std::vector<float> in, out;

        while (! quit.load())
        {
            AiVoiceSettings s;
            bool fresh = false;
            {
                std::lock_guard<std::mutex> lock (settingsLock);
                if (hasPending) { s = pending; hasPending = false; fresh = true; }
            }

            if (fresh)
            {
                state = State::loading;
                std::this_thread::sleep_for (std::chrono::milliseconds (30));   // let the audio thread see "loading"
                if (stream != nullptr) { lib.destroy (stream); stream = nullptr; }
                inFifo.reset();
                outFifo.reset();
                primed = false;
                stream = open (s, lastRate);
                lastPitch = 1000.0f;
                chunkSec = s.chunkSec;
                state = stream != nullptr ? State::ready : State::failed;
                continue;
            }

            if (stream == nullptr)
            {
                std::this_thread::sleep_for (std::chrono::milliseconds (20));
                continue;
            }

            const int rate = sampleRate.load();
            if (rate != lastRate && rate > 0)
            {
                state = State::loading;
                std::this_thread::sleep_for (std::chrono::milliseconds (30));
                lib.setRates (stream, rate, rate);
                inFifo.reset();
                outFifo.reset();
                primed = false;
                lastRate = rate;
                primeSamples = primeFor (stream);
                state = State::ready;
            }

            const float p = keyNow();
            if (p != lastPitch)
            {
                lib.setPitch (stream, p);
                lastPitch = p;
            }

            const int ready = inFifo.getNumReady();
            if (ready < chunkIn)
            {
                std::this_thread::sleep_for (std::chrono::milliseconds (2));
                continue;
            }

            in.resize ((size_t) ready);
            readFifo (inFifo, inBuf, in.data(), ready);

            const int32_t bound = lib.outputBound (stream, ready);
            out.resize ((size_t) juce::jmax (1, bound));
            int32_t made = 0;
            const auto t0 = std::chrono::steady_clock::now();
            const int rc = lib.process (stream, in.data(), ready, out.data(), (int32_t) out.size(), &made);
            const double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count();

            if (rc != RVCN_OK)
            {
                tell ("error", "The AI voice stopped: " + lib.error());
                lib.reset (stream);
                continue;
            }

            if (ms > chunkSec * 1000.0 * (double) juce::jmax (1, ready / juce::jmax (1, chunkIn)))
                slowChunks.fetch_add (1, std::memory_order_relaxed);

            writeFifo (outFifo, outBuf, out.data(), made);
        }

        if (stream != nullptr)
            lib.destroy (stream);
    }

    /** Creates the stream: the graphics card first when allowed, then the CPU. */
    rvcn_stream* open (const AiVoiceSettings& s, int& lastRate)
    {
        auto& lib = RvcLibrary::get();
        if (! lib.load())
        {
            tell ("error", "AI voices can't start: " + lib.getProblem());
            return nullptr;
        }

        const int rate = juce::jmax (8000, sampleRate.load());
        const auto voice = s.voice.toStdString(), hubert = s.hubert.toStdString(),
                   rmvpe = s.rmvpe.toStdString(), index = s.index.toStdString();

        std::vector<int> backends;
        if (s.device != 2) backends.push_back (RVCN_BACKEND_DIRECTML);
        if (s.device != 1) backends.push_back (RVCN_BACKEND_CPU);

        juce::String why;
        for (int backend : backends)
        {
            char reason[512] = {};
            if (! lib.backendStatus (backend, reason, sizeof reason))
            {
                why << (backend == RVCN_BACKEND_CPU ? "CPU: " : "Graphics card: ") << reason << ". ";
                continue;
            }

            rvcn_stream_config c;
            lib.configInit (&c);
            c.backend = backend;
            c.synth_path = voice.c_str();
            c.hubert_path = hubert.c_str();
            c.rmvpe_path = rmvpe.c_str();
            c.index_path = index.empty() ? nullptr : index.c_str();
            c.index_ratio = index.empty() ? 0.0f : 0.5f;
            c.in_sample_rate = rate;
            c.out_sample_rate = rate;
            c.chunk_sec = std::round (juce::jlimit (0.04, 0.5, s.chunkSec) * 100.0) / 100.0;
            c.context_sec = 0.4;
            // the CPU backend's threads: half the PC's (6 on a 12-thread Ryzen 5), all of them on a small PC
            const int hw = juce::jmax (2, (int) std::thread::hardware_concurrency());
            c.threads = juce::jlimit (2, 8, hw <= 4 ? hw : hw / 2);

            tell ("loading", backend == RVCN_BACKEND_CPU ? "cpu" : "gpu");
            rvcn_stream* st = nullptr;
            if (lib.create (&c, &st) == RVCN_OK && st != nullptr)
            {
                rvcn_stream_info info {};
                lib.getInfo (st, &info);
                chunkIn = juce::jmax (1, (int) info.chunk_in_samples);
                primeSamples = primeFor (st);
                lastRate = rate;

                auto e = event ("ready");
                auto* o = e.getDynamicObject();
                o->setProperty ("device", backend == RVCN_BACKEND_CPU ? "cpu" : "gpu");
                o->setProperty ("modelRate", info.model_sample_rate);
                o->setProperty ("hasPitch", info.has_f0 != 0);
                // what the listener waits: one chunk to fill, the cushion (a chunk + 40 ms), the engine's own delay
                o->setProperty ("delayMs", juce::roundToInt ((c.chunk_sec * 2.0 + 0.04 + info.latency_sec) * 1000.0));
                o->setProperty ("buildMs", juce::roundToInt (info.build_ms));
                o->setProperty ("detail", juce::String (juce::CharPointer_UTF8 (info.description)));
                if (report) report (e);
                return st;
            }

            why << (backend == RVCN_BACKEND_CPU ? "CPU: " : "Graphics card: ") << lib.error() << ". ";
        }

        tell ("error", "The AI voice couldn't start. " + why.trim());
        return nullptr;
    }

    /** What waits before output starts: one converted chunk (covers the time the next one takes)
        plus 40 ms, so small differences in how long a chunk takes don't empty the queue. */
    int primeFor (rvcn_stream* st)
    {
        rvcn_stream_info info {};
        RvcLibrary::get().getInfo (st, &info);
        return juce::jmax (1, (int) info.chunk_out_samples + (int) info.out_sample_rate * 4 / 100);
    }

    void tell (const char* what, const juce::String& text)
    {
        auto e = event (what);
        e.getDynamicObject()->setProperty (juce::String (what) == "loading" ? "device" : "message", text);
        if (report) report (e);
    }

    static juce::var event (const char* state)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("event", "aivoice");
        o->setProperty ("state", state);
        return juce::var (o);
    }

    static void readFifo (juce::AbstractFifo& f, const std::vector<float>& buf, float* dst, int n)
    {
        int s1, n1, s2, n2;
        f.prepareToRead (n, s1, n1, s2, n2);
        std::copy (buf.data() + s1, buf.data() + s1 + n1, dst);
        std::copy (buf.data() + s2, buf.data() + s2 + n2, dst + n1);
        f.finishedRead (n1 + n2);
    }

    static void writeFifo (juce::AbstractFifo& f, std::vector<float>& buf, const float* src, int n)
    {
        int s1, n1, s2, n2;
        f.prepareToWrite (n, s1, n1, s2, n2);
        std::copy (src, src + n1, buf.data() + s1);
        std::copy (src + n1, src + n1 + n2, buf.data() + s2);
        f.finishedWrite (n1 + n2);
    }

    //==========================================================================
    // file processing: the same chunks, converted in line
    float processOffline (float x) noexcept
    {
        offIn.push_back (x);
        if ((int) offIn.size() >= chunkIn)
        {
            auto& lib = RvcLibrary::get();
            const float p = keyNow();
            if (p != offPitch) { lib.setPitch (offStream(), p); offPitch = p; }
            std::vector<float> out ((size_t) juce::jmax (1, (int) lib.outputBound (offStream(), (int32_t) offIn.size())));
            int32_t made = 0;
            lib.process (offStream(), offIn.data(), (int32_t) offIn.size(), out.data(), (int32_t) out.size(), &made);
            offOut.insert (offOut.end(), out.begin(), out.begin() + made);
            offIn.clear();
        }
        if (offRead < offOut.size())
            return offOut[offRead++];
        return 0.0f;
    }

    rvcn_stream* offStream()
    {
        if (offlineStream == nullptr)
        {
            AiVoiceSettings s;
            { std::lock_guard<std::mutex> lock (settingsLock); s = pending; }
            int rate = 0;
            offlineStream = open (s, rate);
        }
        return offlineStream;
    }

public:
    /** File processing: opens the voice now, in this thread. */
    bool openOffline()
    {
        offline = true;
        if (offStream() == nullptr)
            return false;
        state = State::ready;
        return true;
    }

private:
    float keyNow() const noexcept
    {
        return juce::jlimit (-24.0f, 24.0f, pitch.load (std::memory_order_relaxed) + autoKey.load (std::memory_order_relaxed));
    }

    /** Audio thread: learns the speaker's pitch and, twice a second, moves the automatic key
        when it is a whole semitone off. Rounded to semitones, so the key doesn't wander. */
    inline void followSpeaker (float x) noexcept
    {
        speaker.push (x);
        if (++sinceKey < keyEvery) return;
        sinceKey = 0;
        const float target = targetHz.load (std::memory_order_relaxed);
        if (target <= 0.0f) { autoKey.store (0.0f, std::memory_order_relaxed); return; }
        if (speaker.heard() < 25) return;   // not enough talking yet
        const float want = (float) juce::jlimit (-24.0, 24.0, std::round (12.0 * std::log2 (target / speaker.hz())));
        if (std::abs (want - autoKey.load (std::memory_order_relaxed)) >= 1.0f)
            autoKey.store (want, std::memory_order_relaxed);
    }

    SpeakerPitch speaker;
    int sinceKey = 0, keyEvery = 24000;
    std::atomic<float> targetHz { 0.0f }, autoKey { 0.0f };

    std::atomic<State> state { State::off };
    std::atomic<float> pitch { 0.0f };
    std::atomic<int> sampleRate { 48000 };
    std::atomic<int> primeSamples { 4800 };
    std::atomic<int> slowChunks { 0 }, underruns { 0 }, overruns { 0 };
    std::atomic<bool> quit { false };
    int chunkIn = 5760;
    std::atomic<bool> primed { false };   // the audio thread's; the worker clears it while the state is not ready
    bool offline = false;

    juce::AbstractFifo inFifo { fifoSize }, outFifo { fifoSize };
    std::vector<float> inBuf, outBuf;

    std::mutex settingsLock;
    AiVoiceSettings pending;
    bool hasPending = false;
    std::thread worker;

    std::vector<float> offIn, offOut;
    size_t offRead = 0;
    float offPitch = 0.0f;
    rvcn_stream* offlineStream = nullptr;
};

} // namespace clarus
