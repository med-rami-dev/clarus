// Live captions: hear a program (Discord, the game...), cut its sound into
// phrases with Silero VAD and write each phrase down with whisper.cpp.
// Translation happens in the app (Rust), which gets {"event":"caption"...}.
#pragma once
#include <juce_core/juce_core.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "whisper.h"
#include <atomic>
#include <cmath>
#include <map>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>
#include <cstdio>
#include <cstring>
#if JUCE_WINDOWS
 #include "../Source/AppAudio.h"
 #include <tlhelp32.h>
#endif

namespace captions {

// whisper.cpp writes 4 lines for every 32 ms VAD step and one per transcription,
// which buried everything else in clarus.log (about 2100 lines in 2 minutes).
// Those are dropped; warnings, errors and model loading still go through.
inline void quietWhisperLog(ggml_log_level level, const char* text, void*)
{
    if (text == nullptr) return;
    if (level <= GGML_LOG_LEVEL_INFO
        && (std::strncmp(text, "whisper_vad_detect_speech", 25) == 0
            || std::strncmp(text, "whisper_full_with_state: auto-detected", 38) == 0))
        return;
    std::fputs(text, stderr);
}


using Emit = std::function<void(const juce::var&)>;

inline juce::var obj(std::initializer_list<std::pair<const char*, juce::var>> kv)
{
    auto* o = new juce::DynamicObject();
    for (auto& p : kv) o->setProperty(p.first, p.second);
    return juce::var(o);
}

//==============================================================================
// Where the sound comes from. Delivers 16 kHz mono float blocks to a callback.
class Source
{
public:
    using Sink = std::function<void(const float*, int)>;
    virtual ~Source() = default;
    virtual bool start(Sink sink, juce::String& err) = 0;
    virtual void stop() = 0;
};

// A sound file, played in real time (or as fast as possible for tests).
class FileSource : public Source
{
public:
    FileSource(juce::File f, bool realtime) : file(f), rt(realtime) {}
    ~FileSource() override { stop(); }
    bool start(Sink sink, juce::String& err) override
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(file));
        if (!r) { err = "cannot read " + file.getFullPathName(); return false; }
        juce::AudioBuffer<float> b((int)r->numChannels, (int)r->lengthInSamples);
        r->read(&b, 0, (int)r->lengthInSamples, 0, true, true);
        // mono + resample to 16 kHz
        std::vector<float> mono((size_t)b.getNumSamples());
        for (int c = 0; c < b.getNumChannels(); ++c)
            for (int i = 0; i < b.getNumSamples(); ++i) mono[(size_t)i] += b.getSample(c, i) / (float)b.getNumChannels();
        const double ratio = r->sampleRate / 16000.0;
        pcm.resize((size_t)(mono.size() / ratio));
        juce::LagrangeInterpolator li;
        li.process(ratio, mono.data(), pcm.data(), (int)pcm.size());
        stopFlag = false;
        th = std::thread([this, sink] {
            const int blk = 512;
            auto t0 = std::chrono::steady_clock::now();
            for (size_t i = 0; i + blk <= pcm.size() && !stopFlag; i += blk) {
                sink(pcm.data() + i, blk);
                if (rt) std::this_thread::sleep_until(t0 + std::chrono::microseconds((long long)((i + blk) * 1e6 / 16000)));
            }
            // a little silence so the last phrase ends
            std::vector<float> z(blk, 0.0f);
            for (int k = 0; k < 40 && !stopFlag; ++k) { sink(z.data(), blk); if (rt) std::this_thread::sleep_for(std::chrono::milliseconds(32)); }
            finished = true;
        });
        return true;
    }
    void stop() override { stopFlag = true; if (th.joinable()) th.join(); }
    std::atomic<bool> finished { false };
private:
    juce::File file; bool rt; std::vector<float> pcm;
    std::atomic<bool> stopFlag { false }; std::thread th;
};

#if JUCE_WINDOWS
// The sound of one or more programs (and their child processes), straight
// from Windows (process loopback), asked for as 16 kHz mono.
// The processes of a program by its file name ("Discord.exe"). Only the top ones:
// capture follows each one's children (process tree), so a child is never added twice.
// The app list names programs without ".exe" ("brave", "Discord"), older
// settings with it ("Discord.exe"): both match, in any case.
inline juce::String exeKey(const juce::String& name)
{
    auto n = name.trim();
    if (n.endsWithIgnoreCase(".exe")) n = n.dropLastCharacters(4);
    return n.toLowerCase();
}

