cmake_minimum_required(VERSION 3.22)
project(MOLD VERSION 0.2.4)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Windows: runtime statico, il plugin non chiede di installare nulla
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(DEFINED JUCE_SOURCE_DIR_LOCAL)
    add_subdirectory(${JUCE_SOURCE_DIR_LOCAL} JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.10
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

set(MOLD_FORMATS VST3)
if(APPLE)
    list(APPEND MOLD_FORMATS AU)
endif()
set(MOLD_WEBVIEW2 FALSE)
if(WIN32)
    set(MOLD_WEBVIEW2 TRUE)
endif()

juce_add_plugin(Mold
    COMPANY_NAME "INFEED"
    BUNDLE_ID com.infeed.mold
    PLUGIN_MANUFACTURER_CODE Infd
    PLUGIN_CODE IfMo
    FORMATS ${MOLD_FORMATS}
    PRODUCT_NAME "MOLD"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    AU_MAIN_TYPE kAudioUnitType_MusicDevice
    VST3_CATEGORIES Instrument Synth
    NEEDS_WEB_BROWSER TRUE
    NEEDS_WEBVIEW2 ${MOLD_WEBVIEW2})

target_sources(Mold PRIVATE Source/PluginProcessor.cpp Source/WebEditor.cpp)

# interfaccia web incorporata nel plugin: funziona offline
juce_add_binary_data(MoldUI SOURCES ui/index.html ui/knob.webp ui/panel.webp ui/back.webp ui/logo.webp presets/factory.txt)

target_compile_definitions(Mold PUBLIC
    JUCE_WEB_BROWSER=1
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

if(WIN32)
    target_compile_definitions(Mold PUBLIC JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1)
endif()

target_link_libraries(Mold
    PRIVATE
        MoldUI
        juce::juce_audio_processors
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)
