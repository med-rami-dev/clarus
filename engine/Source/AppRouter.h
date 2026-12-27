// Clarus - where each program track plays, and how loud
//
// The mixer's program tracks act on the programs themselves, the way the
// Windows volume mixer does:
//
//   * Volume and mute set the program's own volume in Windows (its audio
//     session). Windows captures a program after that volume, so the level the
//     user hears and the level that goes into the Clarus mic move together.
//
//   * "Plays on" moves the program to another output (speakers, headset), the
//     same setting as Windows Settings > System > Sound > Volume mixer >
//     Output device. Windows only offers this to other apps through an
//     interface it does not document (Windows.Media.Internal.AudioPolicyConfig,
//     the one its own volume mixer uses, and EarTrumpet and SoundSwitch too).
//     Its layout is the Windows 11 one (21H2 and newer). On older Windows the
//     interface is not found, canMove() is false, and Main.cpp falls back to
//     playing a copy of the track on that output instead.
//
// Everything here runs on the control thread, a few times a second at most.
// Clarus puts each program back as it found it (output and volume) when the
// program leaves its track and when Clarus closes. Windows remembers both per
// program, even after Clarus has gone, so what Clarus changed is also written
// to put-back.json: if Clarus is killed or crashes, the next start puts those
// programs back as soon as they are seen.
//
// On other systems this compiles to an empty stand-in.
#pragma once

#include "AppAudio.h"

#include <array>
#include <map>

#if JUCE_WINDOWS
 #include <propsys.h>
 #include <endpointvolume.h>
#endif

namespace clarus
{

/** What one program track wants done to its programs. */
struct TrackRoute
{
    juce::String output;     // device name to play on; empty = wherever Windows sends it
    float gainDb = 0.0f;     // the program's own volume, 0 dB = full
    bool mute = false;
    bool keepAudible = false;   // mute for the user only: the stream still needs its sound (see quietGain)
};

/** Windows captures a program after its own volume, so a program that is really
    muted is silent for the stream too. When only the user mutes it, it is turned
    down this far instead (-80 dB, not heard) and brought back up for the stream. */
constexpr float quietGain = 0.0001f;

/** How a track's "Plays on" stands. */
enum class RouteState
{
    none,          // nothing asked for
    moved,         // at least one running program plays on the chosen output
    waiting,       // none of its programs is running right now
    missing,       // no output with that name
    failed,        // Windows refused
    unsupported    // this Windows cannot move programs
};

/** Why a track's chosen output may stay silent although its programs were
    moved there: the output is muted or turned all the way down in Windows, or
    some programs still play somewhere else (they picked a device of their own
    and only follow after a restart). */
struct OutputCheck
{
    bool muted = false;
    int volume = -1;              // the output's Windows volume in %, -1 = unknown
    juce::StringArray elsewhere;  // programs on the track still playing on another output

    bool operator== (const OutputCheck& o) const { return muted == o.muted && volume == o.volume && elsewhere == o.elsewhere; }
    bool operator!= (const OutputCheck& o) const { return ! operator== (o); }
};

inline const char* routeStateName (RouteState s) noexcept
{
    switch (s)
    {
        case RouteState::moved:       return "moved";
        case RouteState::waiting:     return "waiting";
        case RouteState::missing:     return "missing";
        case RouteState::failed:      return "failed";
        case RouteState::unsupported: return "unsupported";
        case RouteState::none:        break;
    }
    return "";
}

#if JUCE_WINDOWS

namespace detail
{
    // Windows Runtime string and factory functions, loaded from combase.dll so
    // the build needs no extra library. An HSTRING is an opaque pointer.
    using HStr = void*;
    using CreateStringFn = HRESULT (WINAPI*) (const wchar_t*, UINT32, HStr*);
    using DeleteStringFn = HRESULT (WINAPI*) (HStr);
    using GetFactoryFn   = HRESULT (WINAPI*) (HStr, REFIID, void**);

    // IAudioPolicyConfigFactory, Windows 11 layout: IUnknown (3) + IInspectable (3)
    // + 19 methods Clarus does not use, then these three.
    using SetEndpointFn = HRESULT (STDMETHODCALLTYPE*) (void*, UINT32 pid, EDataFlow, ERole, HStr deviceId);
    using ClearAllFn    = HRESULT (STDMETHODCALLTYPE*) (void*);
    constexpr int setEndpointSlot = 25;
    constexpr int clearAllSlot    = 27;   // ClearAllPersistedApplicationDefaultEndpoints

