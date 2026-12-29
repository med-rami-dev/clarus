cmake_minimum_required(VERSION 3.22)
project(ClarusEngine VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# JUCE: use a local copy if JUCE_DIR_OVERRIDE is given, otherwise download it.
set(JUCE_DIR_OVERRIDE "" CACHE PATH "Path to an existing JUCE checkout (optional)")

if(JUCE_DIR_OVERRIDE)
    add_subdirectory(${JUCE_DIR_OVERRIDE} juce EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    FetchContent_Declare(juce
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG        8.0.4
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(juce)
endif()

# RNNoise (voice-model noise reduction), bundled in thirdparty/ - see CLARUS-NOTES.txt there
set(RNNOISE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/rnnoise)
add_library(rnnoise STATIC
    ${RNNOISE_DIR}/src/celt_lpc.c
    ${RNNOISE_DIR}/src/denoise.c
    ${RNNOISE_DIR}/src/kiss_fft.c
    ${RNNOISE_DIR}/src/pitch.c
    ${RNNOISE_DIR}/src/rnn.c
    ${RNNOISE_DIR}/src/rnn_data.c)
target_include_directories(rnnoise PUBLIC ${RNNOISE_DIR}/include)
target_compile_definitions(rnnoise PRIVATE RNNOISE_BUILD _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
set_target_properties(rnnoise PROPERTIES C_STANDARD 99)

# PRODUCT_NAME and COMPANY_NAME go into the exe's version info, which Task
# Manager shows; the file itself stays clarus_engine.exe.
juce_add_console_app(clarus_engine
    PRODUCT_NAME "Clarus"
    COMPANY_NAME "Clarus"
    VERSION ${PROJECT_VERSION})

target_sources(clarus_engine PRIVATE Source/Main.cpp)

target_compile_definitions(clarus_engine PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_WASAPI=1
    JUCE_DIRECTSOUND=0
    JUCE_ASIO=0)

# Capturing the sound of other programs uses ActivateAudioInterfaceAsync
if(WIN32)
    target_link_libraries(clarus_engine PRIVATE mmdevapi ole32)   # ole32: renaming the VB-Cable devices
endif()

# Linux: PipeWire or PulseAudio through libpulse (Source/PulseAudio.h). JUCE's own ALSA
# and JACK backends are not used.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(PULSE REQUIRED IMPORTED_TARGET libpulse)
    target_link_libraries(clarus_engine PRIVATE PkgConfig::PULSE)
    target_compile_definitions(clarus_engine PRIVATE JUCE_ALSA=0 JUCE_JACK=0)
endif()

# DeepFilterNet (the "High quality" noise removal) is a separate library that the
# engine loads at run time, built from Rust. A ready-built clarus_df.dll is in
# thirdparty/deepfilternet/bin; see CLARUS-NOTES.txt there to rebuild it. It is
# copied next to clarus_engine.exe. Without it Clarus runs as before, RNNoise only.
set(CLARUS_DF_DIR ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/deepfilternet/bin)
if(WIN32)
    set(CLARUS_DF_LIB ${CLARUS_DF_DIR}/clarus_df.dll)
else()
    set(CLARUS_DF_LIB ${CLARUS_DF_DIR}/libclarus_df.so)
endif()
if(EXISTS ${CLARUS_DF_LIB})
    add_custom_command(TARGET clarus_engine POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CLARUS_DF_LIB} $<TARGET_FILE_DIR:clarus_engine>)
endif()

# AI voices (RVC): rvc-native (MIT) in its own library, loaded at run time. Windows:
# clarus_rvc.dll, built with MinGW; Linux: libclarus_rvc.so, from build-so.sh (see
# thirdparty/rvc-native/CLARUS-NOTES.txt).
# Copied next to clarus_engine.exe; without it the AI voices just say they can't start.
set(CLARUS_RVC_LIB ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/rvc-native/bin/clarus_rvc.dll)
if(NOT WIN32)
    set(CLARUS_RVC_LIB ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/rvc-native/bin/libclarus_rvc.so)
endif()
if(EXISTS ${CLARUS_RVC_LIB})
    add_custom_command(TARGET clarus_engine POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CLARUS_RVC_LIB} $<TARGET_FILE_DIR:clarus_engine>)
endif()
target_include_directories(clarus_engine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/rvc-native/include)

target_link_libraries(clarus_engine
    PRIVATE
        rnnoise
        juce::juce_core
        juce::juce_events
        juce::juce_audio_basics
        juce::juce_audio_devices
        juce::juce_audio_formats
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

#==============================================================================
# clarus_ai: live captions (Silero VAD + whisper.cpp) and voice commands
# (the "Clarus" wake word + Vosk). A separate helper so the audio engine never
# waits on AI work. Vosk is loaded at run time (downloaded with the first
# command language). whisper.cpp is vendored in thirdparty/whisper.cpp (MIT).
#
# GPU: -DCLARUS_AI_VULKAN=ON builds whisper.cpp with ggml's Vulkan backend
# (NVIDIA, AMD and Intel). With GGML_BACKEND_DL the CPU and Vulkan parts are
# separate DLLs, so a PC without Vulkan just uses the CPU, and the CPU part is
# built for several instruction sets (old CPUs without AVX2 still work).
# The AI helper for live captions and voice commands. One build per CPU level,
# each in its own build folder (the release workflow builds all three):
#   avx2   -> clarus_ai         most PCs from 2013 on (Intel Haswell, AMD Ryzen)
#   compat -> clarus_ai_compat  older CPUs without AVX2; 2 to 3 times slower
#   vulkan -> clarus_ai_vulkan  speech to text on the graphics card (NVIDIA, AMD,
#                               Intel); downloaded only when you turn the GPU on
option(CLARUS_AI "Build the clarus_ai helper" ON)
set(CLARUS_AI_LEVEL "avx2" CACHE STRING "avx2, compat or vulkan")
if(CLARUS_AI)
    set(WHISPER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(WHISPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(WHISPER_BUILD_SERVER OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
    if(CLARUS_AI_LEVEL STREQUAL "compat")
        foreach(f GGML_AVX GGML_AVX2 GGML_FMA GGML_F16C GGML_AVX512)
            set(${f} OFF CACHE BOOL "" FORCE)
        endforeach()
    else()
        foreach(f GGML_AVX GGML_AVX2 GGML_FMA GGML_F16C)
            set(${f} ON CACHE BOOL "" FORCE)
        endforeach()
    endif()
    if(CLARUS_AI_LEVEL STREQUAL "vulkan")
        set(GGML_VULKAN ON CACHE BOOL "" FORCE)
    endif()
    add_subdirectory(thirdparty/whisper.cpp whisper EXCLUDE_FROM_ALL)

    juce_add_console_app(clarus_ai
        PRODUCT_NAME "Clarus AI"
        COMPANY_NAME "Clarus"
        VERSION ${PROJECT_VERSION})
    target_sources(clarus_ai PRIVATE AiSource/Main.cpp)
    target_compile_definitions(clarus_ai PRIVATE
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_ALSA=0 JUCE_JACK=0)
    target_link_libraries(clarus_ai
        PRIVATE
            whisper
            juce::juce_core
            juce::juce_events
            juce::juce_audio_basics
            juce::juce_audio_formats
        PUBLIC
            juce::juce_recommended_config_flags)
    if(WIN32)
        target_link_libraries(clarus_ai PRIVATE mmdevapi ole32 dxgi)
    else()
        target_link_libraries(clarus_ai PRIVATE dl)
    endif()
    # The wake word's own maths (AiSource/WakeWord.h) uses the same CPU level
    if(NOT CLARUS_AI_LEVEL STREQUAL "compat")
        if(MSVC)
            target_compile_options(clarus_ai PRIVATE /arch:AVX2)
        else()
            target_compile_options(clarus_ai PRIVATE -mavx2 -mfma -mf16c)
        endif()
    endif()
    if(NOT MSVC)
        target_compile_options(clarus_ai PRIVATE -O3)
    endif()
    if(CLARUS_AI_LEVEL STREQUAL "compat")
        set_target_properties(clarus_ai PROPERTIES OUTPUT_NAME clarus_ai_compat)
    elseif(CLARUS_AI_LEVEL STREQUAL "vulkan")
        set_target_properties(clarus_ai PROPERTIES OUTPUT_NAME clarus_ai_vulkan)
    endif()
endif()
