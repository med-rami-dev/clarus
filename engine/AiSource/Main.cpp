// clarus_ai: the AI helper next to clarus_engine.
//
// The app (Rust) starts it and talks JSON lines over stdin/stdout, like the
// engine. It does three things, each only when switched on:
//   - live captions: a program's sound -> Silero VAD -> whisper.cpp (Captions.h)
//   - the "Clarus" wake word on your mic (WakeWord.h)
//   - the short command after it, with Vosk and a fixed list (Vosk.h)
// It also reports the PC's hardware (HwInfo.h) so the app can suggest models.
//
// Your mic reaches it from the engine over a local TCP link (127.0.0.1 only):
// the engine sends 16 kHz mono float32, and gets back text lines:
//   "mute" / "unmute"   hold your virtual mic while a command is spoken
//   "erase <ms>"        blank the last <ms> of the (delayed) mic, to hide "Clarus"
//
// Commands in:  hw, wake.start, wake.stop, wake.listen, wake.enroll, wake.forget, wake.file,
//               captions.start, captions.stop, captions.lang, quit
// Events out:   ready {port}, hw, wake.ready, wake.error, wake {score},
//               command {id, phrase, heard, test}, command.fail {heard, test},
//               command.cancel (nothing from the list: no beep), command.end,
//               enroll.started, enroll.take {ok, n, of}, enroll.done, enroll.error, captions.started, caption, captions.error, captions.stopped

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include "WakeWord.h"
#include "Vosk.h"
#include "HwInfo.h"
#include "Captions.h"

#include <atomic>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

using namespace juce;
using captions::obj;

namespace {

std::mutex outLock;
void emit(const var& v)
{
    const auto s = JSON::toString(v, true);
    std::lock_guard<std::mutex> g(outLock);
    std::cout << s.toRawUTF8() << '\n' << std::flush;
}

//==============================================================================
// Matching what Vosk heard against the command list.
// Letters in any script count (Arabic, French accents); punctuation and spaces split
// words. Arabic spelling variants are folded together (alef forms, ta marbuta,
// alef maqsura) and its short-vowel marks dropped, so "أغلق" matches "اغلق".
static bool isWordChar(juce_wchar c)
{
    if (c < 0x80) return CharacterFunctions::isLetterOrDigit(c);
    if (c == 0x060C || c == 0x061B || c == 0x061F || c == 0x066A || c == 0x06D4) return false; // Arabic punctuation
    if (c >= 0x2000 && c <= 0x206F) return false;                                             // general punctuation
    if (c == 0x00AB || c == 0x00BB || c == 0x00A0 || c == 0x00BF || c == 0x00A1) return false;
    return true;
}

String normalise(const String& s)
{
    String o;
    for (auto c : s.toLowerCase()) {
        if (c >= 0x064B && c <= 0x0652) continue;          // Arabic short-vowel marks
        if (c == 0x0640) continue;                          // tatweel
        if (c == 0x0623 || c == 0x0625 || c == 0x0622) c = 0x0627; // alef forms
        if (c == 0x0629) c = 0x0647;                        // ta marbuta -> ha
        if (c == 0x0649) c = 0x064A;                        // alef maqsura -> ya
        o << (isWordChar(c) ? c : juce_wchar(' '));
    }
    StringArray w; w.addTokens(o, " ", ""); w.removeEmptyStrings();
    for (auto* filler : { "clarus", "unk", "the", "please", "stp", "plait", "plaît", "كلاروس", "من", "فضلك" })
        w.removeString(String(CharPointer_UTF8(filler)));
    return w.joinIntoString(" ");
}

int lev(const String& a, const String& b)
{
    const int n = a.length(), m = b.length();
    std::vector<int> p((size_t)m + 1), q((size_t)m + 1);
    for (int j = 0; j <= m; ++j) p[(size_t)j] = j;
    for (int i = 1; i <= n; ++i) {
        q[0] = i;
        for (int j = 1; j <= m; ++j)
            q[(size_t)j] = jmin(p[(size_t)j] + 1, q[(size_t)j - 1] + 1, p[(size_t)j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1));
        std::swap(p, q);
    }
    return p[(size_t)m];
}

struct Phrase { String id, text; };

// Returns the best phrase, or nullptr. Whole-word containment wins (longest
// first, so "music up" doesn't lose to "music"); otherwise a close spelling.
const Phrase* match(const std::vector<Phrase>& list, const String& heardRaw, float& scoreOut)
{
    const auto heard = normalise(heardRaw);
    scoreOut = 0;
    if (heard.isEmpty()) return nullptr;
    const Phrase* best = nullptr;
    const String padded = " " + heard + " ";
    for (auto& p : list)
        if (padded.contains(" " + p.text + " ") && (!best || p.text.length() > best->text.length())) best = &p;
    if (best) { scoreOut = 1; return best; }
    float bs = 0;
    for (auto& p : list) {
        const float s = 1.0f - (float)lev(heard, p.text) / (float)jmax(heard.length(), p.text.length());
        if (s > bs) { bs = s; best = &p; }
    }
    scoreOut = bs;
    return bs >= 0.72f ? best : nullptr;
}

//==============================================================================
// The wake word + command listener. Runs on whichever thread delivers mic audio.
class Commands
{
public:
    using Send = std::function<void(const String&)>;    // to the engine link