    // {ab3d4648-e242-459f-b02f-541c70306324}
    constexpr GUID policyConfigIid { 0xab3d4648, 0xe242, 0x459f, { 0xb0, 0x2f, 0x54, 0x1c, 0x70, 0x30, 0x63, 0x24 } };

    // PKEY_Device_FriendlyName
    constexpr PROPERTYKEY friendlyNameKey { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };

    /** Starts COM on this thread for the length of one job. */
    struct ComScope
    {
        ComScope() : result (CoInitializeEx (nullptr, COINIT_MULTITHREADED)) {}
        ~ComScope() { if (SUCCEEDED (result)) CoUninitialize(); }
        HRESULT result;
    };
}

class AppRouter
{
public:
    AppRouter()
    {
        if (auto* combase = LoadLibraryW (L"combase.dll"))
        {
            createString = (detail::CreateStringFn) (void*) GetProcAddress (combase, "WindowsCreateString");
            deleteString = (detail::DeleteStringFn) (void*) GetProcAddress (combase, "WindowsDeleteString");
            getFactory   = (detail::GetFactoryFn)   (void*) GetProcAddress (combase, "RoGetActivationFactory");
        }

        detail::ComScope com;
        if (auto* factory = openPolicyConfig())
        {
            canMoveFlag = true;
            reinterpret_cast<IUnknown*> (factory)->Release();
        }

        loadJournal();
    }

    ~AppRouter() { restoreAll(); }

    /** True when this Windows lets Clarus move a program to another output. */
    bool canMove() const noexcept { return canMoveFlag; }

