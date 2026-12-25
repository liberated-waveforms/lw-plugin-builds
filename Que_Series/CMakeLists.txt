cmake_minimum_required(VERSION 3.22)
project(QueSeries VERSION 1.0.0)

# JUCE is shared with the Delay Lama port. juce::dsp::FFT runs on Apple vDSP on macOS.
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../DelayLama_Port/third_party/JUCE ${CMAKE_BINARY_DIR}/JUCE)
juce_add_binary_data(QueFiles SOURCES Fonts/BebasNeue-Regular.ttf Fonts/JetBrainsMono-Bold.ttf Shared/logo.png)

function(que_plugin name code id categories)
    juce_add_plugin(${name} COMPANY_NAME "Liberated Waveforms" PLUGIN_MANUFACTURER_CODE Lwfm PLUGIN_CODE ${code} PRODUCT_NAME "${name}"
        BUNDLE_ID com.liberatedwaveforms.que.${id} IS_SYNTH FALSE NEEDS_MIDI_INPUT FALSE NEEDS_MIDI_OUTPUT FALSE IS_MIDI_EFFECT FALSE
        AU_MAIN_TYPE kAudioUnitType_Effect VST3_CATEGORIES ${categories} COPY_PLUGIN_AFTER_BUILD FALSE FORMATS AU VST3)
    target_sources(${name} PRIVATE ${name}/Plugin.cpp)
    target_compile_features(${name} PRIVATE cxx_std_20)
    target_compile_definitions(${name} PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
    target_link_libraries(${name} PRIVATE QueFiles juce::juce_audio_utils juce::juce_dsp
        PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
endfunction()

que_plugin(QueMorph Qumo morph Fx)
que_plugin(QueCepstral Quce cepstral "Fx;Pitch Shift")
que_plugin(QueFractal Qufr fractal Fx)

# Fractal Grain, the store's copy: an instrument, and its own code so it never takes the place of Rice's installed one.
juce_add_plugin(FractalGrain COMPANY_NAME "Liberated Waveforms" PLUGIN_MANUFACTURER_CODE Lwfm PLUGIN_CODE Frgn PRODUCT_NAME "Fractal Grain"
    BUNDLE_ID com.liberatedwaveforms.store.fractalgrain IS_SYNTH TRUE NEEDS_MIDI_INPUT TRUE NEEDS_MIDI_OUTPUT FALSE IS_MIDI_EFFECT FALSE
    AU_MAIN_TYPE kAudioUnitType_MusicDevice VST3_CATEGORIES Instrument Synth COPY_PLUGIN_AFTER_BUILD FALSE FORMATS AU VST3)
target_sources(FractalGrain PRIVATE FractalGrain/Plugin.cpp)
target_compile_features(FractalGrain PRIVATE cxx_std_20)
target_compile_definitions(FractalGrain PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(FractalGrain PRIVATE QueFiles juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
