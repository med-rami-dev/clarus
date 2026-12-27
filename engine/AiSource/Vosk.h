// Vosk (Apache 2.0) loaded at run time from libvosk.dll / libvosk.so, which
// Clarus downloads with the first command language. Only the handful of C
// functions we need.
#pragma once
#include <string>
#if defined(_WIN32)
 #include <windows.h>
#else
 #include <dlfcn.h>
#endif

namespace vosk {

struct Api {
    void* (*model_new)(const char*) = nullptr;
    void  (*model_free)(void*) = nullptr;
    void* (*rec_new_grm)(void*, float, const char*) = nullptr;
    void  (*rec_free)(void*) = nullptr;
    int   (*accept_f)(void*, const float*, int) = nullptr;
    const char* (*final_result)(void*) = nullptr;
    const char* (*partial_result)(void*) = nullptr;
    void  (*reset)(void*) = nullptr;
    void  (*set_log_level)(int) = nullptr;
    void  (*set_max_alternatives)(void*, int) = nullptr;
    void  (*set_words)(void*, int) = nullptr;
    int   (*find_word)(void*, const char*) = nullptr;   // -1 if the model doesn't know the word
    bool ok = false;

    bool load(const std::string& dir, std::string& err)
    {
        if (ok) return true;
#if defined(_WIN32)
        // its MinGW runtime DLLs sit next to it
        SetDllDirectoryA(dir.c_str());
        HMODULE h = LoadLibraryA((dir + "\\libvosk.dll").c_str());
        SetDllDirectoryA(nullptr);
        if (!h) { err = "could not load libvosk.dll"; return false; }
        auto sym = [&](const char* n) { return (void*)GetProcAddress(h, n); };
#else
        void* h = dlopen((dir + "/libvosk.so").c_str(), RTLD_NOW);
        if (!h) { err = std::string("could not load libvosk.so: ") + dlerror(); return false; }
        auto sym = [&](const char* n) { return dlsym(h, n); };
#endif
        model_new = (decltype(model_new))sym("vosk_model_new");
        model_free = (decltype(model_free))sym("vosk_model_free");
        rec_new_grm = (decltype(rec_new_grm))sym("vosk_recognizer_new_grm");
        rec_free = (decltype(rec_free))sym("vosk_recognizer_free");
        accept_f = (decltype(accept_f))sym("vosk_recognizer_accept_waveform_f");
        final_result = (decltype(final_result))sym("vosk_recognizer_final_result");
        partial_result = (decltype(partial_result))sym("vosk_recognizer_partial_result");
        reset = (decltype(reset))sym("vosk_recognizer_reset");
        set_log_level = (decltype(set_log_level))sym("vosk_set_log_level");
        set_max_alternatives = (decltype(set_max_alternatives))sym("vosk_recognizer_set_max_alternatives");
        set_words = (decltype(set_words))sym("vosk_recognizer_set_words");
        find_word = (decltype(find_word))sym("vosk_model_find_word");
        ok = model_new && model_free && rec_new_grm && rec_free && accept_f && final_result && reset;
        if (!ok) err = "libvosk is missing functions";
        else if (set_log_level) set_log_level(-1);
        return ok;
    }
};

inline Api& api() { static Api a; return a; }

} // namespace vosk
