cmake_minimum_required(VERSION 3.22)

project(BroadcastDAW VERSION 3.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

include(FetchContent)
include(CTest)

# ---- Option A: Locate CrossLink Audio SDK via find_package(CrossLinkSDK REQUIRED) ----
option(DAW_LINK_CROSSLINK_SHARED "Link shared CrossLinkSDK::Audio library (OFF = static)" ON)
set(CROSSLINK_SDK_DIR "" CACHE PATH "Optional explicit path to CrossLinkSDK installation prefix")

set(_CROSSLINK_HINTS
    "${CROSSLINK_SDK_DIR}"
    "${CMAKE_SOURCE_DIR}/third_party/CrossLinkSDK"
    "/usr/local/CrossLinkSDK"
    "/Users/pasha_mac/LanVid/lanvid/dist/CrossLinkSDK-v1.0.0"
)
list(PREPEND CMAKE_PREFIX_PATH ${_CROSSLINK_HINTS})

find_package(CrossLinkSDK REQUIRED)

if(DAW_LINK_CROSSLINK_SHARED AND TARGET CrossLinkSDK::Audio)
    set(DAW_CROSSLINK_TARGET CrossLinkSDK::Audio)
    get_target_property(_CL_LOC CrossLinkSDK::Audio IMPORTED_LOCATION_RELEASE)
    if(NOT _CL_LOC)
        get_target_property(_CL_LOC CrossLinkSDK::Audio IMPORTED_LOCATION)
    endif()
    if(_CL_LOC)
        get_filename_component(CROSSLINK_LIB_DIR "${_CL_LOC}" DIRECTORY)
    endif()
else()
    set(DAW_CROSSLINK_TARGET CrossLinkSDK::AudioStatic)
endif()

message(STATUS "BroadcastDAW: Using CrossLink target '${DAW_CROSSLINK_TARGET}' (lib dir: ${CROSSLINK_LIB_DIR})")

# ---- External Open-Source Dependencies (FetchContent) ----
# JUCE 9 (AGPLv3 for open-source projects)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        9.0.6
    GIT_SHALLOW    TRUE
)

# nlohmann_json (MIT)
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.12.0
    GIT_SHALLOW    TRUE
)

# Catch2 (BSL-1.0)
FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        v3.8.1
    GIT_SHALLOW    TRUE
)

set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(JUCE nlohmann_json Catch2)

# ---- Out-of-Process Isolated Plugin Scanner Helper (`daw-plugin-scanner`) ----
juce_add_console_app(daw-plugin-scanner
    PRODUCT_NAME "daw-plugin-scanner"
)

target_sources(daw-plugin-scanner PRIVATE
    tools/plugin_scanner/main.cpp
)

target_compile_definitions(daw-plugin-scanner PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_STRICT_REFCOUNTEDPOINTER=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
)

target_link_libraries(daw-plugin-scanner PRIVATE
    juce::juce_audio_processors_headless
    juce::juce_core
    juce::juce_events
    nlohmann_json::nlohmann_json
)

if(APPLE)
    target_link_libraries(daw-plugin-scanner PRIVATE
        "-framework AudioUnit"
        "-framework CoreAudio"
        "-framework AudioToolbox"
    )
endif()

# ---- Engine Static Library (Headless-Testable Real-Time Core, Mixer, I/O, Plugins, Recorder, CrossLink) ----
add_library(daw_engine STATIC
    src/crosslink/CrossLinkEngine.cpp
    src/crosslink/CrossLinkMonitorServer.cpp
    src/audio/dsp/ChannelAutoAligner.cpp
    src/audio/io/IoPatchbay.cpp
    src/audio/io/AudioEngine.cpp
    src/audio/mixer/BroadcastMixerGraph.cpp
    src/plugins/InsertRack.cpp
    src/plugins/PluginHostManager.cpp
    src/recorder/BwfRf64Writer.cpp
    src/recorder/MultitrackRecorder.cpp
    src/midi/MidiControlEngine.cpp
    src/project/SceneManager.cpp
    src/project/ProjectSession.cpp
)

target_include_directories(daw_engine PUBLIC
    "${CMAKE_SOURCE_DIR}/src"
)

target_compile_definitions(daw_engine PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_STRICT_REFCOUNTEDPOINTER=1
    JUCE_MODAL_LOOPS_PERMITTED=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_APPLICATION_NAME_STRING="BroadcastDAW"
    JUCE_APPLICATION_VERSION_STRING="${PROJECT_VERSION}"
)

target_link_libraries(daw_engine PUBLIC
    juce::juce_audio_basics
    juce::juce_audio_devices
    juce::juce_audio_formats
    juce::juce_audio_processors
    juce::juce_core
    juce::juce_data_structures
    juce::juce_dsp
    juce::juce_events
    nlohmann_json::nlohmann_json
    ${DAW_CROSSLINK_TARGET}
)