// The program's first processes (not their children of the same name): capture
// takes each one with its whole process tree, so a browser's or Discord's sound,
// which plays in a child process, is included.
inline juce::Array<int> pidsForExe(const juce::String& exe)
{
    const auto want = exeKey(exe);
    juce::Array<int> all, parents, out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe { sizeof(pe) };
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
        if (exeKey(juce::String(pe.szExeFile)) == want) { all.add((int)pe.th32ProcessID); parents.add((int)pe.th32ParentProcessID); }
    CloseHandle(snap);
    for (int i = 0; i < all.size(); ++i)
        if (!all.contains(parents[i])) out.add(all[i]);
    return out;
}

// The pid of the program that started this one (Clarus starts its helpers).
inline int parentPid()
{
    int out = 0;
    const DWORD me = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe { sizeof(pe) };
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
        if (pe.th32ProcessID == me) { out = (int)pe.th32ParentProcessID; break; }
    CloseHandle(snap);
    return out;
}

// "All sound" in the Listen to list.
inline bool isAllSound(const juce::String& name) { return name.trim().equalsIgnoreCase(":all"); }

// With everything = true there is one pid, Clarus's own, and the capture hears
// all sound on the PC except Clarus and its child programs (its mic engine's
// monitoring and beeps), so nothing has to be picked.
class AppSource : public Source
{
public:
    // names: the picked programs, looked up again every few seconds, so a program
    // that restarts (an update, a game relaunched from its launcher) or opens
    // after captions start is heard too.
    explicit AppSource(juce::Array<int> p, bool everything = false, juce::StringArray names = {})
        : pids(p), all(everything), watchNames(names) {}
    ~AppSource() override { stop(); }
    bool start(Sink s, juce::String& err) override
    {
        if (pids.isEmpty()) { err = "no program chosen"; return false; }
        sink = s; stopFlag = false; opened = 0; tried = 0;
        for (int pid : pids) threads.emplace_back([this, pid] { run(pid); });
        // wait until each capture has opened or failed, so a failure is reported
        // instead of captions saying On while hearing nothing
        {
            std::unique_lock<std::mutex> l(openMx);
            openCv.wait_for(l, std::chrono::seconds(5), [this] { return tried >= pids.size(); });
        }
        if (opened == 0) {
            stop();
            err = all ? "Windows couldn't open the PC's sound for captions. Try turning captions off and on."
                      : "Windows couldn't open that program's sound for captions. Try All sound in Listen to.";
            return false;
        }
        if (!all && !watchNames.isEmpty()) watcher = std::thread([this] { watch(); });
        mixer = std::thread([this] { mixLoop(); });
        return true;
    }
    void stop() override
    {
        stopFlag = true;
        if (mixer.joinable()) mixer.join();
        if (watcher.joinable()) watcher.join();       // only the watcher adds threads
        for (auto& t : threads) if (t.joinable()) t.join();
        threads.clear();
    }
private:
    // Several processes (a browser's tabs, a game and its launcher) play at once:
    // their sound is added together in time, never cut into each other's blocks
    // (that turned speech into noise). Each one is buffered ~0.1 s for even timing.
    void mixLoop()
    {
        std::vector<float> out(512);
        auto next = std::chrono::steady_clock::now();
        while (!stopFlag) {
            next += std::chrono::milliseconds(32);
            std::this_thread::sleep_until(next);
            bool any = false;
            std::fill(out.begin(), out.end(), 0.0f);
            {
                std::lock_guard<std::mutex> l(mix);
                for (auto& kv : fifos) {
                    auto& f = kv.second;
                    if (!f.primed && f.q.size() >= 1600) f.primed = true;
                    if (!f.primed) continue;
                    if (f.q.size() > 16000) f.q.erase(f.q.begin(), f.q.end() - 3200);   // fell behind: catch up
                    const size_t n = juce::jmin((size_t)512, f.q.size());
                    for (size_t i = 0; i < n; ++i) out[i] += f.q[i];
                    f.q.erase(f.q.begin(), f.q.begin() + (long)n);
                    if (f.q.empty()) f.primed = false;
                    any = true;
                }
            }
            if (!any) { next = std::chrono::steady_clock::now(); continue; }   // nothing playing: no clock drift
            for (auto& v : out) v = juce::jlimit(-1.0f, 1.0f, v);
            sink(out.data(), 512);
        }
    }