    bool start(const var& c, String& err)
    {
        // The Vosk model can take seconds to load (the Arabic one much longer). It is
        // loaded without holding the lock, so the mic link keeps reading the engine's
        // sound meanwhile and nothing backs up.
        std::string e;
        std::vector<Phrase> newPhrases;
        var grm = Array<var>();
        if (auto* a = c["commands"].getArray())
            for (auto& cmd : *a)
                if (auto* ps = cmd["phrases"].getArray())
                    for (auto& p : *ps) {
                        const auto t = normalise(p.toString());
                        if (t.isEmpty()) continue;
                        newPhrases.push_back({ cmd["id"].toString(), t });
                    }
        void* newModel = nullptr; void* newRec = nullptr;
        const bool wakeOnly = c["voskModel"].toString().isEmpty();    // testing
        {
            std::lock_guard<std::mutex> g(m);
            // stop listening first; give the mic back if a command was being heard
            if (state == Listening && !isTest && hide && send) send("unmute");
            state = Idle; cooldown = 0; enabled = false;
        }
        if (!wakeOnly) {
            if (!vosk::api().load(c["voskLib"].toString().toStdString(), e)) { err = e; return false; }
            newModel = vosk::api().model_new(c["voskModel"].toString().toRawUTF8());
            if (!newModel) { err = "could not open the command language model"; return false; }
            // Small Vosk models use the list as a grammar (more accurate, fewer
            // mistakes); big ones ignore it and the matcher above does the work.
            // A phrase with a word the model doesn't know (the small English model
            // has no "unmute") would reach the grammar with that word dropped, so
            // "unmute me" turns into "me". Such phrases stay out of the grammar;
            // the matcher still knows them for models without a grammar.
            var unknown = Array<var>();     // reported so the app can say which words won't be heard
            for (auto& p : newPhrases) {
                bool known = true;
                if (vosk::api().find_word)
                    for (auto& w : StringArray::fromTokens(p.text, " ", ""))
                        if (w.isNotEmpty() && vosk::api().find_word(newModel, w.toRawUTF8()) < 0) {
                            known = false;
                            unknown.append(obj({ {"id", p.id}, {"phrase", p.text}, {"word", w} }));
                            break;
                        }
                if (known && !grm.getArray()->contains(var(p.text))) grm.append(p.text);
            }
            grm.append("[unk]");
            emit(obj({ {"event", "wake.unknown"}, {"phrases", unknown} }));
            newRec = vosk::api().rec_new_grm(newModel, 16000.0f, JSON::toString(grm, true).toRawUTF8());
            if (!newRec) { vosk::api().model_free(newModel); err = "could not start the command recogniser"; return false; }
        }
        void* oldModel = nullptr; void* oldRec = nullptr;
        {
            std::lock_guard<std::mutex> g(m);
            if (!det.load(c["base"].toString().toStdString(), c["head"].toString().toStdString(), e)) {
                err = e;
                if (newRec) vosk::api().rec_free(newRec);
                if (newModel) vosk::api().model_free(newModel);
                return false;
            }
            threshold = (float)(double)c.getProperty("threshold", 0.5);
            minSimilarity = (float)(double)c.getProperty("match", 0.6);
            profilePath = c["profile"].toString();
            loadProfile();
            hide = (bool)c.getProperty("hide", true);
            eraseMs = (hide && (bool)c.getProperty("hideWord", false)) ? 900 : 0;
            maxListenMs = (int)c.getProperty("listenMs", 3500);
            phrases = std::move(newPhrases);
            oldRec = rec; oldModel = model;
            rec = newRec; model = newModel;
            state = Idle; cooldown = 0; enabled = true;
        }
        if (oldRec) vosk::api().rec_free(oldRec);
        if (oldModel) vosk::api().model_free(oldModel);
        return true;
    }

