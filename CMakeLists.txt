cmake_minimum_required(VERSION 3.25)

# Apple silicon, macOS 13+. Must be set before project().
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Target architectures")
set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS version")

project(Sampler VERSION 0.12.0 LANGUAGES C CXX)

# The version shown in the app. CI sets it to the release number (for example
# 0.12.3) so the app matches its GitHub Release; local builds use the one above.
# To start a new release series, change MAJOR.MINOR in project() above.
if(NOT SAMPLER_VERSION)
    set(SAMPLER_VERSION "${PROJECT_VERSION}")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(SAMPLER_BUILD_APP "Build the JUCE application" ON)
option(SAMPLER_BUILD_TESTS "Build the engine unit tests" ON)

# ---------------------------------------------------------------------------
# Engine core: plain C++ with no JUCE dependency, so it is easy to unit test.
# ---------------------------------------------------------------------------
include(FetchContent)

# Signalsmith Stretch (MIT): time-stretching for "Stretch to BPM". Header-only,
# with Signalsmith Linear (MIT, the version Stretch 1.4.0 pins), which uses
# Accelerate on macOS. SYSTEM keeps their warnings out of our build.
FetchContent_Declare(signalsmith-linear
    GIT_REPOSITORY https://github.com/Signalsmith-Audio/linear.git
    GIT_TAG 0.6.4
    GIT_SHALLOW TRUE
    SYSTEM)
FetchContent_Declare(signalsmith-stretch
    GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git
    GIT_TAG 1.4.0
    GIT_SHALLOW TRUE
    SYSTEM)
FetchContent_MakeAvailable(signalsmith-linear signalsmith-stretch)

add_library(sampler_core INTERFACE)
target_include_directories(sampler_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src/core)
target_link_libraries(sampler_core INTERFACE signalsmith-stretch)

