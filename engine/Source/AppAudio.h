// Clarus - sound from other programs (a music player, a game)
//
// Lets the user put running programs on the mixer's program tracks. Each
// track's sound can go to the virtual mic, to the user's own headphones or
// speakers, or both (see Main.cpp). Windows can capture the sound of one
// specific program ("process loopback", Windows 10 build 20348 and newer), so
// no extra driver is needed and programs that are not picked - the call app,
// for example - never end up in the mix.
//
// Threads:
//   control thread  listApps(), setSelection(), refresh(), prepare(), stop()
//   audio thread    mixTracks()
//   one capture thread per captured program, feeding a lock-free FIFO
//
// On other systems this compiles to an empty stand-in.
#pragma once

#include <juce_core/juce_core.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <atomic>
#include <memory>
#include <thread>
#include <unordered_map>
#include <vector>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <objidl.h>
 #include <mmdeviceapi.h>
 #include <audioclient.h>
 #include <audiopolicy.h>
 #include <tlhelp32.h>

 #if __has_include(<audioclientactivationparams.h>)
  #include <audioclientactivationparams.h>
 #else
  // Older SDKs and MinGW do not ship this header; these are the same definitions.
  typedef enum PROCESS_LOOPBACK_MODE
  {
      PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE = 0,
      PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE = 1
  } PROCESS_LOOPBACK_MODE;

  typedef struct AUDIOCLIENT_PROCESS_LOOPBACK_PARAMS
  {
      DWORD TargetProcessId;
      PROCESS_LOOPBACK_MODE ProcessLoopbackMode;
  } AUDIOCLIENT_PROCESS_LOOPBACK_PARAMS;

  typedef enum AUDIOCLIENT_ACTIVATION_TYPE
  {
      AUDIOCLIENT_ACTIVATION_TYPE_DEFAULT = 0,
      AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK = 1
  } AUDIOCLIENT_ACTIVATION_TYPE;

  typedef struct AUDIOCLIENT_ACTIVATION_PARAMS
  {
      AUDIOCLIENT_ACTIVATION_TYPE ActivationType;
      union { AUDIOCLIENT_PROCESS_LOOPBACK_PARAMS ProcessLoopbackParams; };
  } AUDIOCLIENT_ACTIVATION_PARAMS;

  #define VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK L"VAD\\Process_Loopback"
 #endif
#endif