    void stop() { std::lock_guard<std::mutex> g(m); enabled = false; if (state == Listening) finish(""); state = Idle; }

    // "Teach Clarus your voice": the next `takes` times you say "Clarus", keep
    // the moment it sounded most like the word. Saved to the profile file.
    void enroll(int takes)
    {
        std::lock_guard<std::mutex> g(m);
        if (!enabled) { emit(obj({ {"event", "enroll.error"}, {"message", "voice commands are off"} })); return; }
        if (state == Listening) finish("");
        enrollTakes.clear(); enrollWanted = jlimit(1, 8, takes);
        segMax = 0; segVoice = 0; segSilent = 0; state = Enrolling;
        emit(obj({ {"event", "enroll.started"}, {"of", enrollWanted} }));
    }
    void forgetVoice()
    {
        std::lock_guard<std::mutex> g(m);
        det.setTemplates({});
        if (profilePath.isNotEmpty()) File(profilePath).deleteFile();
    }

    // The Test button: listen for one command now, without the wake word.
    void listenNow() { std::lock_guard<std::mutex> g(m); if (enabled && state == Idle) begin(true, 0); }

    void setSend(Send s) { std::lock_guard<std::mutex> g(m); send = std::move(s); }

    void feed(const float* x, int n)
    {
        std::lock_guard<std::mutex> g(m);
        if (!enabled) return;
        for (int i = 0; i < n; ++i) {
            ring[(size_t)ringPos] = x[i]; ringPos = (ringPos + 1) % (int)ring.size();
            lvlSum += x[i] * x[i]; ++fed;
            if (++lvlN == ww::Detector::kChunk) {
                lastDb = 10.0f * std::log10(lvlSum / (float)lvlN + 1e-12f); lvlSum = 0; lvlN = 0;
                // the room's background level, so "quiet" means quiet for this mic: falls
                // quickly to quieter moments, rises slowly (speech doesn't lift it)
                if (state == Idle) noiseDb = lastDb < noiseDb ? 0.7f * noiseDb + 0.3f * lastDb : noiseDb + 0.15f;
            }
        }
        if (state == Idle) {
            det.feed(x, n, [&](float s) {
                if (cooldown > 0) { --cooldown; return; }
                if (state != Idle) return;
                if (s < threshold) {
                    // "Clarus" that nearly counted: reported once it's over, so the log shows
                    // when Sensitivity is too low for this voice and mic
                    if (s >= 0.5f * threshold) nearPeak = jmax(nearPeak, s);
                    else if (nearPeak > 0) {
                        if (fed - lastNearAt > 16000 * 2) emit(obj({ {"event", "wake.near"}, {"score", nearPeak}, {"threshold", threshold} }));
                        lastNearAt = fed; nearPeak = 0;
                    }
                    return;
                }
                nearPeak = 0;
                const float sim = det.similarity();
                if (sim >= minSimilarity) begin(false, s, sim);
                else if (fed - lastNearAt > 16000 * 2) {
                    // heard "Clarus" but it didn't sound like the voice you taught it
                    emit(obj({ {"event", "wake.rejected"}, {"score", s}, {"voice", sim}, {"match", minSimilarity} }));
                    lastNearAt = fed;
                }
            });
        } else if (state == Enrolling) {
            det.feed(x, n, [&](float s) { enrollStep(s); });
        } else listen(x, n);
    }

private:
    enum State { Idle, Listening, Enrolling };