    void watch()
    {
        while (!stopFlag) {
            for (int i = 0; i < 50 && !stopFlag; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (stopFlag) break;
            for (auto& n : watchNames)
                for (int pid : pidsForExe(n))
                    if (!pids.contains(pid)) { pids.add(pid); threads.emplace_back([this, pid] { run(pid); }); }
        }
    }
    void run(int pid)
    {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IAudioClient* client = clarus::detail::activateProcessLoopback((DWORD)pid, all);
        IAudioCaptureClient* cap = nullptr;
        HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        bool ok = false;
        if (client) {
            WAVEFORMATEX f = {};
            f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 1; f.nSamplesPerSec = 16000;
            f.wBitsPerSample = 16; f.nBlockAlign = 2; f.nAvgBytesPerSec = 32000;
            const DWORD fl = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK
                           | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            ok = SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, fl, 400000, 0, &f, nullptr))
              && SUCCEEDED(client->GetService(__uuidof(IAudioCaptureClient), (void**)&cap))
              && SUCCEEDED(client->SetEventHandle(ev)) && SUCCEEDED(client->Start());
        }
        {
            std::lock_guard<std::mutex> l(openMx);
            if (ok) ++opened;
            ++tried;
        }
        openCv.notify_all();
        std::vector<float> tmp;
        HANDLE proc = all ? nullptr : OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
        while (ok && !stopFlag) {
            WaitForSingleObject(ev, 100);
            if (proc && WaitForSingleObject(proc, 0) == WAIT_OBJECT_0) break;   // the program closed
            UINT32 n = 0;
            while (SUCCEEDED(cap->GetNextPacketSize(&n)) && n > 0) {
                BYTE* d = nullptr; UINT32 got = 0; DWORD flags = 0;
                if (FAILED(cap->GetBuffer(&d, &got, &flags, nullptr, nullptr))) break;
                tmp.resize(got);
                const short* s = (const short*)d;
                for (UINT32 i = 0; i < got; ++i) tmp[i] = (flags & AUDCLNT_BUFFERFLAGS_SILENT) ? 0.0f : s[i] / 32768.0f;
                cap->ReleaseBuffer(got);
                std::lock_guard<std::mutex> l(mix);
                auto& f = fifos[pid];
                f.q.insert(f.q.end(), tmp.begin(), tmp.begin() + got);
            }
        }
        if (proc) CloseHandle(proc);
        if (client) client->Stop();
        clarus::detail::release(cap); clarus::detail::release(client);
        CloseHandle(ev);
        if (SUCCEEDED(com)) CoUninitialize();
    }
    struct Fifo { std::deque<float> q; bool primed = false; };
    juce::Array<int> pids; bool all = false; juce::StringArray watchNames; std::thread watcher, mixer; Sink sink; std::mutex mix;
    std::map<int, Fifo> fifos;
    std::mutex openMx; std::condition_variable openCv; int opened = 0, tried = 0;
    std::atomic<bool> stopFlag { false }; std::vector<std::thread> threads;
};
#endif

//==============================================================================
struct Settings {
    juce::String whisperPath, vadPath, language = "auto";
    juce::StringArray langs;       // with "auto": Whisper picks only between these (empty: any)
    int threads = 4;
    bool useGpu = true, fastEncoder = false;
    bool partials = true;          // show words while the person is still talking
    juce::String terms;            // the user's names and game words, to help Whisper spell them
    float vadThreshold = 0.40f;    // speech starts at this Silero probability...
    float vadHold = 0.22f;         // ...and keeps going while it stays above this
    int endSilenceMs = 380;        // a pause this long ends the line
    int softMaxMs = 4500;          // after this, end the line at the next short dip
    int maxPhraseMs = 7000;        // never longer than this
    int partialEveryMs = 550;      // how often the live words are refreshed (at the most)
};