namespace clarus
{

/** A running program that is playing, or ready to play, sound. */
struct AppInfo
{
    juce::String exe;        // file name without ".exe", e.g. "Spotify" - this is what a selection is stored by
    juce::Array<int> pids;   // every process of that program that owns an audio session
    bool windowsPart = false; // a part of Windows itself (in the Windows folder): System sound leaves it alone
};

/** What the user asked for, per program. */
struct AppChoice
{
    juce::String exe;
    float gainDb = 0.0f;
    bool enabled = false;
    int track = 0;           // which program track of the mixer it plays on
};

/** Program tracks on the mixer (the mic is a track of its own, handled in Main.cpp). */
constexpr int numAppTracks = 4;

/** The choice that stands for "System sound": every program that is not on a
    track of its own. A colon cannot be in a Windows file name, so no real
    program has this name. */
static const juce::String systemSoundId (":system");

/** Call and voice chat apps. System sound leaves them out: if Others hear is on,
    your friends' voices would otherwise go back to them through your mic. They
    can still be put on a track by name. */
inline bool isCallApp (const juce::String& exe)
{
    static const char* const names[] = { "discord", "teams", "ms-teams", "zoom", "skype", "slack", "whatsapp",
                                         "telegram", "signal", "viber", "mumble", "element", "guilded" };
    const auto lower = exe.toLowerCase();
    for (auto* n : names)
        if (lower.startsWith (n))
            return true;
    return lower.startsWith ("teamspeak") || lower.startsWith ("ts3client");
}

/** Clarus's own window (Clarus.exe and its helper processes), not the engine.
    It plays the quick mute sound. */
inline bool isClarusWindow (const juce::String& exe)
{
    return exe.startsWithIgnoreCase ("clarus") && ! exe.startsWithIgnoreCase ("clarus_engine");
}

/** The track System sound is on, or -1 when it is on none. */
inline int systemSoundTrack (const juce::Array<AppChoice>& choices)
{
    for (auto& c : choices)
        if (c.enabled && c.exe == systemSoundId)
            return juce::jlimit (0, numAppTracks - 1, c.track);
    return -1;
}

/** The user's choices with System sound spelled out: every program playing sound
    that is not on a track by name (and is not a call app or Clarus itself) joins
    the System sound track. Only enabled choices come back. */
inline juce::Array<AppChoice> expandChoices (const juce::Array<AppChoice>& choices, const juce::Array<AppInfo>& running)
{
    juce::Array<AppChoice> result;
    int systemTrack = -1;

    for (auto& c : choices)
    {
        if (! c.enabled)
            continue;

        if (c.exe == systemSoundId)
            systemTrack = juce::jlimit (0, numAppTracks - 1, c.track);
        else
            result.add (c);
    }

    if (systemTrack >= 0)
        for (auto& app : running)
        {
            bool named = false;
            for (auto& c : result)
                named = named || c.exe.equalsIgnoreCase (app.exe);

            if (! named && ! app.windowsPart && ! isCallApp (app.exe) && ! app.exe.startsWithIgnoreCase ("clarus"))
                result.add ({ app.exe, 0.0f, true, systemTrack });
        }

    return result;
}

//==============================================================================
/** Holds one program's sound between its capture thread and the audio thread,
    and keeps the two clocks in step (see addTo). Works on any system, so it
    can be tested away from Windows. */
class DriftBuffer
{
public:
    explicit DriftBuffer (double rate)
        : sampleRate (rate),
          fifo ((int) rate),                                  // one second of room
          left ((size_t) rate, 0.0f), right ((size_t) rate, 0.0f),
          inL ((size_t) maxBlock * 2 + 8, 0.0f), inR ((size_t) maxBlock * 2 + 8, 0.0f),
          outL ((size_t) maxBlock, 0.0f), outR ((size_t) maxBlock, 0.0f)
    {
    }

    std::atomic<float> gain { 1.0f };

    /** Capture thread: adds stereo frames. */
    void write (const float* interleaved, int frames, bool silent) noexcept
    {
        int s1, n1, s2, n2;
        fifo.prepareToWrite (frames, s1, n1, s2, n2);   // if the FIFO is full the rest is dropped

        int read = 0;
        for (int part = 0; part < 2; ++part)
        {
            const int start = part == 0 ? s1 : s2, count = part == 0 ? n1 : n2;

            for (int i = 0; i < count; ++i, ++read)
            {
                left[(size_t) (start + i)]  = silent ? 0.0f : interleaved[2 * read];
                right[(size_t) (start + i)] = silent ? 0.0f : interleaved[2 * read + 1];
            }
        }

        fifo.finishedWrite (n1 + n2);
    }

