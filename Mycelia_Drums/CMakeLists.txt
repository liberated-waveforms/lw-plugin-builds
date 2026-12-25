cmake_minimum_required(VERSION 3.22)
project(MyceliaDrums VERSION 0.1.0)

# JUCE is shared with the Delay Lama port (same setup as QueFractal_FX).
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../DelayLama_Port/third_party/JUCE ${CMAKE_BINARY_DIR}/JUCE)

juce_add_plugin(MyceliaDrums
    COMPANY_NAME "Liberated Waveforms"
    PLUGIN_MANUFACTURER_CODE Lwfm
    PLUGIN_CODE Mycl
    PRODUCT_NAME "Mycelia"
    BUNDLE_ID com.liberatedwaveforms.mycelia
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    AU_MAIN_TYPE kAudioUnitType_MusicDevice
    VST3_CATEGORIES Instrument Drum
    COPY_PLUGIN_AFTER_BUILD TRUE
    FORMATS AU VST3)

target_sources(MyceliaDrums PRIVATE Source/Plugin.cpp)
target_compile_features(MyceliaDrums PRIVATE cxx_std_20)
target_compile_definitions(MyceliaDrums PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(MyceliaDrums PRIVATE juce::juce_audio_utils juce::juce_audio_formats
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