// Live captions, built so that nothing is lost and words show up quickly:
//  - the audio side never waits for Whisper; it only cuts lines with Silero VAD
//  - while someone talks, the line so far is written down every ~0.5 s and shown
//    live ("partial"), then written down once more when the line ends ("final")
//  - every finished line is written down, in order: none is thrown away when the
//    PC is busy (live updates are skipped instead), and a line that is dropped
//    for any reason is reported with the reason, so the log shows it
class Engine
{
public:
    explicit Engine(Emit e) : emit(std::move(e)) {}
    ~Engine() { stop(); }

    bool start(const Settings& s, std::unique_ptr<Source> src, juce::String& err)
    {
        stop();
        cfg = s;
        auto cp = whisper_context_default_params();
        cp.use_gpu = s.useGpu;
        cp.flash_attn = s.useGpu;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        // tests: ":fake:0.3" stands in for Whisper (takes 0.3 x the line's length)
        fakeRatio = s.whisperPath.startsWith(":fake:") ? s.whisperPath.fromLastOccurrenceOf(":", false, false).getDoubleValue() : -1.0;
        if (fakeRatio < 0) {
            whisper_log_set(quietWhisperLog, nullptr);
            ctx = whisper_init_from_file_with_params(s.whisperPath.toRawUTF8(), cp);
            if (!ctx && s.useGpu) {
                // graphics memory full (a game and TranslateGemma use it too): the CPU instead
                std::fputs("speech model didn't fit on the graphics card; using the CPU\n", stderr);
                cp.use_gpu = false; cp.flash_attn = false; cfg.useGpu = false;
                ctx = whisper_init_from_file_with_params(s.whisperPath.toRawUTF8(), cp);
                if (ctx) emit(obj({ {"event", "captions.slow"}, {"behind", 0},
                                    {"message", "The speech model didn't fit in your graphics card's memory next to the game and the translator, so it runs on the CPU and captions come later. Closing other programs or picking the light translator frees graphics memory."} }));
            }
            if (!ctx) { err = "could not open the speech model"; return false; }
            big = whisper_model_n_audio_layer(ctx) >= 24;      // large / turbo
        }
        if (s.vadPath.isNotEmpty()) {
            auto vp = whisper_vad_default_context_params();
            vp.n_threads = 1; vp.use_gpu = false;
            vad = whisper_vad_init_from_file_with_params(s.vadPath.toRawUTF8(), vp);
            if (!vad) { err = "could not open the voice detector (VAD) model"; if (ctx) whisper_free(ctx); ctx = nullptr; return false; }
        }
        loadMs = juce::Time::getMillisecondCounterHiRes() - t0;
        running = true;
        nextId = 0; liveId = 0; finalsDone = 0; slowWarned = false; lastFinalText.clear();
        lockedLang.clear(); recentLangs.clear(); lockedFinals = 0; langMisses = 0;
        worker = std::thread([this] { work(); });
        source = std::move(src);
        if (!source->start([this](const float* x, int n) { onAudio(x, n); }, err)) { stop(); return false; }
        emit(obj({ {"event", "captions.started"}, {"loadMs", (int)loadMs}, {"partials", cfg.partials} }));
        return true;
    }

    void stop()
    {
        if (source) { source->stop(); source.reset(); }
        running = false;
        cv.notify_all();
        if (worker.joinable()) worker.join();
        if (vad) { whisper_vad_free(vad); vad = nullptr; }
        if (ctx) { whisper_free(ctx); ctx = nullptr; }
        std::lock_guard<std::mutex> g(m);
        finals.clear(); live.clear(); pre.clear(); blk.clear(); inSpeech = false; liveId = 0;
    }

    bool isRunning() const { return running; }
    void setLanguage(const juce::String& l) { std::lock_guard<std::mutex> g(m); cfg.language = l; }

private:
    // ---- audio side: VAD in 512-sample (32 ms) steps; never waits for Whisper ----
    void onAudio(const float* x, int n)
    {
        for (int i = 0; i < n; ++i) {
            blk.push_back(x[i]);
            if ((int)blk.size() == 512) { step(); blk.clear(); }
        }
    }