    /** Audio thread: adds up to numSamples of this program's sound to the two channels.

        The program's sound arrives on its own output device's clock, and the
        engine plays on another one. The two never run at exactly the same speed,
        so the waiting sound slowly grows or shrinks. Instead of throwing away a
        chunk now and then (an audible skip), we read it a hair faster or slower,
        at most 0.1%, which keeps the waiting time near 50 ms and cannot be heard. */
    void addTo (float* dstL, float* dstR, int numSamples, float& peak) noexcept
    {
        for (int done = 0; done < numSamples; done += maxBlock)
            if (! addChunk (dstL + done, dstR + done, juce::jmin (maxBlock, numSamples - done), peak))
                break;
    }

private:
    /** Returns false when there was not enough sound waiting to fill the chunk. */
    bool addChunk (float* dstL, float* dstR, int numSamples, float& peak) noexcept
    {
        int ready = fifo.getNumReady();
        const double target = sampleRate * 0.05;

        // Wait for a small cushion before starting, so uneven delivery does not crackle
        if (! primed)
        {
            if (ready < (int) (sampleRate * 0.03))
                return false;

            primed = true;
            averageFill = ready;
            interpL.reset();
            interpR.reset();
        }

        // Only after a real stall (the PC froze for a moment) is there this much
        // waiting; then catching up at 0.1% would take minutes, so skip ahead once.
        if (ready > (int) (sampleRate * 0.5))
        {
            discard (ready - (int) target);
            ready = fifo.getNumReady();
            averageFill = ready;
        }

        // Smooth the fill level over about two seconds and steer the reading speed
        // with it. The slow part (`trim`) learns how far apart the two clocks are,
        // so the fill settles on 50 ms whatever the difference.
        const double seconds = numSamples / sampleRate;
        averageFill += (ready - averageFill) * juce::jmin (1.0, seconds / 2.0);
        const double error = (averageFill - target) / target;
        trim = juce::jlimit (-maxSpeedChange, maxSpeedChange, trim + error * 0.00005 * seconds);
        const double speed = 1.0 + juce::jlimit (-maxSpeedChange, maxSpeedChange, trim + error * 0.0005);

        int produce = numSamples;
        int need = (int) std::ceil (produce * speed) + 2;   // the most the interpolator can take

        if (need > ready)
        {
            primed = false;   // ran dry: play what is there, then build the cushion up again
            produce = juce::jmax (0, (int) ((ready - 2) / speed));
            need = ready;
        }

        if (produce <= 0)
            return false;

        // Copy what may be read into one straight run for the interpolator
        int s1, n1, s2, n2;
        fifo.prepareToRead (need, s1, n1, s2, n2);
        std::copy_n (left.begin() + s1, n1, inL.begin());
        std::copy_n (right.begin() + s1, n1, inR.begin());
        std::copy_n (left.begin() + s2, n2, inL.begin() + n1);
        std::copy_n (right.begin() + s2, n2, inR.begin() + n1);

        const int used = interpL.process (speed, inL.data(), outL.data(), produce, n1 + n2, 0);
        interpR.process (speed, inR.data(), outR.data(), produce, n1 + n2, 0);
        fifo.finishedRead (juce::jmin (used, n1 + n2));

        const float g = gain.load();
        for (int i = 0; i < produce; ++i)
        {
            const float l = outL[(size_t) i] * g, r = outR[(size_t) i] * g;
            dstL[i] += l;
            dstR[i] += r;
            peak = juce::jmax (peak, std::abs (l), std::abs (r));
        }

        return primed;
    }

    void discard (int count) noexcept
    {
        int s1, n1, s2, n2;
        fifo.prepareToRead (count, s1, n1, s2, n2);
        fifo.finishedRead (n1 + n2);
        interpL.reset();
        interpR.reset();
    }

    static constexpr double maxSpeedChange = 0.001;   // 0.1%, far below what anyone can hear
    static constexpr int maxBlock = 8192;             // the largest audio block we expect

    const double sampleRate;
    juce::AbstractFifo fifo;
    std::vector<float> left, right;

    // Audio thread only
    bool primed = false;
    double averageFill = 0.0, trim = 0.0;
    juce::LagrangeInterpolator interpL, interpR;
    std::vector<float> inL, inR, outL, outR;
};

#if JUCE_WINDOWS

//==============================================================================
namespace detail
{
    template <typename T>
    void release (T*& p) noexcept { if (p != nullptr) { p->Release(); p = nullptr; } }

