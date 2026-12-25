// The wrapper's window: a header with the plugin picker, Offset and the slot bank, and the hosted plugin's own
// editor below it.
#pragma once
#include "PluginProcessor.h"
#include "PluginList.h"

namespace pdcsync
{
class PdcSyncEditor final : public juce::AudioProcessorEditor,
                            private juce::ComponentListener,
                            private juce::Timer
{
public:
    explicit PdcSyncEditor (PdcSyncProcessor&);
    ~PdcSyncEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void componentMovedOrResized (juce::Component&, bool wasMoved, bool wasResized) override;
    void timerCallback() override;

    void attachInner();
    void dropInner();
    void fitToInner();
    void showPluginMenu();
    void showSlotMenu();
    void refreshLabels();

    PdcSyncProcessor& proc;
    juce::LookAndFeel_V4 look;
    juce::TextButton pluginButton, slotButton;
    juce::Slider offsetSlider;
    std::unique_ptr<juce::SliderParameterAttachment> offsetAttachment;
    juce::Label offsetLabel;
    juce::String status, error;
    std::vector<PluginChoice> choices;
    std::unique_ptr<juce::AudioProcessorEditor> innerEditor;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PdcSyncEditor)
};
}