    float speechProb()
    {
        if (vad) {
            if (whisper_vad_detect_speech_no_reset(vad, blk.data(), 512) && whisper_vad_n_probs(vad) > 0)
                return whisper_vad_probs(vad)[0];
            return 0.0f;
        }
        // no VAD model (tests): a simple loudness gate
        double e = 0; for (float v : blk) e += v * v;
        const double db = 10.0 * std::log10(e / 512.0 + 1e-12);
        return db > -45.0 ? 0.9f : 0.05f;
    }

    void step()
    {
        const float p = speechProb();
        std::lock_guard<std::mutex> g(m);
        if (!inSpeech) {
            pre.insert(pre.end(), blk.begin(), blk.end());           // 400 ms kept before speech starts
            if (pre.size() > 6400) pre.erase(pre.begin(), pre.end() - 6400);
            if (p >= cfg.vadThreshold) {
                inSpeech = true; live = pre; pre.clear(); silentMs = 0; speechMs = 32; dipMs = 0;
                liveId = ++nextId; liveSentLen = 0; startedAt = juce::Time::getMillisecondCounterHiRes();
            }
            return;
        }
        live.insert(live.end(), blk.begin(), blk.end());
        const bool speech = p >= cfg.vadHold;
        if (speech) { silentMs = 0; speechMs += 32; } else silentMs += 32;
        dipMs = p < 0.5f ? dipMs + 32 : 0;
        const int lenMs = (int)(live.size() / 16);
        const bool pause = silentMs >= cfg.endSilenceMs;
        const bool longDip = lenMs >= cfg.softMaxMs && dipMs >= 64;     // a breath between words
        const bool tooLong = lenMs >= cfg.maxPhraseMs;
        if (!(pause || longDip || tooLong)) return;
        if (speechMs >= 200) {
            // keep the line's tail only up to ~150 ms of the pause
            if (pause) { const size_t cut = (size_t)juce::jmax(0, cfg.endSilenceMs - 150) * 16; if (live.size() > cut + 3200) live.resize(live.size() - cut); }
            finals.push_back({ liveId, std::move(live), juce::Time::getMillisecondCounterHiRes() - (pause ? silentMs : 0), startedAt });
            cv.notify_one();
        } else {
            if (speechMs > 0) dropped(liveId, "too short to be speech (" + juce::String(speechMs) + " ms)", "", lenMs);
            // a live line was already on screen: take it down
            if (liveSentLen > 0) emit(obj({ {"event", "caption"}, {"id", liveId}, {"final", true}, {"text", ""}, {"lang", ""} }));
        }
        live.clear();
        if (pause) { inSpeech = false; liveId = 0; if (vad) whisper_vad_reset_state(vad); }
        else { liveId = ++nextId; liveSentLen = 0; speechMs = 0; silentMs = 0; dipMs = 0; startedAt = juce::Time::getMillisecondCounterHiRes(); }
    }

    void dropped(int id, const juce::String& why, const juce::String& text, int audioMs)
    {
        emit(obj({ {"event", "caption.dropped"}, {"id", id}, {"reason", why}, {"text", text}, {"audioMs", audioMs} }));
    }

    // ---- worker: Whisper ----
    struct Job { int id; std::vector<float> pcm; double endedAt, startedAt; };

    struct Result { juce::String text, lang, why; int ms = 0; double sure = 0; };