    /** Receives the result of ActivateAudioInterfaceAsync. Agile, so Windows may call it on any thread. */
    class ActivationHandler final : public IActivateAudioInterfaceCompletionHandler,
                                    public IAgileObject
    {
    public:
        ActivationHandler() : done (CreateEventW (nullptr, TRUE, FALSE, nullptr)) {}
        ~ActivationHandler() { CloseHandle (done); release (client); }

        STDMETHODIMP QueryInterface (REFIID iid, void** out) override
        {
            if (out == nullptr) return E_POINTER;

            if (iid == __uuidof (IUnknown) || iid == __uuidof (IActivateAudioInterfaceCompletionHandler))
                *out = static_cast<IActivateAudioInterfaceCompletionHandler*> (this);
            else if (iid == __uuidof (IAgileObject))
                *out = static_cast<IAgileObject*> (this);
            else { *out = nullptr; return E_NOINTERFACE; }

            AddRef();
            return S_OK;
        }

        STDMETHODIMP_(ULONG) AddRef() override  { return (ULONG) ++refs; }
        STDMETHODIMP_(ULONG) Release() override { const auto r = (ULONG) --refs; if (r == 0) delete this; return r; }

        STDMETHODIMP ActivateCompleted (IActivateAudioInterfaceAsyncOperation* operation) override
        {
            HRESULT activateResult = E_FAIL;
            IUnknown* unknown = nullptr;
            result = operation->GetActivateResult (&activateResult, &unknown);

            if (SUCCEEDED (result))
                result = activateResult;

            if (SUCCEEDED (result) && unknown != nullptr)
                result = unknown->QueryInterface (__uuidof (IAudioClient), (void**) &client);

            release (unknown);
            SetEvent (done);
            return S_OK;
        }

        HANDLE done;
        HRESULT result = E_FAIL;
        IAudioClient* client = nullptr;

    private:
        std::atomic<long> refs { 1 };
    };

    /** Opens an audio client that hears only the given process and its children,
        or, with excludeTree, every program except that process and its children. */
    inline IAudioClient* activateProcessLoopback (DWORD pid, bool excludeTree = false)
    {
        AUDIOCLIENT_ACTIVATION_PARAMS params = {};
        params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
        params.ProcessLoopbackParams.TargetProcessId = pid;
        params.ProcessLoopbackParams.ProcessLoopbackMode = excludeTree ? PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE
                                                                       : PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;

        PROPVARIANT activation = {};
        activation.vt = VT_BLOB;
        activation.blob.cbSize = sizeof (params);
        activation.blob.pBlobData = (BYTE*) &params;

        auto* handler = new ActivationHandler();
        IActivateAudioInterfaceAsyncOperation* operation = nullptr;
        IAudioClient* client = nullptr;

        const HRESULT hr = ActivateAudioInterfaceAsync (VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
                                                        __uuidof (IAudioClient), &activation, handler, &operation);

        if (SUCCEEDED (hr) && WaitForSingleObject (handler->done, 3000) == WAIT_OBJECT_0 && SUCCEEDED (handler->result))
        {
            client = handler->client;
            handler->client = nullptr;   // ours now
        }

        release (operation);
        handler->Release();
        return client;
    }