    /** Applies the tracks to the programs that are running now. `choices` says
        which program is on which track. Returns how each track's "Plays on" stands.

        `soundTrack` is the track System sound is on (-1 for none). Clarus's own
        window is never part of System sound (its volume, mute and Others hear
        leave it alone), but while it is on no track of its own it plays where
        System sound plays, so the quick mute sound is heard where everything
        else is, not on a Windows output nobody listens to. */
    std::array<RouteState, numAppTracks> update (const juce::Array<AppChoice>& choices,
                                                 const std::array<TrackRoute, numAppTracks>& tracks,
                                                 int soundTrack = -1)
    {
        std::array<RouteState, numAppTracks> states {};
        detail::ComScope com;

        auto trackOf = [&choices] (const juce::String& exe)
        {
            for (auto& c : choices)
                if (c.enabled && c.exe.equalsIgnoreCase (exe))
                    return juce::jlimit (0, numAppTracks - 1, c.track);
            return -1;
        };

        // Which output each track asks for, as a Windows device id
        std::array<std::wstring, numAppTracks> wantedId {};
        const auto endpoints = listEndpoints();
        for (int t = 0; t < numAppTracks; ++t)
        {
            if (tracks[(size_t) t].output.isEmpty())
                continue;

            if (! canMoveFlag)
            {
                states[(size_t) t] = RouteState::unsupported;
                continue;
            }

            for (auto& e : endpoints)
                if (e.name == tracks[(size_t) t].output)
                    wantedId[(size_t) t] = e.id;

            states[(size_t) t] = wantedId[(size_t) t].empty() ? RouteState::missing : RouteState::waiting;
        }

        // Every running program's sessions, on every output
        std::map<DWORD, int> seen;   // pid -> track (-1 = on none)
        std::map<DWORD, bool> follows;   // Clarus's window on no track: plays where System sound does
        forEachSession ([&] (DWORD pid, ISimpleAudioVolume* volume)
        {
            auto found = seen.find (pid);
            if (found == seen.end())
            {
                const auto exe = detail::exeNameOf (pid);
                found = seen.emplace (pid, trackOf (exe)).first;
                follows[pid] = found->second < 0 && soundTrack >= 0 && isClarusWindow (exe);

                if (touched.count (pid) == 0)
                    adopt (pid, touched[pid]);
            }

            const int t = found->second;
            auto& mine = touched[pid];

            if (t < 0)
                return;   // not on a track; put back below if Clarus changed it

            // Volume and mute: remember the program's own first, then turn it down
            // from there. A track at 0 dB that is not muted leaves the program alone.
            const auto& route = tracks[(size_t) t];

            if (route.gainDb >= -0.05f && ! route.mute)
            {
                if (mine.volumeSaved)
                {
                    volume->SetMasterVolume (mine.oldVolume, nullptr);
                    volume->SetMute (mine.oldMute ? TRUE : FALSE, nullptr);
                    mine.volumeSaved = false;
                }
                return;
            }

            float now = 1.0f;
            BOOL muted = FALSE;
            volume->GetMasterVolume (&now);
            volume->GetMute (&muted);

            if (! mine.volumeSaved)
            {
                mine.volumeSaved = true;
                mine.oldVolume = now;
                mine.oldMute = muted != FALSE;
            }

            // The fader turns the program down from its own volume, never past it
            const bool quiet = route.mute && route.keepAudible;
            const bool mute = route.mute && ! quiet;
            const float want = quiet ? mine.oldVolume * quietGain
                             : route.gainDb <= -60.0f ? 0.0f
                                                      : mine.oldVolume * juce::jmin (1.0f, juce::Decibels::decibelsToGain (route.gainDb));

            // Mute before the volume changes and unmute after, so nothing loud slips through
            if (mute && muted == FALSE)
                volume->SetMute (TRUE, nullptr);
            if (std::abs (now - want) > juce::jmin (0.002f, want * 0.01f))
                volume->SetMasterVolume (want, nullptr);
            if (! mute && muted != FALSE)
                volume->SetMute (FALSE, nullptr);
        });

        // Outputs: move the programs that are on a track with "Plays on" set
        for (auto& [pid, t] : seen)
        {
            auto& mine = touched[pid];
            const bool follow = follows[pid];
            const std::wstring want = t >= 0 ? wantedId[(size_t) t]
                                    : follow ? wantedId[(size_t) soundTrack] : std::wstring();

            if (want != mine.endpoint && (! want.empty() || mine.moved))
            {
                if (want.empty() ? moveBack (pid) : setEndpoint (pid, want))
                {
                    mine.endpoint = want;
                    mine.moved = ! want.empty();
                }
                else if (t >= 0 && ! want.empty())
                {
                    states[(size_t) t] = RouteState::failed;
                }
            }

            if (t >= 0 && ! want.empty() && mine.endpoint == want && states[(size_t) t] != RouteState::failed)
                states[(size_t) t] = RouteState::moved;

            if (t < 0 && follow)
                putBackVolume (pid, mine);   // only its output follows System sound
            else if (t < 0)
                putBack (pid, mine);
        }

        // Forget processes that have quit (put-back.json still remembers their program)
        for (auto it = touched.begin(); it != touched.end();)
            it = seen.count (it->first) ? std::next (it) : touched.erase (it);

        saveJournal();
        return states;
    }

    /** Looks at each track's chosen output: is it muted or at 0 % in Windows,
        and do the track's moved programs really play there now? Programs need
        a moment to switch, so one is only reported after two checks in a row. */
    std::array<OutputCheck, numAppTracks> checkOutputs (const juce::Array<AppChoice>& choices,
                                                        const std::array<TrackRoute, numAppTracks>& tracks)
    {
        std::array<OutputCheck, numAppTracks> checks {};
        if (! canMoveFlag)
            return checks;

        detail::ComScope com;
        std::array<std::wstring, numAppTracks> wantedId {};
        const auto endpoints = listEndpoints();

        IMMDeviceEnumerator* enumerator = nullptr;
        CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof (IMMDeviceEnumerator), (void**) &enumerator);

        for (int t = 0; t < numAppTracks; ++t)
        {
            const auto& output = tracks[(size_t) t].output;
            if (output.isEmpty())
                continue;

            for (auto& e : endpoints)
                if (e.name == output)
                    wantedId[(size_t) t] = e.id;

            IMMDevice* device = nullptr;
            IAudioEndpointVolume* volume = nullptr;
            if (enumerator != nullptr && ! wantedId[(size_t) t].empty()
                && SUCCEEDED (enumerator->GetDevice (wantedId[(size_t) t].c_str(), &device))
                && SUCCEEDED (device->Activate (__uuidof (IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**) &volume)))
            {
                BOOL muted = FALSE;
                float level = 1.0f;
                if (SUCCEEDED (volume->GetMute (&muted)))
                    checks[(size_t) t].muted = muted != FALSE;
                if (SUCCEEDED (volume->GetMasterVolumeLevelScalar (&level)))
                    checks[(size_t) t].volume = juce::roundToInt (level * 100.0f);
            }
            detail::release (volume);
            detail::release (device);
        }
        detail::release (enumerator);