    Result transcribe(const std::vector<float>& pcm, const juce::String& lang, bool final)
    {
        Result r;
        if (fakeRatio >= 0) {
            const int ms = (int)(pcm.size() / 16 * fakeRatio);
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            r.ms = ms; r.text = "words of " + juce::String((int)(pcm.size() / 16)) + " ms"; r.lang = "en";
            return r;
        }
        auto p = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
        p.n_threads = cfg.threads;
        std::string langStore = lang.toStdString();   // p.language points into this
        p.language = langStore.c_str();
        p.translate = false;
        p.no_context = true;
        p.single_segment = true;
        p.no_timestamps = true;
        p.print_progress = p.print_realtime = p.print_special = p.print_timestamps = false;
        p.suppress_blank = true;
        p.suppress_nst = true;
        p.temperature_inc = 0.0f;               // no slow retries: live captions
        p.max_tokens = 128;
        // The user's names and game words help with spelling. The last line is not
        // passed on any more: Whisper copied it into the next line (or kept writing
        // in its language) when the next line was noisy, which read as made up.
        juce::String prompt = cfg.terms.isNotEmpty() ? cfg.terms.substring(0, 200).trimEnd() + "." : juce::String();
        juce::ignoreUnused(final);
        if (prompt.isNotEmpty()) p.initial_prompt = prompt.toRawUTF8();
        const double sec = pcm.size() / 16000.0;
        // Whisper always works on 30 s of sound; a line is a few seconds, so tell
        // it to look only at that much: several times faster. Large models on a
        // graphics card keep the full window (they invent words when it's cut).
        // Live words on a graphics card get the short window too: they are replaced
        // by the finished line anyway, and the full 30 s window for every refresh
        // kept the card near 100% busy while someone talked, which a game feels.
        if (cfg.fastEncoder || !big || !cfg.useGpu || !final)
            p.audio_ctx = juce::jlimit(256, 1500, ((int)((sec + 1.5) * 50) + 63) / 64 * 64);
        // a little silence after the words helps Whisper finish the last one
        std::vector<float> in(pcm);
        in.resize(in.size() + 3200, 0.0f);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        // "Any language" with a short list of the languages they may speak: Whisper
        // still listens, but picks the likeliest language of that list. Without the
        // list it chose between 99 languages and, on game sound, guessed a different
        // one almost every line (Dutch, Javanese, Latin...), and the words came out as
        // nonsense in that language. One language on the list: no guessing at all.
        if (lang == "auto" && cfg.langs.size() == 1) {
            langStore = cfg.langs[0].toStdString();
            p.language = langStore.c_str();
        } else if (lang == "auto" && cfg.langs.size() > 1) {
            std::vector<float> probs((size_t)whisper_lang_max_id() + 1, 0.0f);
            if (whisper_pcm_to_mel(ctx, in.data(), (int)in.size(), cfg.threads) == 0
                && whisper_lang_auto_detect(ctx, 0, cfg.threads, probs.data()) >= 0) {
                int best = -1;
                for (auto& l : cfg.langs) {
                    const int id = whisper_lang_id(l.toRawUTF8());
                    if (id >= 0 && (best < 0 || probs[(size_t)id] > probs[(size_t)best])) best = id;
                }
                if (best >= 0) { langStore = whisper_lang_str(best); p.language = langStore.c_str(); }
            }
        }
        const int rc = whisper_full(ctx, p, in.data(), (int)in.size());
        r.ms = (int)(juce::Time::getMillisecondCounterHiRes() - t0);
        if (rc != 0) { r.why = "the speech model failed"; return r; }
        float noSpeech = 0.0f;
        double logSum = 0; int logN = 0;
        const whisper_token eot = whisper_token_eot(ctx);
        for (int i = 0; i < whisper_full_n_segments(ctx); ++i) {
            r.text << whisper_full_get_segment_text(ctx, i);
            noSpeech = juce::jmax(noSpeech, whisper_full_get_segment_no_speech_prob(ctx, i));
            for (int j = 0; j < whisper_full_n_tokens(ctx, i); ++j) {
                const auto td = whisper_full_get_token_data(ctx, i, j);
                if (td.id < eot) { logSum += td.plog; ++logN; }
            }
        }
        r.text = r.text.trim();
        const double avgLog = logN ? logSum / logN : -5.0;
        const int langId = whisper_full_lang_id(ctx);
        r.lang = langStore != "auto" ? juce::String(langStore) : langId >= 0 ? juce::String(whisper_lang_str(langId)) : juce::String();
        // Game sound under a voice makes Whisper's "no speech" number high even when
        // it wrote the words down clearly. Like Whisper itself, a line is dropped as
        // not speech only when it is also unsure of the words, or almost certain.
        if (r.text.isEmpty()) r.why = "the speech model heard no words";
        else if ((noSpeech > 0.6f && avgLog < -1.0) || noSpeech > 0.97f)
            r.why = "the speech model thinks it's not speech (" + juce::String(noSpeech, 2) + ", sure of the words " + juce::String(std::exp(avgLog) * 100.0, 0) + "%)";
        else if (isHallucination(r.text)) r.why = "a phrase Whisper invents on noise or music";
        else if (isRepeating(r.text)) r.why = "the same words over and over (Whisper stuck on noise)";
        r.sure = avgLog;
        return r;
    }

