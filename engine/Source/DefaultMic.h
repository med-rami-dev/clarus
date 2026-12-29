/*
  Clarus - makes the virtual mic the Windows default mic while Clarus is on.

  Programs whose microphone is set to "Default" then use the Clarus mic without
  being set up one by one. Windows has no documented way for a program to change
  the default device; this uses IPolicyConfig, the undocumented interface other
  sound switchers use too.

  With Clarus off the virtual mic is silent, so the mic that was the default
  before is put back when Clarus is switched off and when it closes. It is also
  written to default-mic.json: after a crash, the next start knows which mic to
  put back. A default the user picked in Windows meanwhile is left alone.

  The window decides when (syncDefaultMic in renderer.js; Settings > Virtual mic
  switches it off). Everything here runs on the control thread.
*/

#pragma once

#include "CableNames.h"

#include <array>
#include <memory>

namespace clarus
{

/** What DefaultMic needs from Windows (a stand-in replaces it in tests).
    Devices are Windows endpoint ids; roles are ERole: console, multimedia, communications. */
struct MicSystem
{
    virtual ~MicSystem() = default;
    virtual juce::String cable() = 0;                 // the virtual mic, empty = not installed
    virtual juce::String current (int role) = 0;      // the default mic, empty = none
    virtual bool isActive (const juce::String& id) = 0;
    virtual juce::String otherMic() = 0;              // any working mic that is not the virtual one
    virtual bool set (int role, const juce::String& id) = 0;
};

class DefaultMic
{
public:
    static constexpr int numRoles = 3;

    DefaultMic (std::unique_ptr<MicSystem> systemToUse, juce::File journalToUse)
        : system (std::move (systemToUse)), journal (std::move (journalToUse))
    {
        const auto saved = juce::JSON::parse (journal);
        if (auto* list = saved["before"].getArray())
            for (int r = 0; r < numRoles && r < list->size(); ++r)
                before[(size_t) r] = (*list)[r].toString();
    }

    ~DefaultMic() { restore(); }

    static juce::File journalFile()
    {
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                   .getChildFile ("Clarus").getChildFile ("default-mic.json");
    }

    bool isInstalled()  { return system->cable().isNotEmpty(); }

    /** True when programs set to "Default" get the virtual mic. */
    bool isDefault()
    {
        const auto cable = system->cable();
        if (cable.isEmpty()) return false;
        for (int r = 0; r < numRoles; ++r)
            if (system->current (r) != cable) return false;
        return true;
    }

    /** Makes the virtual mic the default. False if it is missing or Windows refused. */
    bool use()
    {
        const auto cable = system->cable();
        if (cable.isEmpty()) return false;

        // Written down before anything changes, so a crash halfway can be undone too
        for (int r = 0; r < numRoles; ++r)
            if (const auto now = system->current (r); now.isNotEmpty() && now != cable)
                before[(size_t) r] = now;
        save();

        for (int r = 0; r < numRoles; ++r)
            if (system->current (r) != cable && ! system->set (r, cable))
            {
                restore();
                return false;
            }
        return true;
    }

    /** Puts back what use() changed. False if Windows refused (it is tried again next time). */
    bool restore()
    {
        const auto cable = system->cable();
        bool ok = true;
        for (int r = 0; r < numRoles; ++r)
        {
            auto& old = before[(size_t) r];
            if (old.isEmpty()) continue;

            if (cable.isNotEmpty() && system->current (r) == cable)
            {
                // Unplugged since then: any real mic is better than a silent one
                const auto target = system->isActive (old) ? old : system->otherMic();
                if (target.isNotEmpty() && ! system->set (r, target)) { ok = false; continue; }
            }
            old = {};
        }
        save();
        return ok;
    }

private:
    void save()
    {
        juce::Array<juce::var> list;
        bool any = false;
        for (auto& id : before) { list.add (id); any = any || id.isNotEmpty(); }
        if (! any) { journal.deleteFile(); return; }

        auto* object = new juce::DynamicObject();
        const juce::var content (object);
        object->setProperty ("before", list);
        journal.getParentDirectory().createDirectory();
        journal.replaceWithText (juce::JSON::toString (content));
    }

