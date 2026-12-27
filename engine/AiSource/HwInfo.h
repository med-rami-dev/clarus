// What this PC has: RAM, CPU, graphics cards and their memory. Clarus uses it
// to suggest models and to warn (never to block) when a choice looks too heavy.
#pragma once
#include <juce_core/juce_core.h>
#include <thread>
#if JUCE_WINDOWS
 #include <windows.h>
 #include <dxgi.h>
 #include <intrin.h>
#else
 #include <cpuid.h>
#endif

namespace hw {

inline juce::String vendorName(unsigned id)
{
    switch (id) {
        case 0x10DE: return "nvidia";
        case 0x1002: case 0x1022: return "amd";
        case 0x8086: return "intel";
        default: return "other";
    }
}

inline void cpuid(int leaf, int sub, unsigned r[4])
{
#if JUCE_WINDOWS
    int a[4]; __cpuidex(a, leaf, sub); for (int i = 0; i < 4; ++i) r[i] = (unsigned)a[i];
#else
    __cpuid_count(leaf, sub, r[0], r[1], r[2], r[3]);
#endif
}

inline juce::var detect()
{
    auto* o = new juce::DynamicObject();
    // CPU
    unsigned r[4];
    char brand[49] = {};
    cpuid(0x80000000, 0, r);
    if (r[0] >= 0x80000004)
        for (int i = 0; i < 3; ++i) { cpuid(0x80000002 + i, 0, r); memcpy(brand + i * 16, r, 16); }
    cpuid(1, 0, r);
    const bool osxsave = (r[2] >> 27) & 1, avx = (r[2] >> 28) & 1, fma = (r[2] >> 12) & 1;
    bool avx2 = false;
    if (osxsave && avx) {
#if JUCE_WINDOWS
        const unsigned long long xcr = _xgetbv(0);
#else
        unsigned lo, hi; __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
        const unsigned long long xcr = ((unsigned long long)hi << 32) | lo;
#endif
        if ((xcr & 6) == 6) { cpuid(7, 0, r); avx2 = (r[1] >> 5) & 1; }
    }
    o->setProperty("cpu", juce::String(brand).trim());
    o->setProperty("threads", (int)std::thread::hardware_concurrency());
    o->setProperty("cores", juce::SystemStats::getNumPhysicalCpus());
    o->setProperty("avx2", avx2 && fma);
    o->setProperty("ramMB", juce::SystemStats::getMemorySizeInMegabytes());

    juce::Array<juce::var> gpus;
#if JUCE_WINDOWS
    IDXGIFactory1* f = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f))) {
        IDXGIAdapter1* a = nullptr;
        for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 d;
            if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                auto* g = new juce::DynamicObject();
                g->setProperty("name", juce::String(d.Description));
                g->setProperty("vendor", vendorName(d.VendorId));
                g->setProperty("vramMB", (juce::int64)(d.DedicatedVideoMemory / (1024 * 1024)));
                // integrated graphics have little or no memory of their own
                g->setProperty("integrated", d.DedicatedVideoMemory < (size_t)600 * 1024 * 1024);
                gpus.add(juce::var(g));
            }
            a->Release();
        }
        f->Release();
    }
#else
    for (auto& card : juce::File("/sys/class/drm").findChildFiles(juce::File::findDirectories, false, "card?")) {
        auto dev = card.getChildFile("device");
        auto ven = dev.getChildFile("vendor").loadFileAsString().trim();
        if (ven.isEmpty()) continue;
        auto* g = new juce::DynamicObject();
        g->setProperty("name", card.getFileName());
        g->setProperty("vendor", vendorName((unsigned)ven.getHexValue32()));
        auto vram = dev.getChildFile("mem_info_vram_total").loadFileAsString().trim().getLargeIntValue() / (1024 * 1024);
        g->setProperty("vramMB", vram);
        g->setProperty("integrated", vram < 600);
        gpus.add(juce::var(g));
    }
#endif
    o->setProperty("gpus", gpus);
    return juce::var(o);
}

} // namespace hw