    void enrollStep(float s)
    {
        // one "take" = one stretch of voice followed by 0.5 s of quiet
        if (s > segMax && det.lastEmbedding()) { segMax = s; segWin = det.window(); }
        if (lastDb > -45.0f) { segVoice++; segSilent = 0; } else segSilent++;
        if (segVoice >= 3 && segSilent >= 6) {
            const bool ok = segMax > 0.2f;
            if (ok) enrollTakes.push_back(segWin);
            emit(obj({ {"event", "enroll.take"}, {"ok", ok}, {"n", (int)enrollTakes.size()}, {"of", enrollWanted} }));
            segMax = 0; segVoice = 0; segSilent = 0;
            if ((int)enrollTakes.size() >= enrollWanted) {
                det.setTemplates(enrollTakes);
                saveProfile();
                emit(obj({ {"event", "enroll.done"}, {"takes", (int)enrollTakes.size()} }));
                state = Idle; cooldown = 12; det.reset();
            }
        }
        if (segVoice == 0 && segSilent > 250) { segSilent = 0; }   // keep counters small while waiting
    }

    void loadProfile()
    {
        std::vector<std::vector<float>> t;
        FileInputStream in((File(profilePath)));
        if (profilePath.isNotEmpty() && in.openedOk()) {
            char magic[4] = {};
            in.read(magic, 4);
            const int count = in.readInt();
            if (memcmp(magic, "CVP1", 4) == 0 && count > 0 && count <= 8)
                for (int k = 0; k < count; ++k) {
                    std::vector<float> w(16 * 96);
                    if (in.read(w.data(), (int)(w.size() * 4)) != (int)(w.size() * 4)) { t.clear(); break; }
                    t.push_back(std::move(w));
                }
        }
        det.setTemplates(t);
    }

    void saveProfile()
    {
        if (profilePath.isEmpty()) return;
        File f(profilePath);
        f.getParentDirectory().createDirectory();
        f.deleteFile();
        FileOutputStream out(f);
        if (!out.openedOk()) return;
        out.write("CVP1", 4);
        out.writeInt((int)enrollTakes.size());
        for (auto& w : enrollTakes) out.write(w.data(), w.size() * 4);
    }

    void begin(bool test, float score, float sim = 1.0f)
    {
        isTest = test;
        if (!test && hide && send) {
            if (eraseMs > 0) send("erase " + String(eraseMs));
            send("mute");
        }
        emit(obj({ {"event", "wake"}, {"score", score}, {"voice", sim}, {"atMs", (int)(fed / 16)}, {"test", test} }));
        if (rec) vosk::api().reset(rec);
        state = Listening;
        // the last 350 ms: said in one breath ("Clarus mute"), the command has often
        // started by the time the word is recognised
        const int back = 5600;
        std::vector<float> tail((size_t)back);
        for (int i = 0; i < back; ++i) tail[(size_t)i] = ring[(size_t)((ringPos - back + i + (int)ring.size()) % (int)ring.size())];
        listen(tail.data(), back);
        // The end of "Clarus" itself is in that look-back. It must not count as the
        // command, or a short pause after "Clarus" ended the listening before the
        // command was said, and it was dropped without a sound. Times count from now.
        heardMs = 0; voiceMs = 0; silentMs = 0;
    }