    std::unique_ptr<MicSystem> system;
    juce::File journal;
    std::array<juce::String, (size_t) numRoles> before;   // the default mic of each role before Clarus changed it
};

#if JUCE_WINDOWS

class WindowsMicSystem final : public MicSystem
{
public:
    WindowsMicSystem() : com (CoInitializeEx (nullptr, COINIT_MULTITHREADED)) {}
    ~WindowsMicSystem() override { if (SUCCEEDED (com)) CoUninitialize(); }

    juce::String cable() override    { return find (true); }
    juce::String otherMic() override { return find (false); }

    juce::String current (int role) override
    {
        cablenames::Releaser<IMMDeviceEnumerator> all;
        cablenames::Releaser<IMMDevice> device;
        if (! enumerator (all) || FAILED (all.p->GetDefaultAudioEndpoint (eCapture, (ERole) role, &device.p)))
            return {};
        return idOf (device.p);
    }

    bool isActive (const juce::String& id) override
    {
        cablenames::Releaser<IMMDeviceEnumerator> all;
        cablenames::Releaser<IMMDevice> device;
        DWORD state = 0;
        return enumerator (all) && SUCCEEDED (all.p->GetDevice (id.toWideCharPointer(), &device.p))
            && SUCCEEDED (device.p->GetState (&state)) && state == DEVICE_STATE_ACTIVE;
    }

    bool set (int role, const juce::String& id) override
    {
        // CPolicyConfigClient and IPolicyConfig: IUnknown (3) + 10 methods Clarus does not use, then SetDefaultEndpoint
        static constexpr GUID classId     { 0x870af99c, 0x171d, 0x4f9e, { 0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9 } };
        static constexpr GUID interfaceId { 0xf8679f50, 0x850a, 0x41cf, { 0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8 } };
        static constexpr int setDefaultSlot = 13;
        using SetDefaultFn = HRESULT (STDMETHODCALLTYPE*) (void*, LPCWSTR, ERole);

        cablenames::Releaser<IUnknown> policy;
        if (FAILED (CoCreateInstance (classId, nullptr, CLSCTX_ALL, interfaceId, (void**) &policy.p)) || policy.p == nullptr)
            return false;
        auto** methods = *reinterpret_cast<void***> (policy.p);
        return SUCCEEDED (reinterpret_cast<SetDefaultFn> (methods[setDefaultSlot]) (policy.p, id.toWideCharPointer(), (ERole) role));
    }

private:
    static bool enumerator (cablenames::Releaser<IMMDeviceEnumerator>& e)
    {
        return SUCCEEDED (CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                            __uuidof (IMMDeviceEnumerator), (void**) &e.p));
    }

    static juce::String idOf (IMMDevice* device)
    {
        LPWSTR text = nullptr;
        if (FAILED (device->GetId (&text)) || text == nullptr) return {};
        const juce::String id (text);
        CoTaskMemFree (text);
        return id;
    }

    /** The first working mic that is (or is not) the main VB-Cable, see CableNames.h. */
    static juce::String find (bool wantCable)
    {
        cablenames::Releaser<IMMDeviceEnumerator> all;
        cablenames::Releaser<IMMDeviceCollection> devices;
        UINT count = 0;
        if (! enumerator (all) || FAILED (all.p->EnumAudioEndpoints (eCapture, DEVICE_STATE_ACTIVE, &devices.p))
            || FAILED (devices.p->GetCount (&count)))
            return {};

        for (UINT i = 0; i < count; ++i)
        {
            cablenames::Releaser<IMMDevice> device;
            cablenames::Releaser<IPropertyStore> store;
            if (FAILED (devices.p->Item (i, &device.p)) || FAILED (device.p->OpenPropertyStore (STGM_READ, &store.p)))
                continue;
            const bool isCable = cablenames::readString (store.p, cablenames::interfaceFriendly).equalsIgnoreCase ("VB-Audio Virtual Cable");
            if (isCable == wantCable)
                return idOf (device.p);
        }
        return {};
    }

    HRESULT com;
};

#elif ! JUCE_LINUX   // Linux: PulseMicSystem in PulseAudio.h

struct WindowsMicSystem final : MicSystem
{
    juce::String cable() override { return {}; }
    juce::String current (int) override { return {}; }
    bool isActive (const juce::String&) override { return false; }
    juce::String otherMic() override { return {}; }
    bool set (int, const juce::String&) override { return false; }
};

#endif

} // namespace clarus
