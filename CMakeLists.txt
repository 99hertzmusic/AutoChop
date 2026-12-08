cmake_minimum_required(VERSION 3.22)

set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Universal binary")

project(AutoChop VERSION 1.8.1)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # 8 Dec 2026: self-contained Windows build, no VC++ redist needed

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
option(AUTOCHOP_COPY_PLUGIN_AFTER_BUILD "Copy built plugins into local plug-in folders" ON)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/JUCE/CMakeLists.txt")
    add_subdirectory(JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG        8.0.13
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

# Instrument (aumu ACop Hz99, same as 1.0 / 1.1 so old sessions find it). Audio out only: it never makes MIDI
# (held MIDI notes only transpose). An optional side-chain input lets RECORD grab bars from another track.
# (1.2 was briefly an audio effect, aufx ACfx: dropped in 1.3 at Sam's request.)
juce_add_plugin(AutoChop
    COMPANY_NAME "99Hertz"
    BUNDLE_ID "com.99hertz.autochop"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD ${AUTOCHOP_COPY_PLUGIN_AFTER_BUILD}
    PLUGIN_MANUFACTURER_CODE Hz99
    PLUGIN_CODE ACop
    FORMATS VST3 AU Standalone
    AU_MAIN_TYPE kAudioUnitType_MusicDevice
    VST3_CATEGORIES Instrument Sampler
    PRODUCT_NAME "AutoChop"
)

juce_add_binary_data(AutoChopData SOURCES
    Resources/Fonts/BarlowCondensed-Bold.ttf
    Resources/Fonts/BarlowCondensed-SemiBold.ttf
    Resources/Fonts/BarlowCondensed-Medium.ttf
    Resources/Fonts/ShareTechMono-Regular.ttf)
set_target_properties(AutoChopData PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(AUTOCHOP_SOURCES
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/ChopCore.cpp
    Source/ChopEngine.cpp
    Source/KeyShift.cpp
    Source/AutoFind/Analysis.cpp   # 1.8: AutoFind 1.2.2 key model + file-name reader (copied)
    Source/Licence/Licence.cpp
    Source/Licence/tweetnacl.c)
if(APPLE)
    list(APPEND AUTOCHOP_SOURCES Source/PromiseDrop.mm)   # 1.6: Logic region drags (file promises)
else()
    list(APPEND AUTOCHOP_SOURCES Source/PromiseDrop_other.cpp)
endif()

target_sources(AutoChop PRIVATE ${AUTOCHOP_SOURCES})

target_compile_definitions(AutoChop PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_compile_features(AutoChop PUBLIC cxx_std_17)

target_link_libraries(AutoChop
    PRIVATE AutoChopData juce::juce_audio_utils juce::juce_dsp juce::juce_cryptography
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# Offline test: slicing, grid timing, clicks, determinism, state, render = realtime, licence, no MIDI, demos, UI snapshots (not shipped)
option(AUTOCHOP_BUILD_TEST "Build the offline test app" OFF)
if(AUTOCHOP_BUILD_TEST)
    juce_add_console_app(AutoChopTest PRODUCT_NAME "AutoChopTest")
    target_sources(AutoChopTest PRIVATE Test/Main.cpp ${AUTOCHOP_SOURCES})
    target_compile_definitions(AutoChopTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1
        AUTOCHOP_TEST=1 JucePlugin_VersionString="1.8.1" JUCE_MODAL_LOOPS_PERMITTED=1)
    target_compile_features(AutoChopTest PRIVATE cxx_std_17)
    target_link_libraries(AutoChopTest PRIVATE AutoChopData juce::juce_audio_utils juce::juce_dsp juce::juce_cryptography juce::juce_recommended_config_flags)

    # 1.7 TRACK KEY: key detection, shift maths, pitch accuracy, length, CPU, state, UI snapshot
    #   AutoChopKeyTest [outdir] [labelled-vocal-dir]
    juce_add_console_app(AutoChopKeyTest PRODUCT_NAME "AutoChopKeyTest")
    target_sources(AutoChopKeyTest PRIVATE Test/KeyTest.cpp ${AUTOCHOP_SOURCES})
    target_compile_definitions(AutoChopKeyTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1
        AUTOCHOP_TEST=1 JucePlugin_VersionString="1.8.1" JUCE_MODAL_LOOPS_PERMITTED=1)
    target_compile_features(AutoChopKeyTest PRIVATE cxx_std_17)
    target_link_libraries(AutoChopKeyTest PRIVATE AutoChopData juce::juce_audio_utils juce::juce_dsp juce::juce_cryptography juce::juce_recommended_config_flags)

    # 1.8: multi-select chops, PLAY on / off, PATTERN ON NOTES (MIDI gate), key ON / OFF, AutoFind key detection, MIXED chop size
    #   AutoChop18Test [outdir]            feature tests + UI snapshots
    #   AutoChop18Test bench <list.tsv> <out.tsv>   key benchmark on labelled vocals (audio only)
    #   AutoChop18Test names <list.tsv>             the file-name readers on the same list
    juce_add_console_app(AutoChop18Test PRODUCT_NAME "AutoChop18Test")
    target_sources(AutoChop18Test PRIVATE Test/Test18.cpp ${AUTOCHOP_SOURCES})
    target_compile_definitions(AutoChop18Test PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1
        AUTOCHOP_TEST=1 JucePlugin_VersionString="1.8.1" JUCE_MODAL_LOOPS_PERMITTED=1)
    target_compile_features(AutoChop18Test PRIVATE cxx_std_17)
    target_link_libraries(AutoChop18Test PRIVATE AutoChopData juce::juce_audio_utils juce::juce_dsp juce::juce_cryptography juce::juce_recommended_config_flags)
endif()