if(SAMPLER_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(NOT SAMPLER_BUILD_APP)
    return()
endif()

# ---------------------------------------------------------------------------
# JUCE (AGPLv3). Pinned to a release tag; use -DJUCE_SOURCE_DIR=<path> to point
# at a local checkout instead of downloading.
# ---------------------------------------------------------------------------
set(JUCE_SOURCE_DIR "" CACHE PATH "Optional local JUCE checkout")
if(JUCE_SOURCE_DIR)
    add_subdirectory(${JUCE_SOURCE_DIR} ${CMAKE_BINARY_DIR}/juce EXCLUDE_FROM_ALL)
else()
    FetchContent_Declare(juce
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 9.0.6
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(juce)
endif()

juce_add_gui_app(Sampler
    PRODUCT_NAME "Sampler"
    VERSION "${SAMPLER_VERSION}"
    COMPANY_NAME "Sampler"
    BUNDLE_ID "io.github.shawnj.sampler"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon/icon-1024.png"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Sampler records audio from your input device into a track."
    NEEDS_WEB_BROWSER FALSE
    NEEDS_CURL FALSE)

# Shared by the app and the plugin.
set(SAMPLER_SHARED_SOURCES
    src/AppSettings.cpp
    src/engine/SamplerEngine.cpp
    src/engine/Recorder.cpp
    src/engine/PatternExporter.cpp
    src/project/Project.cpp
    src/session/SamplerSession.cpp
    src/ui/ExportComponent.cpp
    src/ui/MidiMapEditor.cpp
    src/ui/SamplerView.cpp
    src/ui/TransportBar.cpp
    src/ui/LoopEditor.cpp
    src/ui/LaneRow.cpp)

target_sources(Sampler PRIVATE
    ${SAMPLER_SHARED_SOURCES}
    src/Main.cpp
    src/MainComponent.cpp
    src/ui/SettingsComponent.cpp)

target_include_directories(Sampler PRIVATE src)

target_compile_definitions(Sampler PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:Sampler,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:Sampler,JUCE_VERSION>")

target_link_libraries(Sampler
    PRIVATE
        sampler_core
        juce::juce_audio_utils
        juce::juce_audio_formats
        juce::juce_audio_devices
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# VST3 plugin: the same sampler as an instrument for a DAW.
#
# DAWs find the plugin in saved projects by the two codes below, so they must
# never change.
# ---------------------------------------------------------------------------
juce_add_plugin(SamplerPlugin
    PRODUCT_NAME "Sampler"
    VERSION "${SAMPLER_VERSION}"
    COMPANY_NAME "Sampler"
    BUNDLE_ID "io.github.shawnj.sampler.plugin"
    PLUGIN_MANUFACTURER_CODE Shnj
    PLUGIN_CODE Smp6
    FORMATS VST3
    VST3_CATEGORIES Instrument Sampler
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    NEEDS_WEB_BROWSER FALSE
    NEEDS_CURL FALSE)

target_sources(SamplerPlugin PRIVATE
    ${SAMPLER_SHARED_SOURCES}
    src/plugin/PluginEditor.cpp
    src/plugin/PluginProcessor.cpp)

target_include_directories(SamplerPlugin PRIVATE src)

target_compile_definitions(SamplerPlugin PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(SamplerPlugin
    PRIVATE
        sampler_core
        juce::juce_audio_utils
        juce::juce_audio_formats
        juce::juce_audio_processors
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# Recorder test: needs JUCE, so it lives here rather than in tests/.
# ---------------------------------------------------------------------------
if(SAMPLER_BUILD_TESTS)
    juce_add_console_app(sampler_recorder_tests PRODUCT_NAME "sampler_recorder_tests")
    target_sources(sampler_recorder_tests PRIVATE
        tests/recorder_tests.cpp
        src/engine/Recorder.cpp)
    target_include_directories(sampler_recorder_tests PRIVATE src)
    target_compile_definitions(sampler_recorder_tests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(sampler_recorder_tests
        PRIVATE
            juce::juce_audio_formats
            juce::juce_events
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
    add_test(NAME recorder_tests COMMAND sampler_recorder_tests)
endif()

if(SAMPLER_BUILD_TESTS)
    juce_add_console_app(sampler_project_tests PRODUCT_NAME "sampler_project_tests")
    target_sources(sampler_project_tests PRIVATE
        tests/project_tests.cpp
        src/project/Project.cpp)
    target_include_directories(sampler_project_tests PRIVATE src)
    target_compile_definitions(sampler_project_tests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(sampler_project_tests
        PRIVATE
            sampler_core
            juce::juce_core
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
    add_test(NAME project_tests COMMAND sampler_project_tests)
endif()

if(SAMPLER_BUILD_TESTS)
    juce_add_console_app(sampler_export_tests PRODUCT_NAME "sampler_export_tests")
    target_sources(sampler_export_tests PRIVATE
        tests/export_tests.cpp
        src/engine/PatternExporter.cpp
        src/engine/SamplerEngine.cpp)
    target_include_directories(sampler_export_tests PRIVATE src src/engine)
    target_compile_definitions(sampler_export_tests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(sampler_export_tests
        PRIVATE
            sampler_core
            juce::juce_audio_formats
            juce::juce_events
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
    add_test(NAME export_tests COMMAND sampler_export_tests)
endif()

if(SAMPLER_BUILD_TESTS)
    juce_add_console_app(sampler_session_tests PRODUCT_NAME "sampler_session_tests")
    target_sources(sampler_session_tests PRIVATE
        tests/session_tests.cpp
        src/engine/PatternExporter.cpp
        src/engine/SamplerEngine.cpp
        src/project/Project.cpp
        src/session/SamplerSession.cpp)
    target_include_directories(sampler_session_tests PRIVATE src src/engine)
    target_compile_definitions(sampler_session_tests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(sampler_session_tests
        PRIVATE
            sampler_core
            juce::juce_audio_formats
            juce::juce_events
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
    add_test(NAME session_tests COMMAND sampler_session_tests)
endif()

if(SAMPLER_BUILD_TESTS)
    juce_add_console_app(sampler_plugin_tests PRODUCT_NAME "sampler_plugin_tests")
    target_sources(sampler_plugin_tests PRIVATE
        tests/plugin_tests.cpp
        ${SAMPLER_SHARED_SOURCES}
        src/plugin/PluginEditor.cpp
        src/plugin/PluginProcessor.cpp)
    target_include_directories(sampler_plugin_tests PRIVATE src src/engine)
    target_compile_definitions(sampler_plugin_tests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(sampler_plugin_tests
        PRIVATE
            sampler_core
            juce::juce_audio_utils
            juce::juce_audio_formats
            juce::juce_audio_processors
            juce::juce_gui_extra
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
    add_test(NAME plugin_tests COMMAND sampler_plugin_tests)
endif()