    void listen(const float* x, int n)
    {
        // Vosk's float API takes 16-bit-scale samples
        scaled.resize((size_t)n);
        for (int i = 0; i < n; ++i) scaled[(size_t)i] = x[i] * 32767.0f;
        if (rec) vosk::api().accept_f(rec, scaled.data(), n);
        float e = 0; for (int i = 0; i < n; ++i) e += x[i] * x[i];
        const float db = 10.0f * std::log10(e / (float)jmax(1, n) + 1e-12f);
        const int ms = n / 16;
        heardMs += ms;
        // voice = clearly above this room's background (a fixed -45 dBFS missed quiet
        // mics and never saw a pause in noisy rooms)
        const float voiceDb = jlimit(-60.0f, -38.0f, noiseDb + 10.0f);
        if (db > voiceDb) { voiceMs += ms; silentMs = 0; } else silentMs += ms;
        const bool spokeAndStopped = voiceMs >= 200 && silentMs >= 500;
        const bool nothing = voiceMs < 150 && heardMs >= 2000;       // up to 2 s to start the command
        if (spokeAndStopped || nothing || heardMs >= maxListenMs) {
            endedBy = spokeAndStopped ? "pause" : nothing ? "nothing said" : "time limit";
            var r = rec ? JSON::parse(String::fromUTF8(vosk::api().final_result(rec))) : var();
            finish(r["text"].toString());
        }
    }

    void finish(const String& heard)
    {
        float sc = 0;
        bool done = false;
        if (normalise(heard).isEmpty() && !isTest)
            // nothing from the list was said: most likely the wake word fired
            // on something else. Give the mic back at once, no beep.
            emit(obj({ {"event", "command.cancel"}, {"voiceMs", voiceMs} }));
        else if (auto* p = match(phrases, heard, sc)) {
            emit(obj({ {"event", "command"}, {"id", p->id}, {"phrase", p->text}, {"heard", heard}, {"score", sc}, {"test", isTest} }));
            done = true;
        } else
            emit(obj({ {"event", "command.fail"}, {"heard", heard}, {"test", isTest} }));
        if (!isTest && hide && send) send("unmute");
        emit(obj({ {"event", "command.end"}, {"listenedMs", heardMs}, {"voiceMs", voiceMs}, {"endedBy", endedBy},
                   {"voiceDb", jlimit(-60.0f, -38.0f, noiseDb + 10.0f)} }));
        endedBy = "stopped";
        state = Idle;
        // ~1 s before the wake word can fire again after a command; a missed one can
        // be said again straight away
        cooldown = done ? 12 : 3;
        det.reset();
    }

    std::mutex m;
    ww::Detector det;
    void* model = nullptr; void* rec = nullptr;
    std::vector<Phrase> phrases;
    std::vector<float> scaled;
    std::vector<float> ring = std::vector<float>(16000, 0.0f);
    int ringPos = 0;
    State state = Idle;
    bool enabled = false, hide = true, isTest = false;
    float threshold = 0.5f, minSimilarity = 0.6f, segMax = 0, lastDb = -100, lvlSum = 0;
    int64 fed = 0;
    int lvlN = 0, enrollWanted = 4, segVoice = 0, segSilent = 0;
    String profilePath;
    std::vector<std::vector<float>> enrollTakes;
    std::vector<float> segWin;
    int eraseMs = 0, maxListenMs = 3500, cooldown = 0, heardMs = 0, voiceMs = 0, silentMs = 0;
    float noiseDb = -60.0f, nearPeak = 0;
    int64 lastNearAt = -16000 * 10;
    const char* endedBy = "stopped";
    Send send;
};

//==============================================================================
// The local link with the engine: one connection at a time.
class MicLink : private Thread
{
public:
    explicit MicLink(Commands& c) : Thread("mic link"), cmds(c) {}
    ~MicLink() override { listener.close(); { std::lock_guard<std::mutex> g(cl); if (client) client->close(); } stopThread(2000); }