        // Where each program's sound is playing right now (active sessions only)
        std::map<DWORD, std::vector<std::wstring>> playingOn;
        forEachActiveSession ([&] (DWORD pid, const std::wstring& deviceId) { playingOn[pid].push_back (deviceId); });

        std::map<DWORD, int> stillAway;
        for (auto& [pid, where] : playingOn)
        {
            const auto mine = touched.find (pid);
            if (mine == touched.end() || ! mine->second.moved)
                continue;

            const auto exe = detail::exeNameOf (pid);
            int t = -1;
            for (auto& c : choices)
                if (c.enabled && c.exe.equalsIgnoreCase (exe))
                    t = juce::jlimit (0, numAppTracks - 1, c.track);

            if (t < 0 || wantedId[(size_t) t].empty() || mine->second.endpoint != wantedId[(size_t) t])
                continue;

            if (std::find (where.begin(), where.end(), wantedId[(size_t) t]) != where.end())
                continue;   // plays on the chosen output (perhaps on another one too)

            const int strikes = (awayStrikes.count (pid) ? awayStrikes[pid] : 0) + 1;
            stillAway[pid] = strikes;
            if (strikes >= 2)
                checks[(size_t) t].elsewhere.addIfNotAlreadyThere (exe);
        }
        awayStrikes = stillAway;

        for (auto& c : checks)
            c.elsewhere.sort (true);
        return checks;
    }

    /** The same as Reset in Windows Settings > System > Sound > Volume mixer:
        every program, running or not, follows the Windows output again. This
        also reaches programs Clarus moved that were closed since, which can
        only be put back one by one once they run again. Running programs are
        first moved to the Windows output by name, so they follow at once. */
    bool resetAllOutputs()
    {
        detail::ComScope com;
        for (auto& [pid, mine] : touched)
            if (mine.moved)
                moveBack (pid);

        bool ok = false;
        if (auto* factory = openPolicyConfig())
        {
            auto clear = reinterpret_cast<detail::ClearAllFn> ((*reinterpret_cast<void***> (factory))[detail::clearAllSlot]);
            ok = SUCCEEDED (clear (factory));
            reinterpret_cast<IUnknown*> (factory)->Release();
        }

        for (auto& [pid, mine] : touched)
        {
            mine.moved = false;
            mine.endpoint.clear();
        }

        for (auto it = journal.begin(); it != journal.end();)
        {
            it->second.moved = false;
            it = it->second.volumeSaved ? std::next (it) : journal.erase (it);
        }
        saveJournal (true);
        return ok;
    }

    /** Puts every program Clarus changed back as it was. */
    void restoreAll()
    {
        if (touched.empty())
            return;

        detail::ComScope com;
        for (auto& [pid, mine] : touched)
            if (mine.moved && moveBack (pid))
                mine.moved = false;

        forEachSession ([this] (DWORD pid, ISimpleAudioVolume* volume)
        {
            auto found = touched.find (pid);
            if (found != touched.end() && found->second.volumeSaved)
            {
                volume->SetMasterVolume (found->second.oldVolume, nullptr);
                volume->SetMute (found->second.oldMute ? TRUE : FALSE, nullptr);
            }
        });

        for (auto& [pid, mine] : touched)
            mine.volumeSaved = false;

        saveJournal();
        touched.clear();
    }

private:
    struct Touched
    {
        juce::String path;       // the program's file, for put-back.json
        std::wstring endpoint;   // what Clarus set ("" = Windows decides, "?" = unknown, from put-back.json)
        bool moved = false;
        bool volumeSaved = false;
        float oldVolume = 1.0f;
        bool oldMute = false;
    };

    struct Endpoint { juce::String name; std::wstring id; };

