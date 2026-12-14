cmake_minimum_required(VERSION 3.20)
project(OH_Audio_Editor VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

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

add_library(SoundTouch SHARED
    third_party/soundtouch/source/SoundTouch/AAFilter.cpp
    third_party/soundtouch/source/SoundTouch/BPMDetect.cpp
    third_party/soundtouch/source/SoundTouch/cpu_detect_x86.cpp
    third_party/soundtouch/source/SoundTouch/FIFOSampleBuffer.cpp
    third_party/soundtouch/source/SoundTouch/FIRFilter.cpp
    third_party/soundtouch/source/SoundTouch/InterpolateCubic.cpp
    third_party/soundtouch/source/SoundTouch/InterpolateLinear.cpp
    third_party/soundtouch/source/SoundTouch/InterpolateShannon.cpp
    third_party/soundtouch/source/SoundTouch/mmx_optimized.cpp
    third_party/soundtouch/source/SoundTouch/PeakFinder.cpp
    third_party/soundtouch/source/SoundTouch/RateTransposer.cpp
    third_party/soundtouch/source/SoundTouch/SoundTouch.cpp
    third_party/soundtouch/source/SoundTouch/sse_optimized.cpp
    third_party/soundtouch/source/SoundTouch/TDStretch.cpp
)
target_include_directories(SoundTouch PUBLIC third_party/soundtouch/include)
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
    SoundTouch
    comctl32 comdlg32 shell32 shlwapi ole32 uuid winmm dwmapi uxtheme advapi32 msimg32
)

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

set_target_properties(OH_Audio_Editor PROPERTIES
    OUTPUT_NAME "OH Audio Editor"
    VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:OH_Audio_Editor>"
)

install(TARGETS OH_Audio_Editor OH_Plugin_Worker SoundTouch RUNTIME DESTINATION ".")
install(FILES src/ohaudioeditor.ico DESTINATION ".")

include(CTest)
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
    target_link_libraries(playback_stress PRIVATE SoundTouch)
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