    // "They speak: auto" makes Whisper work out the language for every line, which
    // runs its encoder twice (half the speed on a CPU) and now and then guesses a
    // wrong language for a short or noisy line ("nn" for English). On the CPU, once
    // 3 lines in a row come out in the same language, that language is used
    // directly; every 3rd line still asks Whisper, and a different answer ends it.
    juce::String languageFor(const juce::String& wanted, bool final)
    {
        if (wanted != "auto" || lockedLang.isEmpty() || cfg.useGpu) return wanted;
        if (final && ++lockedFinals % 3 == 0) return "auto";   // a check now and then
        return lockedLang;
    }

    void noteLanguage(const juce::String& asked, const juce::String& got)
    {
        if (got.isEmpty()) return;
        if (asked != "auto") return;                 // told, not found out
        recentLangs.add(got);
        while (recentLangs.size() > 3) recentLangs.remove(0);
        const bool same = recentLangs.size() == 3 && recentLangs[0] == got && recentLangs[1] == got;
        if (lockedLang.isEmpty()) {
            if (same && !unreliable(got)) { lockedLang = got; lockedFinals = 0; }
        } else if (got != lockedLang) {
            lockedLang.clear(); langMisses = 0; recentLangs.clearQuick(); recentLangs.add(got);
        }
    }

    // Whisper's usual wrong guesses for a short or noisy line ("nn" for English):
    // never used for the whole conversation
    static bool unreliable(const juce::String& l)
    {
        static const char* odd[] = { "nn", "no", "cy", "la", "haw", "jw", "sn", "yo", "ln", "mi", "br", "gl", "eu", "tl", "ms", "si", "lb" };
        for (auto* o : odd) if (l == o) return true;
        return false;
    }

    void work()
    {
        double lastPartialAt = 0; int partialCost = 0; int lastPartialId = 0;
        double partialsPausedUntil = 0;
        while (true) {
            Job job; bool isFinal = false; juce::String lang;
            {
                std::unique_lock<std::mutex> l(m);
                // live words use at most a third of the speech model's time on a
                // graphics card (a game shares it) and half on the CPU
                const int waitMs = juce::jmax(cfg.partialEveryMs, partialCost * (cfg.useGpu ? 3 : 2));
                cv.wait_for(l, std::chrono::milliseconds(60), [this] { return !running || !finals.empty(); });
                if (!running) return;
                lang = cfg.language;
                if (!finals.empty()) {
                    job = std::move(finals.front()); finals.pop_front(); isFinal = true;
                    if (finals.size() >= 2 && !slowWarned) {
                        slowWarned = true;
                        emit(obj({ {"event", "captions.slow"}, {"behind", (int)finals.size()},
                                   {"message", "Captions are falling behind on this PC. A smaller speech model or the graphics card makes them faster."} }));
                    }
                } else if (cfg.partials && liveId != 0 && live.size() >= 12000
                           && juce::Time::getMillisecondCounterHiRes() >= partialsPausedUntil
                           && live.size() >= liveSentLen + 5600
                           && juce::Time::getMillisecondCounterHiRes() - lastPartialAt >= waitMs) {
                    job = { liveId, live, 0, startedAt };      // a copy of the line so far
                    liveSentLen = live.size();
                } else continue;
            }
            const double pickedAt = juce::Time::getMillisecondCounterHiRes();
            const auto asked = languageFor(lang, isFinal);
            auto r = transcribe(job.pcm, asked, isFinal);
            // Told the language and unsure of the words: they may have switched
            // language, and Whisper then writes nonsense in the old one. A finished
            // line is written down again with the language worked out.
            if (isFinal && asked != "auto" && lang == "auto" && (r.why.isNotEmpty() || r.sure < -0.9)) {
                auto again = transcribe(job.pcm, "auto", isFinal);
                again.ms += r.ms;
                r = again;
                lockedLang.clear(); recentLangs.clearQuick();
                if (r.lang.isNotEmpty()) recentLangs.add(r.lang);
            }
            else if (isFinal && r.why.isEmpty()) noteLanguage(asked, r.lang);
            if (asked != "auto" && lang == "auto" && r.lang.isEmpty()) r.lang = asked;
            const int audioMs = (int)(job.pcm.size() / 16);
            const double now = juce::Time::getMillisecondCounterHiRes();
            if (!isFinal) {
                lastPartialAt = now; partialCost = r.ms; lastPartialId = job.id;
                // Live words that take over 1.2 s hold up the finished line behind
                // them (the CPU is busy with a game, say): they pause for 15 s.
                if (r.ms > 1200) partialsPausedUntil = now + 15000;
                if (r.why.isEmpty())
                    emit(obj({ {"event", "caption"}, {"id", job.id}, {"final", false}, {"text", r.text}, {"lang", r.lang},
                               {"audioMs", audioMs}, {"asrMs", r.ms} }));
                continue;
            }
            ++finalsDone;
            if (r.why.isNotEmpty()) {
                dropped(job.id, r.why, r.text, audioMs);
                // a live line already on screen for it must go away
                if (lastPartialId == job.id) emit(obj({ {"event", "caption"}, {"id", job.id}, {"final", true}, {"text", ""}, {"lang", ""} }));
                continue;
            }
            lastFinalText = r.text;
            emit(obj({ {"event", "caption"}, {"id", job.id}, {"final", true}, {"text", r.text}, {"lang", r.lang},
                       {"audioMs", audioMs}, {"asrMs", r.ms}, {"waitMs", (int)(pickedAt - job.endedAt)}, {"delayMs", (int)(now - job.endedAt)},
                       {"sinceStartMs", (int)(now - job.startedAt)}, {"behind", (int)finals.size()} }));
        }
    }