    void* openPolicyConfig()
    {
        if (createString == nullptr || deleteString == nullptr || getFactory == nullptr)
            return nullptr;

        static constexpr wchar_t className[] = L"Windows.Media.Internal.AudioPolicyConfig";
        detail::HStr name = nullptr;
        void* factory = nullptr;

        if (SUCCEEDED (createString (className, (UINT32) (sizeof (className) / sizeof (wchar_t) - 1), &name)))
        {
            if (FAILED (getFactory (name, detail::policyConfigIid, &factory)))
                factory = nullptr;
            deleteString (name);
        }

        return factory;
    }

    /** Sends a program to an output by device id, for both roles. "" clears the
        setting, so the program follows the Windows output again (see moveBack). */
    bool setEndpoint (DWORD pid, const std::wstring& endpointId)
    {
        return setRole (pid, eConsole, endpointId) && setRole (pid, eMultimedia, endpointId);
    }

    /** Puts a moved program back on the Windows output. Clearing the setting
        alone only takes effect when the program next opens its sound, so a
        running program would stay on the output Clarus picked (and be silent
        if nothing plays there). So first move it to the output Windows uses
        right now, by name, which programs follow at once, then clear the
        setting so it follows Windows from then on. */
    bool moveBack (DWORD pid)
    {
        for (auto role : { eConsole, eMultimedia })
        {
            const auto now = defaultEndpoint (role);
            if (! now.empty())
                setRole (pid, role, now);
        }

        return setEndpoint (pid, {});
    }

    /** The output Windows uses for a role right now. */
    std::wstring defaultEndpoint (ERole role)
    {
        std::wstring result;
        IMMDeviceEnumerator* enumerator = nullptr;
        IMMDevice* device = nullptr;
        LPWSTR id = nullptr;

        if (SUCCEEDED (CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                         __uuidof (IMMDeviceEnumerator), (void**) &enumerator))
            && SUCCEEDED (enumerator->GetDefaultAudioEndpoint (eRender, role, &device))
            && SUCCEEDED (device->GetId (&id)))
            result = id;

