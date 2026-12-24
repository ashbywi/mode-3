cmake_minimum_required(VERSION 3.22)
project(Mode3 VERSION 0.5.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(MODE3_BUILD_PLUGIN "Build JUCE plugin and standalone targets" ON)
option(MODE3_BUILD_TESTS "Build dependency-free DSP tests" ON)
option(MODE3_COPY_PLUGIN_AFTER_BUILD "Install the plugin after building" OFF)
set(JUCE_PATH "" CACHE PATH "Path to JUCE 8.0.14")
set(ARA_SDK_PATH "${CMAKE_CURRENT_SOURCE_DIR}/Dependencies/ARA_SDK" CACHE PATH "ARA SDK 2.3.0 path")
set(MODE3_WEBSITE "https://github.com/ashbywi/mode3" CACHE STRING "ARA information URL")

# Keep the Windows package self-contained. All targets, including JUCE's
# helpers and tests, use the same statically linked MSVC runtime.
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/Mode3-version.txt" "${PROJECT_VERSION}\n")

add_library(mode3_dsp STATIC Source/Dsp/LoopEngine.cpp Source/Dsp/ToneFilter.cpp)
target_include_directories(mode3_dsp PUBLIC Source)
set_target_properties(mode3_dsp PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(MODE3_BUILD_TESTS)
    enable_testing()
    add_executable(mode3_dsp_tests Tests/LoopEngineTests.cpp)
    target_link_libraries(mode3_dsp_tests PRIVATE mode3_dsp)
    add_test(NAME mode3_dsp_tests COMMAND mode3_dsp_tests)
    add_executable(mode3_filter_tests Tests/ToneFilterTests.cpp)
    target_link_libraries(mode3_filter_tests PRIVATE mode3_dsp)
    add_test(NAME mode3_filter_tests COMMAND mode3_filter_tests)
endif()

if(MODE3_BUILD_PLUGIN)
    if(APPLE)
        set(MODE3_PLUGIN_FORMATS AU VST3 Standalone)
    elseif(WIN32)
        if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
            message(FATAL_ERROR "Mode3's Windows package requires a 64-bit build. Configure with -A x64.")
        endif()
        set(MODE3_PLUGIN_FORMATS VST3 Standalone)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set(MODE3_PLUGIN_FORMATS VST3 Standalone)
    else()
        message(FATAL_ERROR "Plugin targets support macOS, Windows and Linux. Use -DMODE3_BUILD_PLUGIN=OFF for portable DSP tests.")
    endif()
    if(NOT JUCE_PATH)
        set(JUCE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/Dependencies/JUCE")
    endif()
    if(NOT EXISTS "${JUCE_PATH}/CMakeLists.txt")
        message(FATAL_ERROR "Set -DJUCE_PATH=/path/to/JUCE (tested with 8.0.14). See README.md.")
    endif()
    if(NOT EXISTS "${ARA_SDK_PATH}/ARA_API/ARAInterface.h")
        message(FATAL_ERROR "ARA SDK missing. Run the platform bootstrap script or set -DARA_SDK_PATH=/path/to/ARA_SDK.")
    endif()
    add_subdirectory("${JUCE_PATH}" juce-build)
    juce_set_ara_sdk_path("${ARA_SDK_PATH}")
    juce_add_plugin(Mode3
        COMPANY_NAME "Will Ashby"
        COMPANY_WEBSITE "${MODE3_WEBSITE}"
        BUNDLE_ID "com.willashby.mode3"
        PLUGIN_MANUFACTURER_CODE WAsh
        PLUGIN_CODE Md03
        PRODUCT_NAME "Mode3"
        DESCRIPTION "Three-voice varispeed looper"
        FORMATS ${MODE3_PLUGIN_FORMATS}
        IS_ARA_EFFECT TRUE
        IS_SYNTH FALSE
        NEEDS_MIDI_INPUT FALSE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS FALSE
        AU_MAIN_TYPE kAudioUnitType_Effect
        ARA_FACTORY_ID "\"com.willashby.mode3.ara.factory.1\""
        ARA_DOCUMENT_ARCHIVE_ID "\"com.willashby.mode3.ara.document.1\""
        ARA_ANALYSIS_TYPES ""
        ARA_TRANSFORMATION_FLAGS "kARAPlaybackTransformationNoChanges"
        COPY_PLUGIN_AFTER_BUILD ${MODE3_COPY_PLUGIN_AFTER_BUILD})
    juce_generate_juce_header(Mode3)
    target_sources(Mode3 PRIVATE
        Source/PluginProcessor.cpp Source/PluginProcessor.h
        Source/PluginEditor.cpp Source/PluginEditor.h
        Source/OfflineRender.cpp Source/OfflineRender.h
        Source/AudioCapture.cpp Source/AudioCapture.h
        Source/AudioFileWriter.cpp Source/AudioFileWriter.h
        Source/RenderPanel.cpp Source/RenderPanel.h
        Source/ARAParameterBridge.cpp Source/ARAParameterBridge.h
        Source/ARAIntegration.cpp Source/ARAIntegration.h)
    target_compile_definitions(Mode3 PUBLIC
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_DISPLAY_SPLASH_SCREEN=0
        JUCE_REPORT_APP_USAGE=0 JUCE_MODAL_LOOPS_PERMITTED=0
        JUCE_VST3_CAN_REPLACE_VST2=0)
    target_link_libraries(Mode3 PRIVATE mode3_dsp juce::juce_audio_utils
        PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
    if(MODE3_BUILD_TESTS)
        add_executable(mode3_plugin_tests Tests/PluginSmokeTests.cpp)
        target_sources(mode3_plugin_tests PRIVATE
            "${JUCE_PATH}/modules/juce_audio_plugin_client/juce_audio_plugin_client_ARA.cpp")
        target_link_libraries(mode3_plugin_tests PRIVATE Mode3)
        target_include_directories(mode3_plugin_tests PRIVATE
            "$<TARGET_PROPERTY:Mode3,INCLUDE_DIRECTORIES>")
        target_compile_definitions(mode3_plugin_tests PRIVATE
            "$<TARGET_PROPERTY:Mode3,COMPILE_DEFINITIONS>")
        add_dependencies(mode3_plugin_tests Mode3)
        add_test(NAME mode3_plugin_tests COMMAND mode3_plugin_tests)
        set_tests_properties(mode3_plugin_tests PROPERTIES TIMEOUT 60)
        add_executable(mode3_render_tests Tests/OfflineRenderTests.cpp
            "${JUCE_PATH}/modules/juce_audio_plugin_client/juce_audio_plugin_client_ARA.cpp")
        target_link_libraries(mode3_render_tests PRIVATE Mode3)
        target_include_directories(mode3_render_tests PRIVATE
            "$<TARGET_PROPERTY:Mode3,INCLUDE_DIRECTORIES>")
        target_compile_definitions(mode3_render_tests PRIVATE
            "$<TARGET_PROPERTY:Mode3,COMPILE_DEFINITIONS>")
        add_dependencies(mode3_render_tests Mode3)
        add_test(NAME mode3_render_tests COMMAND mode3_render_tests)
        set_tests_properties(mode3_render_tests PROPERTIES TIMEOUT 60)
        add_executable(mode3_capture_tests Tests/AudioCaptureTests.cpp
            "${JUCE_PATH}/modules/juce_audio_plugin_client/juce_audio_plugin_client_ARA.cpp")
        target_link_libraries(mode3_capture_tests PRIVATE Mode3)
        target_include_directories(mode3_capture_tests PRIVATE
            "$<TARGET_PROPERTY:Mode3,INCLUDE_DIRECTORIES>")
        target_compile_definitions(mode3_capture_tests PRIVATE
            "$<TARGET_PROPERTY:Mode3,COMPILE_DEFINITIONS>")
        add_dependencies(mode3_capture_tests Mode3)
        add_test(NAME mode3_capture_tests COMMAND mode3_capture_tests)
        set_tests_properties(mode3_capture_tests PROPERTIES TIMEOUT 90)
        add_executable(mode3_ara_tests Tests/ARAIntegrationTests.cpp
            "${JUCE_PATH}/modules/juce_audio_plugin_client/juce_audio_plugin_client_ARA.cpp"
            "${ARA_SDK_PATH}/ARA_Library/Dispatch/ARAHostDispatch.cpp")
        target_link_libraries(mode3_ara_tests PRIVATE Mode3)
        target_include_directories(mode3_ara_tests PRIVATE
            "$<TARGET_PROPERTY:Mode3,INCLUDE_DIRECTORIES>")
        target_compile_definitions(mode3_ara_tests PRIVATE
            "$<TARGET_PROPERTY:Mode3,COMPILE_DEFINITIONS>")
        add_dependencies(mode3_ara_tests Mode3)
        add_test(NAME mode3_ara_tests COMMAND mode3_ara_tests)
        set_tests_properties(mode3_ara_tests PROPERTIES TIMEOUT 60)
        if(APPLE)
            add_executable(mode3_bundle_tests Tests/MacBundleTests.cpp)
            target_include_directories(mode3_bundle_tests PRIVATE
                "${JUCE_PATH}/modules/juce_audio_processors_headless/format_types/VST3_SDK")
            target_link_libraries(mode3_bundle_tests PRIVATE "-framework AudioToolbox" "-framework CoreFoundation")
            add_dependencies(mode3_bundle_tests Mode3_AU Mode3_VST3)
            foreach(format IN ITEMS AU VST3)
                add_test(NAME mode3_${format}_bundle COMMAND mode3_bundle_tests
                    ${format} "$<TARGET_BUNDLE_DIR:Mode3_${format}>")
                set_tests_properties(mode3_${format}_bundle PROPERTIES TIMEOUT 30)
            endforeach()
            foreach(suite IN ITEMS plugin render capture ara)
                add_test(NAME mode3_${suite}_vst3_tests COMMAND mode3_${suite}_tests)
                set_tests_properties(mode3_${suite}_vst3_tests PROPERTIES
                    ENVIRONMENT "MODE3_TEST_VST3=1" TIMEOUT 90)
            endforeach()
        endif()
    endif()
endif()