    int open()
    {
        for (int tries = 0; tries < 20; ++tries) {
            const int port = 47800 + Random::getSystemRandom().nextInt(400);
            if (listener.createListener(port, "127.0.0.1")) { startThread(); return port; }
        }
        return 0;
    }

private:
    void run() override
    {
        while (!threadShouldExit()) {
            std::unique_ptr<StreamingSocket> s(listener.waitForNextConnection());
            if (!s) { if (!threadShouldExit()) sleep(50); continue; }
            { std::lock_guard<std::mutex> g(cl); client = s.get(); }
            cmds.setSend([this](const String& line) {
                std::lock_guard<std::mutex> g(cl);
                if (client) { const auto t = line + "\n"; client->write(t.toRawUTF8(), (int)t.getNumBytesAsUTF8()); }
            });
            std::vector<float> buf(512);
            while (!threadShouldExit()) {
                const int got = s->read(buf.data(), (int)(buf.size() * sizeof(float)), true);
                if (got <= 0) break;
                cmds.feed(buf.data(), got / (int)sizeof(float));
            }
            cmds.setSend(nullptr);
            std::lock_guard<std::mutex> g(cl); client = nullptr;
        }
    }
    Commands& cmds;
    StreamingSocket listener;
    std::mutex cl;
    StreamingSocket* client = nullptr;
};

std::vector<float> readMono16k(const File& f)
{
    AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> r(fm.createReaderFor(f));
    if (!r) return {};
    AudioBuffer<float> b((int)r->numChannels, (int)r->lengthInSamples);
    r->read(&b, 0, (int)r->lengthInSamples, 0, true, true);
    std::vector<float> mono((size_t)b.getNumSamples());
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int i = 0; i < b.getNumSamples(); ++i) mono[(size_t)i] += b.getSample(c, i) / (float)b.getNumChannels();
    const double ratio = r->sampleRate / 16000.0;
    std::vector<float> out((size_t)(mono.size() / ratio));
    LagrangeInterpolator li;
    li.process(ratio, mono.data(), out.data(), (int)out.size());
    return out;
}

} // namespace