        if (id != nullptr)
            CoTaskMemFree (id);
        detail::release (device);
        detail::release (enumerator);
        return result;
    }

    bool setRole (DWORD pid, ERole role, const std::wstring& endpointId)
    {
        auto* factory = openPolicyConfig();
        if (factory == nullptr)
            return false;

        detail::HStr id = nullptr;
        bool ok = true;

        if (! endpointId.empty())
        {
            const std::wstring full = L"\\\\?\\SWD#MMDEVAPI#" + endpointId + L"#{e6327cad-dcec-4949-ae8a-991e976a79d2}";
            ok = SUCCEEDED (createString (full.c_str(), (UINT32) full.size(), &id));
        }

        if (ok)
        {
            auto set = reinterpret_cast<detail::SetEndpointFn> ((*reinterpret_cast<void***> (factory))[detail::setEndpointSlot]);
            ok = SUCCEEDED (set (factory, (UINT32) pid, eRender, role, id));
        }

        if (id != nullptr)
            deleteString (id);

        reinterpret_cast<IUnknown*> (factory)->Release();
        return ok;
    }

    void putBack (DWORD pid, Touched& mine)
    {
        if (mine.moved && moveBack (pid))
        {
            mine.moved = false;
            mine.endpoint.clear();
        }

        putBackVolume (pid, mine);
    }

    void putBackVolume (DWORD pid, Touched& mine)
    {
        if (mine.volumeSaved)
        {
            const float oldVolume = mine.oldVolume;
            const bool oldMute = mine.oldMute;
            mine.volumeSaved = false;

            forEachSession ([&] (DWORD p, ISimpleAudioVolume* volume)
            {
                if (p == pid)
                {
                    volume->SetMasterVolume (oldVolume, nullptr);
                    volume->SetMute (oldMute ? TRUE : FALSE, nullptr);
                }
            });
        }
    }

    /** Active outputs: their names (as the device lists show them) and Windows ids. */
    std::vector<Endpoint> listEndpoints()
    {
        std::vector<Endpoint> list;
        IMMDeviceEnumerator* enumerator = nullptr;
        IMMDeviceCollection* devices = nullptr;

        if (SUCCEEDED (CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                         __uuidof (IMMDeviceEnumerator), (void**) &enumerator))
            && SUCCEEDED (enumerator->EnumAudioEndpoints (eRender, DEVICE_STATE_ACTIVE, &devices)))
        {
            UINT count = 0;
            devices->GetCount (&count);

            for (UINT i = 0; i < count; ++i)
            {
                IMMDevice* device = nullptr;
                IPropertyStore* props = nullptr;
                LPWSTR id = nullptr;

                if (SUCCEEDED (devices->Item (i, &device))
                    && SUCCEEDED (device->GetId (&id))
                    && SUCCEEDED (device->OpenPropertyStore (STGM_READ, &props)))
                {
                    PROPVARIANT value;
                    PropVariantInit (&value);

                    if (SUCCEEDED (props->GetValue (detail::friendlyNameKey, &value)) && value.vt == VT_LPWSTR)
                        list.push_back ({ juce::String (value.pwszVal), std::wstring (id) });

                    PropVariantClear (&value);
                }

                if (id != nullptr)
                    CoTaskMemFree (id);
                detail::release (props);
                detail::release (device);
            }
        }

        detail::release (devices);
        detail::release (enumerator);
        return list;
    }

    /** Calls fn (pid, volume) for every program's audio session on every active output. */
    template <typename Fn>
    void forEachSession (Fn&& fn)
    {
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
                        ISimpleAudioVolume* volume = nullptr;
                        DWORD pid = 0;

                        if (SUCCEEDED (sessions->GetSession (s, &control))
                            && SUCCEEDED (control->QueryInterface (__uuidof (IAudioSessionControl2), (void**) &control2))
                            && control2->IsSystemSoundsSession() != S_OK
                            && SUCCEEDED (control2->GetProcessId (&pid))
                            && pid != 0 && pid != self
                            && SUCCEEDED (control->QueryInterface (__uuidof (ISimpleAudioVolume), (void**) &volume)))
                        {
                            fn (pid, volume);
                        }

                        detail::release (volume);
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
    }

    /** Calls fn (pid, device id) for every program session that is playing now. */
    template <typename Fn>
    void forEachActiveSession (Fn&& fn)
    {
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
                LPWSTR deviceId = nullptr;

                if (SUCCEEDED (devices->Item (d, &device))
                    && SUCCEEDED (device->GetId (&deviceId))
                    && SUCCEEDED (device->Activate (__uuidof (IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**) &manager))
                    && SUCCEEDED (manager->GetSessionEnumerator (&sessions)))
                {
                    const std::wstring id (deviceId);
                    int sessionCount = 0;
                    sessions->GetCount (&sessionCount);

                    for (int s = 0; s < sessionCount; ++s)
                    {
                        IAudioSessionControl* control = nullptr;
                        IAudioSessionControl2* control2 = nullptr;
                        AudioSessionState sessionState = AudioSessionStateInactive;
                        DWORD pid = 0;

                        if (SUCCEEDED (sessions->GetSession (s, &control))
                            && SUCCEEDED (control->GetState (&sessionState))
                            && sessionState == AudioSessionStateActive
                            && SUCCEEDED (control->QueryInterface (__uuidof (IAudioSessionControl2), (void**) &control2))
                            && control2->IsSystemSoundsSession() != S_OK
                            && SUCCEEDED (control2->GetProcessId (&pid))
                            && pid != 0 && pid != self)
                        {
                            fn (pid, id);
                        }

                        detail::release (control2);
                        detail::release (control);
                    }
                }

                if (deviceId != nullptr)
                    CoTaskMemFree (deviceId);
                detail::release (sessions);
                detail::release (manager);
                detail::release (device);
            }
        }

        detail::release (devices);
        detail::release (enumerator);
    }

    //==============================================================================
    // put-back.json: what Clarus changed, per program file, so a crash or a
    // killed Clarus does not leave programs moved or turned down for good.

    struct Saved { bool moved = false, volumeSaved = false; float oldVolume = 1.0f; bool oldMute = false; };

    static juce::File journalFile()
    {
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                   .getChildFile ("Clarus").getChildFile ("put-back.json");
    }

    static juce::String pathOf (DWORD pid)
    {
        juce::String path;
        if (HANDLE process = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
        {
            wchar_t buffer[1024];
            DWORD size = (DWORD) juce::numElementsInArray (buffer);
            if (QueryFullProcessImageNameW (process, 0, buffer, &size))
                path = juce::String (buffer).toLowerCase();
            CloseHandle (process);
        }
        return path;
    }

    /** A process seen for the first time: if Clarus changed its program before
        and never put it back, take over that record, so it is put back now (or
        later) and the program's real volume is the one remembered. */
    void adopt (DWORD pid, Touched& mine)
    {
        mine.path = pathOf (pid);
        const auto found = journal.find (mine.path);
        if (mine.path.isEmpty() || found == journal.end())
            return;

        mine.moved = found->second.moved;
        mine.endpoint = mine.moved ? L"?" : L"";
        mine.volumeSaved = found->second.volumeSaved;
        mine.oldVolume = found->second.oldVolume;
        mine.oldMute = found->second.oldMute;
    }

    void loadJournal()
    {
        const auto parsed = juce::JSON::parse (journalFile());
        if (auto* object = parsed.getDynamicObject())
            for (auto& entry : object->getProperties())
            {
                Saved saved;
                saved.moved = (bool) entry.value["moved"];
                saved.volumeSaved = (bool) entry.value["volumeSaved"];
                saved.oldVolume = juce::jlimit (0.0f, 1.0f, (float) (double) entry.value["oldVolume"]);
                saved.oldMute = (bool) entry.value["oldMute"];
                if (saved.moved || saved.volumeSaved)
                    journal[entry.name.toString()] = saved;
            }
    }

    void saveJournal (bool force = false)
    {
        // Programs running now: what Clarus holds for them replaces the record
        std::map<juce::String, Saved> now;
        std::map<juce::String, bool> running;
        for (auto& [pid, mine] : touched)
        {
            if (mine.path.isEmpty())
                continue;
            running[mine.path] = true;
            if ((mine.moved || mine.volumeSaved) && now.count (mine.path) == 0)
                now[mine.path] = { mine.moved, mine.volumeSaved, mine.oldVolume, mine.oldMute };
        }

        auto next = journal;
        for (auto& [path, isRunning] : running)
        {
            juce::ignoreUnused (isRunning);
            if (now.count (path) != 0) next[path] = now[path];
            else                       next.erase (path);
        }

        if (! force && next.size() == journal.size()
            && std::equal (next.begin(), next.end(), journal.begin(), [] (auto& a, auto& b)
               { return a.first == b.first && a.second.moved == b.second.moved && a.second.volumeSaved == b.second.volumeSaved
                     && a.second.oldVolume == b.second.oldVolume && a.second.oldMute == b.second.oldMute; }))
            return;   // nothing changed

        journal = next;
        auto* object = new juce::DynamicObject();
        for (auto& [path, saved] : journal)
        {
            auto* item = new juce::DynamicObject();
            item->setProperty ("moved", saved.moved);
            item->setProperty ("volumeSaved", saved.volumeSaved);
            item->setProperty ("oldVolume", saved.oldVolume);
            item->setProperty ("oldMute", saved.oldMute);
            object->setProperty (juce::Identifier (path), juce::var (item));
        }

        const auto file = journalFile();
        file.getParentDirectory().createDirectory();
        if (journal.empty()) file.deleteFile();
        else                 file.replaceWithText (juce::JSON::toString (juce::var (object)));
    }

    detail::CreateStringFn createString = nullptr;
    detail::DeleteStringFn deleteString = nullptr;
    detail::GetFactoryFn getFactory = nullptr;
    bool canMoveFlag = false;
    std::map<DWORD, Touched> touched;
    std::map<juce::String, Saved> journal;
    std::map<DWORD, int> awayStrikes;   // checks in a row a moved program still played elsewhere
};

#else   // not Windows ===========================================================

class AppRouter
{
public:
    bool canMove() const noexcept { return false; }
    std::array<RouteState, numAppTracks> update (const juce::Array<AppChoice>&,
                                                 const std::array<TrackRoute, numAppTracks>& tracks,
                                                 int = -1)
    {
        std::array<RouteState, numAppTracks> states {};
        for (size_t t = 0; t < tracks.size(); ++t)
            if (tracks[t].output.isNotEmpty())
                states[t] = RouteState::unsupported;
        return states;
    }
    std::array<OutputCheck, numAppTracks> checkOutputs (const juce::Array<AppChoice>&, const std::array<TrackRoute, numAppTracks>&) { return {}; }
    bool resetAllOutputs() { return false; }
    void restoreAll() {}
};

#endif

} // namespace clarus
