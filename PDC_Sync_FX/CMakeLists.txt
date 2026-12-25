cmake_minimum_required(VERSION 3.22)
project(PDCSyncFX VERSION 0.1.0)

# Universal unless told otherwise: Live 12 Suite runs native arm64, and the same bundle still loads in Live under Rosetta.
if(NOT CMAKE_OSX_ARCHITECTURES)
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "" FORCE)
endif()

# JUCE 8.0.15 is shared with the Delay Lama port (same include as Quefrency_FX). Not modified here.
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../DelayLama_Port/third_party/JUCE ${CMAKE_BINARY_DIR}/JUCE)

juce_add_plugin(PDCSyncFX
    COMPANY_NAME "Liberated Waveforms"
    PLUGIN_MANUFACTURER_CODE Lwfm
    PLUGIN_CODE Pdcs
    PRODUCT_NAME "PDC Sync"
    BUNDLE_ID com.liberatedwaveforms.pdcsync
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    AU_MAIN_TYPE kAudioUnitType_Effect
    VST3_CATEGORIES Fx Tools
    COPY_PLUGIN_AFTER_BUILD TRUE
    FORMATS AU VST3)

set(PDC_SYNC_COMMON_DEFS
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_AU=1)
# No 2080 hidden MIDI-CC parameters on the VST3: Live then shows Offset and the slots without Configure mode.
set(PDC_SYNC_PLUGIN_DEFS JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0)

target_sources(PDCSyncFX PRIVATE Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/PluginList.cpp Source/WrapRequest.cpp)
target_include_directories(PDCSyncFX PRIVATE Source)
target_compile_features(PDCSyncFX PRIVATE cxx_std_20)
target_compile_definitions(PDCSyncFX PUBLIC ${PDC_SYNC_COMMON_DEFS} ${PDC_SYNC_PLUGIN_DEFS})
target_link_libraries(PDCSyncFX PRIVATE juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# Offline checks: the play head math, and a host run that loads the built wrapper with a plugin inside it.
juce_add_console_app(pdc_sync_check PRODUCT_NAME "pdc_sync_check")
target_sources(pdc_sync_check PRIVATE tools/check/main.cpp)
target_include_directories(pdc_sync_check PRIVATE Source)
target_compile_features(pdc_sync_check PRIVATE cxx_std_20)
target_compile_definitions(pdc_sync_check PRIVATE ${PDC_SYNC_COMMON_DEFS} JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(pdc_sync_check PRIVATE juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags)

# For the Live extension's "Delay Compensate Track": tells whether a plugin's sound follows the play head position
# (tools/timed/main.cpp). Installed next to the extension's files, where the extension runs it.
juce_add_console_app(pdc_sync_timed PRODUCT_NAME "pdc_sync_timed")
target_sources(pdc_sync_timed PRIVATE tools/timed/main.cpp Source/PluginList.cpp Source/WrapRequest.cpp)
target_include_directories(pdc_sync_timed PRIVATE Source)
target_compile_features(pdc_sync_timed PRIVATE cxx_std_20)
target_compile_definitions(pdc_sync_timed PRIVATE ${PDC_SYNC_COMMON_DEFS} JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(pdc_sync_timed PRIVATE juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags)
add_custom_command(TARGET pdc_sync_timed POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$ENV{HOME}/Library/Application Support/PDC Sync/bin"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:pdc_sync_timed>" "$ENV{HOME}/Library/Application Support/PDC Sync/bin/pdc_sync_timed")

# Test-only inner plugin for the host check: reports the play head it receives as audio. Never installed.
juce_add_plugin(PlayheadProbe
    COMPANY_NAME "Liberated Waveforms"
    PLUGIN_MANUFACTURER_CODE Lwfm
    PLUGIN_CODE Pdpr
    PRODUCT_NAME "Playhead Probe"
    BUNDLE_ID com.liberatedwaveforms.playheadprobe
    COPY_PLUGIN_AFTER_BUILD FALSE
    FORMATS VST3)
target_sources(PlayheadProbe PRIVATE tools/probe/Probe.cpp)
target_compile_features(PlayheadProbe PRIVATE cxx_std_20)
target_compile_definitions(PlayheadProbe PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(PlayheadProbe PRIVATE juce::juce_audio_processors
    PUBLIC juce::juce_recommended_config_flags)
