/*
  Clarus - gives the VB-Cable devices friendlier names in Windows.

  VB-Cable shows up as "CABLE Input" (a playback device, where Clarus sends
  the cleaned voice) and "CABLE Output" (a recording device, the one games
  and Discord pick as their microphone). This renames them to "Clarus Send"
  and "Clarus Mic", or back to the original names.

  It changes the same "Name" field you can edit yourself in the Windows Sound
  control panel (Properties > General). Only the name changes: the driver,
  its settings and any app that already uses the device are not affected.
  Some apps add the driver name in brackets, so they may still show
  "Clarus Mic (VB-Audio Virtual Cable)".

  Windows only allows this with administrator rights, so the app runs the
  engine as "clarus_engine --rename-cable" (or "--restore-cable") through a
  Windows permission prompt.

  Exit codes: 0 renamed, 2 VB-Cable not found, 3 not allowed (no admin
  rights), 4 other error.
*/

#pragma once

#include <juce_core/juce_core.h>

#if JUCE_WINDOWS

#include <windows.h>
#include <mmdeviceapi.h>
#include <propsys.h>

namespace clarus
{

namespace cablenames
{
    // Written out here so no extra Windows SDK library is needed
    static const PROPERTYKEY deviceDesc          = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 2 };
    static const PROPERTYKEY interfaceFriendly   = { { 0x026e516e, 0xb814, 0x414b, { 0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22 } }, 2 };

    template <typename T> struct Releaser { T* p = nullptr; ~Releaser() { if (p) p->Release(); } };

    inline juce::String readString (IPropertyStore* store, const PROPERTYKEY& key)
    {
        PROPVARIANT value;
        PropVariantInit (&value);
        juce::String result;

        if (SUCCEEDED (store->GetValue (key, &value)) && value.vt == VT_LPWSTR && value.pwszVal != nullptr)
            result = juce::String (value.pwszVal);

        PropVariantClear (&value);
        return result;
    }
}

/** Renames (or restores) the two VB-Cable endpoints. Returns an exit code, see above. */
inline int renameCableDevices (bool restore)
{
    using namespace cablenames;

    const HRESULT init = CoInitializeEx (nullptr, COINIT_MULTITHREADED);
    if (FAILED (init) && init != RPC_E_CHANGED_MODE)
        return 4;

    int renamed = 0, denied = 0, failed = 0;

    {
        Releaser<IMMDeviceEnumerator> enumerator;
        if (FAILED (CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                      __uuidof (IMMDeviceEnumerator), (void**) &enumerator.p)))
            return 4;

        for (const EDataFlow flow : { eRender, eCapture })
        {
            Releaser<IMMDeviceCollection> devices;
            if (FAILED (enumerator.p->EnumAudioEndpoints (flow, DEVICE_STATE_ACTIVE | DEVICE_STATE_DISABLED, &devices.p)))
                continue;

            UINT count = 0;
            devices.p->GetCount (&count);

            for (UINT i = 0; i < count; ++i)
            {
                Releaser<IMMDevice> device;
                if (FAILED (devices.p->Item (i, &device.p)))
                    continue;

                juce::String driverName;
                {
                    Releaser<IPropertyStore> store;
                    if (FAILED (device.p->OpenPropertyStore (STGM_READ, &store.p)))
                        continue;
                    driverName = readString (store.p, interfaceFriendly);
                }

                // Only the main VB-Cable, not Voicemeeter or the paid extra cables (A/B/C/D)
                if (! driverName.equalsIgnoreCase ("VB-Audio Virtual Cable"))
                    continue;

                const juce::String name = flow == eCapture ? (restore ? "CABLE Output" : "Clarus Mic")
                                                           : (restore ? "CABLE Input"  : "Clarus Send");

                Releaser<IPropertyStore> writable;
                const HRESULT open = device.p->OpenPropertyStore (STGM_READWRITE, &writable.p);
                if (open == E_ACCESSDENIED) { ++denied; continue; }
                if (FAILED (open))          { ++failed; continue; }

                PROPVARIANT value;
                PropVariantInit (&value);
                value.vt = VT_LPWSTR;
                value.pwszVal = const_cast<LPWSTR> (name.toWideCharPointer());

                const HRESULT set = writable.p->SetValue (deviceDesc, value);
                if (set == E_ACCESSDENIED)                         { ++denied; continue; }
                if (FAILED (set) || FAILED (writable.p->Commit())) { ++failed; continue; }
                ++renamed;
            }
        }
    }

    if (SUCCEEDED (init))
        CoUninitialize();

    if (renamed > 0) return 0;
    if (denied > 0)  return 3;
    if (failed > 0)  return 4;
    return 2;
}

} // namespace clarus

#else

namespace clarus
{
inline int renameCableDevices (bool) { return 2; }
}

#endif
