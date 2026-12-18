cmake_minimum_required(VERSION 3.22)

project(BrassBoard VERSION 0.1.0 LANGUAGES C CXX OBJC OBJCXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Build architecture" FORCE)
set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS deployment target")

add_subdirectory(third_party/JUCE)

# Shared core library (Model + Audio + Midi) used by both the GUI app and DSP/plugin verification tests
add_library(BrassBoardCore STATIC
    Source/Model/RigModels.h
    Source/Model/RigSerializer.h
    Source/Model/RigSerializer.cpp
    Source/Audio/ButterworthHighPass.h
    Source/Audio/TunerEngine.h
    Source/Audio/TunerEngine.cpp
    Source/Audio/TempoClock.h
    Source/Audio/TempoClock.cpp
    Source/Audio/FxSlotNode.h
    Source/Audio/FxSlotNode.cpp
    Source/Audio/HighPassFilterProcessor.h
    Source/Audio/HighPassFilterProcessor.cpp
    Source/Audio/PolyPitchShifterProcessor.h
    Source/Audio/PolyPitchShifterProcessor.cpp
    Source/Audio/ChannelStrip.h
    Source/Audio/ChannelStrip.cpp
    Source/Audio/PluginCatalog.h
    Source/Audio/PluginCatalog.cpp
    Source/Audio/AudioEngine.h
    Source/Audio/AudioEngine.cpp
    Source/Midi/MidiBoardTemplate.h
    Source/Midi/MidiBoardTemplate.cpp
    Source/Midi/MidiRouter.h
    Source/Midi/MidiRouter.cpp
)

target_include_directories(BrassBoardCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Source"
)

target_compile_definitions(BrassBoardCore PUBLIC
    JUCE_PLUGINHOST_AU=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_VST=0
    JUCE_PLUGINHOST_LV2=0
    JUCE_PLUGINHOST_ARA=0
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_HOST_CROSS_PLATFORM_UID=1
    JUCE_DISABLE_CAUTIOUS_PARAMETER_ID_CHECKING=1
    JUCE_SILENCE_XCODE_15_LINKER_WARNING=1
    JUCE_MODAL_LOOPS_PERMITTED=1
)

target_link_libraries(BrassBoardCore PUBLIC
    juce::juce_audio_basics
    juce::juce_audio_devices
    juce::juce_audio_formats
    juce::juce_audio_processors
    juce::juce_audio_utils
    juce::juce_core
    juce::juce_data_structures
    juce::juce_dsp
    juce::juce_events
    juce::juce_graphics
    juce::juce_gui_basics
    juce::juce_gui_extra
)

# Main macOS GUI App
juce_add_gui_app(BrassBoard
    PRODUCT_NAME                    "BrassBoard"
    COMPANY_NAME                    "BrassBoard Audio"
    BUNDLE_ID                       "com.brassboard.pedalboard"
    MICROPHONE_PERMISSION_ENABLED   TRUE
    MICROPHONE_PERMISSION_TEXT      "BrassBoard needs access to your audio interface (Focusrite Clarett) to process your live trumpet signal and run the stage tuner."
    BLUETOOTH_PERMISSION_ENABLED    TRUE
    PLUGINHOST_AU                   TRUE
    NEEDS_WEB_BROWSER               FALSE
    NEEDS_CURL                      FALSE
)

target_sources(BrassBoard PRIVATE
    Source/Main.cpp
    Source/UI/Theme.h
    Source/UI/UiHelpers.h
    Source/UI/TunerComponent.h
    Source/UI/TunerComponent.cpp
    Source/UI/FcbBoardComponent.h
    Source/UI/FcbBoardComponent.cpp
    Source/UI/PerformanceView.h
    Source/UI/PerformanceView.cpp
    Source/UI/ChannelNodeSidebar.h
    Source/UI/ChannelNodeSidebar.cpp
    Source/UI/PedalMapperPanel.h
    Source/UI/PedalMapperPanel.cpp
    Source/UI/EditView.h
    Source/UI/EditView.cpp
    Source/UI/PatchGraphComponent.h
    Source/UI/PatchGraphComponent.cpp
    Source/UI/PluginBrowserDialog.h
    Source/UI/PluginBrowserDialog.cpp
    Source/UI/PluginDockComponent.h
    Source/UI/PluginDockComponent.mm
    Source/UI/PluginWindowManager.h
    Source/UI/PluginWindowManager.cpp
    Source/UI/AudioSettingsDialog.h
    Source/UI/AudioSettingsDialog.cpp
    Source/UI/MainComponent.h
    Source/UI/MainComponent.cpp
)

target_compile_definitions(BrassBoard PRIVATE
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:BrassBoard,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:BrassBoard,JUCE_VERSION>"
)

target_link_libraries(BrassBoard PRIVATE
    BrassBoardCore
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
)

if(APPLE)
    option(BRASSBOARD_SYNC_TO_APPLICATIONS "Sync BrassBoard.app to /Applications after building" ON)
    if(BRASSBOARD_SYNC_TO_APPLICATIONS)
        add_custom_command(TARGET BrassBoard POST_BUILD
            COMMAND rsync -a --delete "$<TARGET_BUNDLE_DIR:BrassBoard>/" "/Applications/BrassBoard.app/"
            COMMAND touch "/Applications/BrassBoard.app"
            COMMENT "Syncing BrassBoard.app to /Applications/BrassBoard.app"
            VERBATIM
        )
    endif()
endif()

# Console Test Runner for DSP + real AU/VST3 verification
juce_add_console_app(BrassBoardTests
    PRODUCT_NAME "BrassBoardTests"
    PLUGINHOST_AU TRUE
)

target_sources(BrassBoardTests PRIVATE
    Tests/DspTests.cpp
)

target_link_libraries(BrassBoardTests PRIVATE
    BrassBoardCore
    juce::juce_recommended_config_flags
)