    /** True for programs that are part of Windows (their file is in the Windows
        folder, like explorer or the settings app). */
    inline bool isWindowsPart (DWORD pid)
    {
        bool result = false;
        wchar_t windowsDir[MAX_PATH] = {};
        const UINT dirLength = GetWindowsDirectoryW (windowsDir, MAX_PATH);

        if (dirLength > 0 && dirLength < MAX_PATH)
            if (HANDLE process = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
            {
                wchar_t path[1024];
                DWORD size = (DWORD) juce::numElementsInArray (path);
                if (QueryFullProcessImageNameW (process, 0, path, &size))
                    result = juce::String (path).startsWithIgnoreCase (juce::String (windowsDir) + "\\");
                CloseHandle (process);
            }

        return result;
    }

    inline juce::String exeNameOf (DWORD pid)
    {
        juce::String name;

        if (HANDLE process = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
        {
            wchar_t path[1024];
            DWORD size = (DWORD) juce::numElementsInArray (path);

            if (QueryFullProcessImageNameW (process, 0, path, &size))
                name = juce::File (juce::String (path)).getFileNameWithoutExtension();

            CloseHandle (process);
        }

        return name;
    }

    /** Parent of every running process, by process id. */
    inline std::unordered_map<DWORD, DWORD> parentMap()
    {
        std::unordered_map<DWORD, DWORD> parents;
        HANDLE snapshot = CreateToolhelp32Snapshot (TH32CS_SNAPPROCESS, 0);

        if (snapshot == INVALID_HANDLE_VALUE)
            return parents;

        PROCESSENTRY32W entry = {};
        entry.dwSize = sizeof (entry);

        for (BOOL ok = Process32FirstW (snapshot, &entry); ok; ok = Process32NextW (snapshot, &entry))
            parents[entry.th32ProcessID] = entry.th32ParentProcessID;

        CloseHandle (snapshot);
        return parents;
    }

    /** Which of these programs (names without .exe) are open now, with or without a sound. */
    inline juce::StringArray openPrograms (const juce::StringArray& wanted)
    {
        juce::StringArray open;
        if (wanted.isEmpty()) return open;
        HANDLE snapshot = CreateToolhelp32Snapshot (TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return open;

        PROCESSENTRY32W entry = {};
        entry.dwSize = sizeof (entry);
        for (BOOL ok = Process32FirstW (snapshot, &entry); ok; ok = Process32NextW (snapshot, &entry))
        {
            juce::String name (entry.szExeFile);
            if (name.endsWithIgnoreCase (".exe")) name = name.dropLastCharacters (4);
            const int i = wanted.indexOf (name, true);
            if (i >= 0) open.addIfNotAlreadyThere (wanted[i]);
        }
        CloseHandle (snapshot);
        open.sort (true);
        return open;
    }

    /** When the process started, or 0 if Windows will not say. */
    inline unsigned long long startTimeOf (DWORD pid)
    {
        unsigned long long start = 0;

        if (HANDLE process = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
        {
            FILETIME created, exited, kernel, user;
            if (GetProcessTimes (process, &created, &exited, &kernel, &user))
                start = ((unsigned long long) created.dwHighDateTime << 32) | created.dwLowDateTime;

            CloseHandle (process);
        }

        return start;
    }

    /** True if one of pid's parents, grandparents and so on is in the list. A
        parent whose process id has been reused by a newer process (it started
        after its "child") is not a real parent, so the walk stops there. */
    inline bool hasAncestorIn (DWORD pid, const juce::Array<int>& list,
                               const std::unordered_map<DWORD, DWORD>& parents)
    {
        DWORD child = pid;

        for (int depth = 0; depth < 64; ++depth)
        {
            const auto found = parents.find (child);
            if (found == parents.end() || found->second == 0 || found->second == child)
                return false;

            const DWORD parent = found->second;
            const auto parentStart = startTimeOf (parent), childStart = startTimeOf (child);
            if (parentStart != 0 && childStart != 0 && parentStart > childStart)
                return false;

            if (list.contains ((int) parent))
                return true;

            child = parent;
        }

        return false;
    }
}

//==============================================================================
/** Captures one process into a FIFO. */
class AppCapture
{
public:
    AppCapture (int processId, double rate)
        : pid (processId), sampleRate (rate), buffer (rate),
          worker ([this] { run(); })
    {
    }

    ~AppCapture()
    {
        shouldStop = true;
        if (worker.joinable())
            worker.join();
    }

    const int pid;
    std::atomic<bool> failed { false };

    void setGain (float g) noexcept   { buffer.gain = g; }

    /** Audio thread: adds this program's sound to the two channels (see DriftBuffer). */
    void addTo (float* outL, float* outR, int numSamples, float& peak) noexcept   { buffer.addTo (outL, outR, numSamples, peak); }

private:
    void run()
    {
        const HRESULT com = CoInitializeEx (nullptr, COINIT_MULTITHREADED);

        IAudioClient* client = detail::activateProcessLoopback ((DWORD) pid);
        IAudioCaptureClient* capture = nullptr;
        HANDLE dataReady = CreateEventW (nullptr, FALSE, FALSE, nullptr);
        bool started = false;

        if (client != nullptr)
        {
            // Process loopback has no "mix format" of its own; we ask for
            // float stereo at the engine's rate and Windows converts. Float, not
            // 16-bit: streamer mode turns programs far down in Windows and brings
            // them back up for the stream, which would leave only noise in 16-bit.
            WAVEFORMATEX format = {};
            format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
            format.nChannels = 2;
            format.nSamplesPerSec = (DWORD) sampleRate;
            format.wBitsPerSample = 32;
            format.nBlockAlign = 8;
            format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;

            const DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK
                              | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

            if (SUCCEEDED (client->Initialize (AUDCLNT_SHAREMODE_SHARED, flags, 200000 /* 20 ms */, 0, &format, nullptr))
                && SUCCEEDED (client->GetService (__uuidof (IAudioCaptureClient), (void**) &capture))
                && SUCCEEDED (client->SetEventHandle (dataReady))
                && SUCCEEDED (client->Start()))
            {
                started = true;
            }
        }

        if (! started)
            failed = true;

        while (started && ! shouldStop)
        {
            WaitForSingleObject (dataReady, 100);

            UINT32 frames = 0;
            while (SUCCEEDED (capture->GetNextPacketSize (&frames)) && frames > 0)
            {
                BYTE* data = nullptr;
                UINT32 got = 0;
                DWORD bufferFlags = 0;

                if (FAILED (capture->GetBuffer (&data, &got, &bufferFlags, nullptr, nullptr)))
                    break;

                buffer.write ((const float*) data, (int) got, (bufferFlags & AUDCLNT_BUFFERFLAGS_SILENT) != 0);
                capture->ReleaseBuffer (got);
            }
        }

        if (started)
            client->Stop();

        detail::release (capture);
        detail::release (client);
        CloseHandle (dataReady);

        if (SUCCEEDED (com))
            CoUninitialize();
    }

    const double sampleRate;
    DriftBuffer buffer;
    std::atomic<bool> shouldStop { false };
    std::thread worker;        // declared last: it starts in the constructor and uses everything above
};

//==============================================================================
class AppMixer
{
public:
    static constexpr int maxCaptures = 24;   // System sound can mean many programs

    ~AppMixer() { stop(); }

    static bool isSupported() noexcept { return true; }

    /** Every program that currently has an audio session on an active output. Control thread. */
    juce::Array<AppInfo> listApps()
    {
        juce::Array<AppInfo> apps;
        const HRESULT com = CoInitializeEx (nullptr, COINIT_MULTITHREADED);
        const DWORD self = GetCurrentProcessId();

        IMMDeviceEnumerator* enumerator = nullptr;
        IMMDeviceCollection* devices = nullptr;

        if (SUCCEEDED (CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                         __uuidof (IMMDeviceEnumerator), (void**) &enumerator))
            && SUCCEEDED (enumerator->EnumAudioEndpoints (eRender, DEVICE_STATE_ACTIVE, &devices)))
        {
            UINT deviceCount = 0;
            devices->GetCount (&deviceCount);

            for (UINT d = 0; d < deviceCount; ++d)
            {
                IMMDevice* device = nullptr;
                IAudioSessionManager2* manager = nullptr;
                IAudioSessionEnumerator* sessions = nullptr;

                if (SUCCEEDED (devices->Item (d, &device))
                    && SUCCEEDED (device->Activate (__uuidof (IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**) &manager))
                    && SUCCEEDED (manager->GetSessionEnumerator (&sessions)))
                {
                    int sessionCount = 0;
                    sessions->GetCount (&sessionCount);

                    for (int s = 0; s < sessionCount; ++s)
                    {
                        IAudioSessionControl* control = nullptr;
                        IAudioSessionControl2* control2 = nullptr;
                        DWORD pid = 0;

                        if (SUCCEEDED (sessions->GetSession (s, &control))
                            && SUCCEEDED (control->QueryInterface (__uuidof (IAudioSessionControl2), (void**) &control2))
                            && control2->IsSystemSoundsSession() != S_OK
                            && SUCCEEDED (control2->GetProcessId (&pid))
                            && pid != 0 && pid != self)
                        {
                            const auto exe = detail::exeNameOf (pid);

                            if (exe.isNotEmpty() && ! exe.equalsIgnoreCase ("clarus_engine"))
                            {
                                AppInfo* entry = nullptr;
                                for (auto& a : apps)
                                    if (a.exe.equalsIgnoreCase (exe))
                                        entry = &a;

                                if (entry == nullptr)
                                {
                                    apps.add ({ exe, {}, detail::isWindowsPart (pid) });
                                    entry = &apps.getReference (apps.size() - 1);
                                }

                                entry->pids.addIfNotAlreadyThere ((int) pid);
                            }
                        }

                        detail::release (control2);
                        detail::release (control);
                    }
                }

                detail::release (sessions);
                detail::release (manager);
                detail::release (device);
            }
        }

        detail::release (devices);
        detail::release (enumerator);

        if (SUCCEEDED (com))
            CoUninitialize();

        return apps;
    }

    void setSelection (const juce::Array<AppChoice>& newChoices)   { choices = newChoices; refresh(); }

    void prepare (double rate)   { stop(); sampleRate = rate; running = true; refresh(); }

    void stop()
    {
        running = false;
        for (auto& slot : slots)
            retire (slot);
    }

    /** Starts captures for chosen programs that are running, stops the others, updates gains. Control thread. */
    void refresh()
    {
        if (! running)
            return;

        const auto apps = listApps();
        juce::Array<int> wanted, wantedTrack;
        juce::Array<float> wantedGain;

        effective = expandChoices (choices, apps);

        for (auto& choice : effective)
            if (choice.enabled)
                for (auto& app : apps)
                    if (app.exe.equalsIgnoreCase (choice.exe))
                        for (int pid : app.pids)
                            if (! wanted.contains (pid))   // a program plays on one track only
                            {
                                wanted.add (pid);
                                wantedTrack.add (juce::jlimit (0, numAppTracks - 1, choice.track));
                                wantedGain.add (juce::Decibels::decibelsToGain (choice.gainDb));
                            }

        // Each capture already includes the process's children. If a child is on
        // the list too (a launcher and its game, or a browser's helper processes),
        // its sound would be captured twice, louder or phasey. Keep only the top
        // of each family; the child plays on its parent's track.
        {
            const auto parents = detail::parentMap();
            juce::Array<int> covered;

            for (int pid : wanted)
                if (detail::hasAncestorIn ((DWORD) pid, wanted, parents))
                    covered.add (pid);

            for (int pid : covered)
            {
                const int index = wanted.indexOf (pid);
                wanted.remove (index);
                wantedTrack.remove (index);
                wantedGain.remove (index);
            }
        }

        // Stop what is no longer wanted (or has failed), update the rest
        for (auto& slot : slots)
        {
            if (slot.capture == nullptr)
                continue;

            const int index = wanted.indexOf (slot.capture->pid);

            if (index < 0 || slot.capture->failed.load())
            {
                if (slot.capture->failed.load())
                    failedPids.addIfNotAlreadyThere (slot.capture->pid);

                retire (slot);
            }
            else
            {
                slot.capture->setGain (wantedGain[index]);
                slot.track = wantedTrack[index];
                wanted.remove (index);
                wantedTrack.remove (index);
                wantedGain.remove (index);
            }
        }

        // Start the new ones
        for (int i = 0; i < wanted.size(); ++i)
        {
            if (failedPids.contains (wanted[i]))
                continue;   // do not retry a process that refused capture

            for (auto& slot : slots)
                if (slot.capture == nullptr)
                {
                    slot.capture = std::make_unique<AppCapture> (wanted[i], sampleRate);
                    slot.capture->setGain (wantedGain[i]);
                    slot.track = wantedTrack[i];
                    slot.active = true;
                    break;
                }
        }
    }

    /** Which program is on which track right now, with System sound spelled out. Control thread. */
    const juce::Array<AppChoice>& effectiveChoices() const noexcept   { return effective; }

    /** The choices as the user made them, System sound not spelled out. Control thread. */
    const juce::Array<AppChoice>& userChoices() const noexcept        { return choices; }

    /** True once if a chosen program could not be captured since the last call. Control thread. */
    bool takeFailureFlag() noexcept
    {
        const bool had = failedPids.size() > reportedFailures;
        reportedFailures = failedPids.size();
        return had;
    }

    /** Audio thread: adds each captured program to its track's two channels
        (left[t], right[t], which the caller has cleared). Returns a bit for each
        track that has at least one program playing. */
    unsigned mixTracks (float* const* left, float* const* right, int numSamples) noexcept
    {
        unsigned activeTracks = 0;
        float blockPeak[numAppTracks] {};

        for (auto& slot : slots)
            if (slot.active.load (std::memory_order_acquire))
            {
                const int t = juce::jlimit (0, numAppTracks - 1, slot.track.load (std::memory_order_relaxed));
                slot.capture->addTo (left[t], right[t], numSamples, blockPeak[t]);
                activeTracks |= 1u << t;
            }

        for (int t = 0; t < numAppTracks; ++t)
            if (blockPeak[t] > peaks[(size_t) t].load())
                peaks[(size_t) t] = blockPeak[t];

        return activeTracks;
    }

    /** Loudest sample on a track since the last call (before the track's own volume). */
    float readPeak (int track) noexcept { return peaks[(size_t) track].exchange (0.0f); }

private:
    struct Slot
    {
        std::unique_ptr<AppCapture> capture;
        std::atomic<bool> active { false };
        std::atomic<int> track { 0 };
    };

    void retire (Slot& slot)
    {
        if (slot.capture == nullptr)
            return;

        slot.active.store (false, std::memory_order_release);
        juce::Thread::sleep (40);   // let an audio callback that is using it finish
        slot.capture.reset();
    }

    std::array<Slot, maxCaptures> slots;
    juce::Array<AppChoice> choices, effective;
    juce::Array<int> failedPids;
    int reportedFailures = 0;
    double sampleRate = 48000.0;
    bool running = false;
    std::array<std::atomic<float>, numAppTracks> peaks {};
};

#else   // not Windows ===========================================================

class AppMixer
{
public:
    static bool isSupported() noexcept { return false; }
    juce::Array<AppInfo> listApps() { return {}; }
    void setSelection (const juce::Array<AppChoice>& c) { choices = c; effective = expandChoices (c, {}); }
    const juce::Array<AppChoice>& effectiveChoices() const noexcept { return effective; }
    const juce::Array<AppChoice>& userChoices() const noexcept { return choices; }
    void prepare (double) {}
    void stop() {}
    void refresh() {}
    bool takeFailureFlag() noexcept { return false; }
    unsigned mixTracks (float* const*, float* const*, int) noexcept { return 0; }
    float readPeak (int) noexcept { return 0.0f; }

private:
    juce::Array<AppChoice> choices, effective;
};

#endif

} // namespace clarus