if(APPLE)
    target_compile_options(daw_engine PRIVATE -Wall -Wextra -Wno-unused-parameter)
    target_link_libraries(daw_engine PUBLIC
        "-framework CoreAudioKit"
        "-framework AudioUnit"
    )
endif()

# ---- BroadcastDAW GUI Application ----
juce_add_gui_app(BroadcastDAW
    PRODUCT_NAME "BroadcastDAW"
    COMPANY_NAME "BroadcastDAW OpenSource"
    BUNDLE_ID "org.broadcastdaw.app"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "BroadcastDAW requires audio input access for real-time broadcast mixing and multitrack recording."
    HARDENED_RUNTIME_ENABLED FALSE
)

add_dependencies(BroadcastDAW daw-plugin-scanner)

target_sources(BroadcastDAW PRIVATE
    src/app/Main.cpp
    src/plugins/PluginWindowManager.cpp
    src/ui/BroadcastLookAndFeel.cpp
    src/ui/MainComponent.cpp
    src/ui/InsertRackStripComponent.cpp
    src/ui/MixerConsoleComponent.cpp
    src/ui/IoPatchbayComponent.cpp
    src/ui/CrossLinkPanelComponent.cpp
    src/ui/PluginBrowserComponent.cpp
    src/ui/MultitrackPanelComponent.cpp
    src/ui/MidiControlPanelComponent.cpp
    src/ui/BroadcastPanelComponent.cpp
)

target_link_libraries(BroadcastDAW PRIVATE
    daw_engine
    juce::juce_gui_basics
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
)

if(APPLE)
    # Bundle daw-plugin-scanner right inside BroadcastDAW.app/Contents/MacOS/
    add_custom_command(TARGET BroadcastDAW POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:daw-plugin-scanner>"
            "$<TARGET_BUNDLE_CONTENT_DIR:BroadcastDAW>/MacOS/daw-plugin-scanner"
        COMMENT "Embedding daw-plugin-scanner into BroadcastDAW.app/Contents/MacOS"
    )
endif()

if(APPLE AND DAW_LINK_CROSSLINK_SHARED AND CROSSLINK_LIB_DIR)
    set_target_properties(BroadcastDAW PROPERTIES
        BUILD_RPATH "${CROSSLINK_LIB_DIR};@executable_path/../Frameworks"
        INSTALL_RPATH "@executable_path/../Frameworks"
    )
    add_custom_command(TARGET BroadcastDAW POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:BroadcastDAW>/Frameworks"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CROSSLINK_LIB_DIR}/libcrosslink_core.1.0.0.dylib"
            "$<TARGET_BUNDLE_CONTENT_DIR:BroadcastDAW>/Frameworks/libcrosslink_core.1.0.0.dylib"
        COMMAND ${CMAKE_COMMAND} -E create_symlink
            "libcrosslink_core.1.0.0.dylib"
            "$<TARGET_BUNDLE_CONTENT_DIR:BroadcastDAW>/Frameworks/libcrosslink_core.1.dylib"
        COMMAND ${CMAKE_COMMAND} -E create_symlink
            "libcrosslink_core.1.dylib"
            "$<TARGET_BUNDLE_CONTENT_DIR:BroadcastDAW>/Frameworks/libcrosslink_core.dylib"
        COMMENT "Embedding libcrosslink_core.dylib into BroadcastDAW.app/Contents/Frameworks"
    )
endif()

# ---- Automated Test Suite (Catch2) ----
add_executable(daw_tests
    tests/TestMain.cpp
    tests/TestRingBufferAndRtSafety.cpp
    tests/TestMixerAndPatchbay.cpp
    tests/TestCrossLinkIntegration.cpp
    tests/TestPluginsAndPdc.cpp
    tests/TestMultitrackRecorder.cpp
    tests/TestMidiAndControl.cpp
    tests/TestBroadcastFeatures.cpp
    tests/Test128ChAndAutoSync.cpp
)

add_dependencies(daw_tests daw-plugin-scanner)

target_compile_definitions(daw_tests PRIVATE
    DAW_ENABLE_RT_ALLOC_TRAP=1
    DAW_SCANNER_EXE_PATH="$<TARGET_FILE:daw-plugin-scanner>"
)

target_link_libraries(daw_tests PRIVATE
    daw_engine
    Catch2::Catch2
)

if(APPLE AND DAW_LINK_CROSSLINK_SHARED AND CROSSLINK_LIB_DIR)
    set_target_properties(daw_tests PROPERTIES
        BUILD_RPATH "${CROSSLINK_LIB_DIR}"
    )
endif()

enable_testing()
add_test(NAME BroadcastDAW_UnitAndIntegrationTests COMMAND daw_tests)