int main(int argc, char** argv)
{
#if JUCE_WINDOWS
    // a crash ends the helper at once (no Windows Error Reporting hang); the app restarts it
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#endif
    ScopedJuceInitialiser_GUI init;
    StringArray args; for (int i = 1; i < argc; ++i) args.add(argv[i]);
    if (args.contains("--hw")) { emit(hw::detect()); return 0; }

    Commands cmds;
    MicLink link(cmds);
    captions::Engine cap(emit);
    std::atomic<bool> quit { false };

    emit(obj({ {"event", "ready"}, {"port", link.open()} }));

    std::string line;
    while (!quit && std::getline(std::cin, line)) {
        const var c = JSON::parse(String::fromUTF8(line.c_str()));
        const auto cmd = c["cmd"].toString();
        String err;
        if (cmd == "hw") { auto h = hw::detect(); h.getDynamicObject()->setProperty("event", "hw"); emit(h); }
        else if (cmd == "wake.start") {
            if (cmds.start(c, err)) emit(obj({ {"event", "wake.ready"} }));
            else emit(obj({ {"event", "wake.error"}, {"message", err} }));
        }
        else if (cmd == "wake.stop") cmds.stop();
        else if (cmd == "wake.listen") cmds.listenNow();
        else if (cmd == "wake.enroll") cmds.enroll((int)c.getProperty("takes", 4));
        else if (cmd == "wake.forget") cmds.forgetVoice();
        else if (cmd == "wake.file") {
            // testing: play a sound file as if it were your mic (link messages become events)
            auto x = readMono16k(File(c["path"].toString()));
            cmds.setSend([](const String& l) { emit(obj({ {"event", "link"}, {"line", l} })); });
            const bool rt = (bool)c.getProperty("realtime", false);
            const auto t0 = Time::getMillisecondCounterHiRes();
            for (size_t i = 0; i + 512 <= x.size(); i += 512) {
                cmds.feed(x.data() + i, 512);
                if (rt) Thread::sleep(32);
            }
            emit(obj({ {"event", "wake.file.done"}, {"audioMs", (int)(x.size() / 16)},
                       {"cpuMs", (int)(Time::getMillisecondCounterHiRes() - t0)} }));
            cmds.setSend(nullptr);
        }
        else if (cmd == "captions.start") {
            captions::Settings s;
            s.whisperPath = c["whisper"].toString();
            s.vadPath = c["vad"].toString();
            s.language = c.getProperty("lang", "auto").toString();
            if (auto* ls = c.getProperty("langs", juce::var()).getArray())
                for (auto& l : *ls) if (l.toString().isNotEmpty() && whisper_lang_id(l.toString().toRawUTF8()) >= 0) s.langs.add(l.toString());
            s.threads = (int)c.getProperty("threads", jlimit(1, 8, SystemStats::getNumPhysicalCpus() / 2));
            s.useGpu = (bool)c.getProperty("gpu", true);
            s.fastEncoder = (bool)c.getProperty("fast", false);
            s.partials = (bool)c.getProperty("partials", true);
            s.terms = c.getProperty("terms", "").toString().trim();
            // "Wait for whole sentences": how long a pause ends a line, and how long a line may get
            s.endSilenceMs = jlimit(250, 1500, (int)c.getProperty("endSilenceMs", s.endSilenceMs));
            s.softMaxMs = jlimit(3000, 12000, (int)c.getProperty("softMaxMs", s.softMaxMs));
            s.maxPhraseMs = jlimit(s.softMaxMs + 1000, 15000, (int)c.getProperty("maxPhraseMs", s.maxPhraseMs));
            std::unique_ptr<captions::Source> src;
            if (c["file"].toString().isNotEmpty())
                src = std::make_unique<captions::FileSource>(File(c["file"].toString()), (bool)c.getProperty("realtime", true));
#if JUCE_WINDOWS
            else {
                Array<int> pids;
                bool everything = false;
                if (auto* a = c["apps"].getArray())
                    for (auto& e : *a) if (captions::isAllSound(e.toString())) everything = true;
                if (everything) {
                    // all sound except Clarus itself (its mic monitoring and beeps)
                    int me = (int)c.getProperty("excludePid", 0);
                    if (me <= 0) me = captions::parentPid();
                    if (me <= 0) me = (int)GetCurrentProcessId();
                    src = std::make_unique<captions::AppSource>(Array<int>{ me }, true);
                    if (!cap.start(s, std::move(src), err)) emit(obj({ {"event", "captions.error"}, {"message", err} }));
                    continue;
                }
                if (auto* a = c["pids"].getArray()) for (auto& p : *a) pids.add((int)p);
                StringArray missing;
                if (auto* a = c["apps"].getArray())
                    for (auto& e : *a) {
                        auto found = captions::pidsForExe(e.toString());
                        if (found.isEmpty()) missing.add(e.toString());
                        pids.addArray(found);
                    }
                if (pids.isEmpty()) {
                    emit(obj({ {"event", "captions.error"}, {"code", "notRunning"}, {"apps", missing.joinIntoString(", ")},
                               {"message", missing.joinIntoString(", ") + " isn't running. Open it, then turn captions on again."} }));
                    continue;
                }
                StringArray names;
                if (auto* a = c["apps"].getArray()) for (auto& e : *a) names.add(e.toString());
                src = std::make_unique<captions::AppSource>(pids, false, names);
            }
#endif
            if (!src) emit(obj({ {"event", "captions.error"}, {"message", "no sound source"} }));
            else if (!cap.start(s, std::move(src), err)) emit(obj({ {"event", "captions.error"}, {"message", err} }));
        }
        else if (cmd == "captions.stop") { cap.stop(); emit(obj({ {"event", "captions.stopped"} })); }
        else if (cmd == "captions.lang") cap.setLanguage(c["lang"].toString());
        else if (cmd == "quit") quit = true;
    }
    cap.stop();
    cmds.stop();
    return 0;
}
