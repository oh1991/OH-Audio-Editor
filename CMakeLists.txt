cmake_minimum_required(VERSION 3.20)
project(OH_Audio_Editor VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(CTest)
add_library(oh_studio STATIC src/studio_effects.cpp)
target_include_directories(oh_studio PUBLIC src)
if(MSVC)
    target_compile_options(oh_studio PUBLIC /utf-8 PRIVATE /W4 /fp:precise)
endif()
if(BUILD_TESTING)
    add_executable(silence_test tests/silence.cpp)
    target_include_directories(silence_test PRIVATE src)
    add_test(NAME silence COMMAND silence_test)
    add_executable(studio_effects_test tests/studio_effects.cpp)
    target_link_libraries(studio_effects_test PRIVATE oh_studio)
    add_test(NAME studio_effects COMMAND studio_effects_test)
endif()
option(OH_DSP_ONLY "Build just the portable audio processing tests" OFF)
if(OH_DSP_ONLY)
    return()
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "OH Audio Editor requires a 64-bit toolchain.")
endif()

# Prefer the developer's existing source trees. The distributed Git snapshot
# includes a worker binary and the SoundTouch license but omits both SDK trees.
set(OH_SOUNDTOUCH_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/soundtouch" CACHE PATH "SoundTouch source tree")
if(NOT EXISTS "${OH_SOUNDTOUCH_DIR}/include/SoundTouch.h")
    include(FetchContent)
    FetchContent_Declare(oh_soundtouch_src
        GIT_REPOSITORY https://github.com/rtiangha/soundtouch.git
        GIT_TAG f738b1132ec1fd56efc90367898244cf52d9e6a5
        SOURCE_SUBDIR unused
    )
    FetchContent_MakeAvailable(oh_soundtouch_src)
    set(OH_SOUNDTOUCH_DIR "${oh_soundtouch_src_SOURCE_DIR}")
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/vst3sdk/CMakeLists.txt")
    set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
    set(SMTG_USE_STATIC_CRT ON CACHE BOOL "" FORCE)
    set(SMTG_VSTSDK_GENERATE_MACOS_IOS_COLLECTION_TARGETS OFF CACHE BOOL "" FORCE)
    add_subdirectory(third_party/vst3sdk EXCLUDE_FROM_ALL)
    if(MSVC)
        foreach(vst_target base pluginterfaces sdk_common sdk_hosting)
            set_property(TARGET ${vst_target} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        endforeach()
    endif()
endif()

add_library(SoundTouch SHARED
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/AAFilter.cpp
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/BPMDetect.cpp
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/cpu_detect_x86.cpp
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/FIFOSampleBuffer.cpp
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/FIRFilter.cpp
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/InterpolateCubic.cpp
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/InterpolateLinear.cpp
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/InterpolateShannon.cpp
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/mmx_optimized.cpp
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/PeakFinder.cpp
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/RateTransposer.cpp
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/SoundTouch.cpp
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/sse_optimized.cpp
    ${OH_SOUNDTOUCH_DIR}/source/SoundTouch/TDStretch.cpp
)
target_include_directories(SoundTouch PUBLIC "${OH_SOUNDTOUCH_DIR}/include")
target_compile_definitions(SoundTouch PRIVATE SOUNDTOUCH_FLOAT_SAMPLES)
set_target_properties(SoundTouch PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS TRUE OUTPUT_NAME "SoundTouch")
if(MSVC)
    target_compile_options(SoundTouch PRIVATE /utf-8 /O2 /fp:fast)
endif()

add_executable(OH_Audio_Editor WIN32
    src/main.cpp
    src/audio_document.cpp
    src/audio_engine.cpp
    src/tools_dialogs.cpp
    src/app.rc
)

target_include_directories(OH_Audio_Editor PRIVATE src)
target_include_directories(OH_Audio_Editor SYSTEM PRIVATE third_party/miniaudio)
target_compile_definitions(OH_Audio_Editor PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
if(MSVC)
    target_compile_options(OH_Audio_Editor PRIVATE /utf-8 /W4 /permissive- /EHsc)
endif()
target_link_libraries(OH_Audio_Editor PRIVATE
    SoundTouch oh_studio
    comctl32 comdlg32 shell32 shlwapi ole32 uuid winmm dwmapi uxtheme advapi32 msimg32
)

if(TARGET sdk_hosting)
    add_executable(OH_Plugin_Worker
        src/plugin_worker.cpp
        src/plugin_worker.rc
        third_party/vst3sdk/public.sdk/source/vst/hosting/module_win32.cpp
        third_party/vst3sdk/public.sdk/source/vst/hosting/plugprovider.cpp
    )
    target_compile_definitions(OH_Plugin_Worker PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(MSVC)
        target_compile_options(OH_Plugin_Worker PRIVATE /utf-8 /W4 /permissive- /EHsc)
    endif()
    target_link_libraries(OH_Plugin_Worker PRIVATE sdk_hosting ole32 uuid user32)
    set_target_properties(OH_Plugin_Worker PROPERTIES OUTPUT_NAME "OH Plugin Worker" CXX_STANDARD 17)

    install(TARGETS OH_Plugin_Worker RUNTIME DESTINATION ".")
else()
    set(worker "${CMAKE_CURRENT_SOURCE_DIR}/dist/OH Audio Editor/OH Plugin Worker.exe")
    if(NOT EXISTS "${worker}")
        message(FATAL_ERROR "Provide third_party/vst3sdk or the existing x64 OH Plugin Worker.exe.")
    endif()
    message(STATUS "Using the bundled x64 OH Plugin Worker (VST3 SDK sources absent)")
    add_custom_command(TARGET OH_Audio_Editor POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${worker}" "$<TARGET_FILE_DIR:OH_Audio_Editor>/OH Plugin Worker.exe"
        VERBATIM)
    install(PROGRAMS "${worker}" DESTINATION ".")
endif()

set_target_properties(OH_Audio_Editor PROPERTIES
    OUTPUT_NAME "OH Audio Editor"
    VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:OH_Audio_Editor>"
)

install(TARGETS OH_Audio_Editor SoundTouch RUNTIME DESTINATION ".")
install(FILES src/ohaudioeditor.ico DESTINATION ".")
install(FILES "dist/OH Audio Editor/tools/ffmpeg.exe" DESTINATION tools)
install(DIRECTORY "dist/OH Audio Editor/licenses/" DESTINATION licenses)

if(BUILD_TESTING)
    add_executable(export_profiles_test EXCLUDE_FROM_ALL tests/export_profiles.cpp src/audio_document.cpp)
    target_include_directories(export_profiles_test PRIVATE src)
    target_compile_definitions(export_profiles_test PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(MSVC)
        target_compile_options(export_profiles_test PRIVATE /utf-8 /W4 /permissive- /EHsc)
    endif()
    add_executable(audio_smoke EXCLUDE_FROM_ALL tests/audio_smoke.cpp src/audio_document.cpp)
    target_include_directories(audio_smoke PRIVATE src)
    target_compile_definitions(audio_smoke PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(MSVC)
        target_compile_options(audio_smoke PRIVATE /utf-8 /W4 /permissive- /EHsc)
    endif()
    add_executable(playback_stress EXCLUDE_FROM_ALL tests/playback_stress.cpp src/audio_engine.cpp)
    target_include_directories(playback_stress PRIVATE src)
    target_include_directories(playback_stress SYSTEM PRIVATE third_party/miniaudio)
    target_link_libraries(playback_stress PRIVATE SoundTouch oh_studio)
    target_compile_definitions(playback_stress PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(MSVC)
        target_compile_options(playback_stress PRIVATE /utf-8 /W4 /permissive- /EHsc)
    endif()
    target_link_libraries(playback_stress PRIVATE ole32 uuid winmm)
    add_executable(realtime_effects_test EXCLUDE_FROM_ALL tests/realtime_effects.cpp)
    target_include_directories(realtime_effects_test PRIVATE src)
    target_link_libraries(realtime_effects_test PRIVATE SoundTouch)
    if(MSVC)
        target_compile_options(realtime_effects_test PRIVATE /utf-8 /W4 /permissive- /EHsc)
    endif()
    add_executable(equalizer_test EXCLUDE_FROM_ALL tests/equalizer_test.cpp)
    target_include_directories(equalizer_test PRIVATE src)
    if(MSVC)
        target_compile_options(equalizer_test PRIVATE /utf-8 /W4 /permissive- /EHsc)
    endif()
endif()