    static bool isHallucination(const juce::String& t)
    {
        // Whisper's well-known inventions on silence and music
        static const char* bad[] = { "thank you.", "thanks for watching", "thank you for watching", "subtitles by",
                                     "[music]", "(music)", "[blank_audio]", "you", "♪", "...", "sous-titrage",
                                     "please subscribe", "ترجمة", "اشترك",
                                     "thank you so much for watching", "see you in the next video", "like and subscribe",
                                     "amara.org", "untertitel", "vielen dank fürs zuschauen", "bis zum nächsten mal",
                                     "copyright", "www.", ".com", "sottotitoli", "napisy", "subtítulos",
                                     "продолжение следует", "субтитры", "редактор субтитров", "спасибо за просмотр",
                                     "شكرا للمشاهدة", "شكراً للمشاهدة", "لا تنسوا الاشتراك", "ご視聴ありがとう", "구독" };
        const auto low = t.toLowerCase().trim();
        for (auto* b : bad) if (low == b || (juce::String(b).length() > 6 && low.contains(b))) return true;
        return false;
    }

    // "go go go go go go" from game sound: the same word or two again and again
    static bool isRepeating(const juce::String& t)
    {
        juce::StringArray w;
        w.addTokens(t.toLowerCase().removeCharacters(".,!?;:\"'"), " ", "");
        w.removeEmptyStrings();
        if (w.size() < 8) return false;
        juce::StringArray u(w);
        u.removeDuplicates(false);
        return u.size() * 4 < w.size();
    }

    Emit emit;
    Settings cfg;
    whisper_context* ctx = nullptr;
    whisper_vad_context* vad = nullptr;
    bool big = false;
    double fakeRatio = -1.0;
    std::unique_ptr<Source> source;
    std::vector<float> blk, pre, live;
    size_t liveSentLen = 0;
    bool inSpeech = false, slowWarned = false;
    int silentMs = 0, speechMs = 0, dipMs = 0, nextId = 0, liveId = 0, finalsDone = 0;
    double loadMs = 0, startedAt = 0;
    juce::String lastFinalText;
    juce::String lockedLang;          // see languageFor
    juce::StringArray recentLangs;
    int lockedFinals = 0, langMisses = 0;
    std::deque<Job> finals;
    std::mutex m;
    std::condition_variable cv;
    std::atomic<bool> running { false };
    std::thread worker;
};

} // namespace captions
