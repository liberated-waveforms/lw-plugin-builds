// PDC Sync: hosts one VST3/AU effect and gives it the host's song position moved back by Offset samples,
// so tempo-synced effects behind latency-adding devices in Ableton Live line up with the music again.
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "ShiftedPlayHead.h"

namespace pdcsync
{
class PdcSyncProcessor;

/** One of the fixed bank of parameters that forward to the hosted plugin, so Live can automate them. */
class SlotParameter final : public juce::AudioProcessorParameterWithID
{
public:
    SlotParameter (PdcSyncProcessor&, int slot);

    float getValue() const override                 { return value.load(); }
    void setValue (float) override;
    float getDefaultValue() const override          { return 0.0f; }
    juce::String getName (int maximumLength) const override;
    juce::String getLabel() const override          { return {}; }
    juce::String getText (float, int) const override;
    float getValueForText (const juce::String&) const override;
    bool isAutomatable() const override             { return true; }

    /** Sets the value without telling the inner plugin (it already has it). */
    void setValueQuietly (float v)                  { value.store (v); dirty.store (false); }

    std::atomic<float> value { 0.0f };
    std::atomic<bool> dirty { false };      // the host changed it: the audio thread passes it on

private:
    PdcSyncProcessor& owner;
    const int slot;
};

class PdcSyncProcessor final : public juce::AudioProcessor,
                               private juce::AudioProcessorListener,
                               private juce::Timer
{
public:
    static constexpr int numSlots = 16;
    static constexpr int maxOffsetSamples = 48000;

    PdcSyncProcessor();
    ~PdcSyncProcessor() override;

    // -- AudioProcessor
    void prepareToPlay (double sampleRate, int maximumBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                 { return true; }
    const juce::String getName() const override     { return "PDC Sync"; }
    bool acceptsMidi() const override               { return true; }
    bool producesMidi() const override              { return false; }
    bool isMidiEffect() const override              { return false; }
    double getTailLengthSeconds() const override;
    int getNumPrograms() override                   { return 1; }
    int getCurrentProgram() override                { return 0; }
    void setCurrentProgram (int) override           {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // -- the hosted plugin (message thread)
    juce::AudioPluginFormatManager& formats()       { return formatManager; }
    /** Loads the plugin and makes it the hosted one. Returns an error message, empty when it worked. */
    juce::String loadPlugin (const juce::String& format, const juce::String& fileOrIdentifier);
    juce::String loadPlugin (const juce::PluginDescription&, const juce::MemoryBlock* stateToRestore);
    void unloadPlugin();
    juce::AudioPluginInstance* getInner() const     { return inner.get(); }
    /** A saved plugin that could not be loaded: its name and why. Its state is kept and saved again. */
    juce::String getMissingPluginMessage() const    { return missingMessage; }

    // -- parameters
    juce::AudioParameterInt& offsetParameter()      { return *offset; }
    double getCurrentSampleRate() const             { return currentRate.load(); }
    juce::String describeOffset (int samples) const;

    // -- slot mapping (message thread)
    void setLearning (bool shouldLearn);
    bool isLearning() const                         { return learning.load(); }
    void clearSlots();
    void fillSlotsInOrder();
    int slotTarget (int slot) const                 { return slotTargets[(size_t) slot].load(); }

    // -- what the editor shows
    struct Readout
    {
        bool hasPosition = false, playing = false;
        double hostPpq = 0, innerPpq = 0;
    };
    Readout getReadout() const;

    /** Tells the editor to drop the inner plugin's editor (before a swap) and to make a new one (after). */
    std::function<void()> onInnerAboutToChange, onInnerChanged, onSlotsChanged;

private:
    friend class SlotParameter;

    // AudioProcessorListener on the inner plugin
    void audioProcessorParameterChanged (juce::AudioProcessor*, int index, float value) override;
    void audioProcessorChanged (juce::AudioProcessor*, const juce::AudioProcessorListener::ChangeDetails&) override;
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index) override;
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int index) override;
    void timerCallback() override;
    bool takeWrapRequest();     // a "Delay Compensate" request from the Live extension; true when one was taken

    // What the hosted plugin was last prepared with. A prepareToPlay with the same values (Live switching offline
    // render for a bounce or freeze) leaves it as it is: re-preparing a VST3 waits for the message thread, which
    // deadlocks when the host calls from another thread while the message thread waits for audio.
    struct InnerSetup
    {
        double rate = 0.0;
        int block = 0;
        BusesLayout layout;
        bool ready = false;
    };

    InnerSetup setUpInner (juce::AudioPluginInstance&); // layout, rate, block, play head; message thread only
    void prepareInnerNow();                             // message thread: the re-prepare a host thread asked for
    void installInner (std::unique_ptr<juce::AudioPluginInstance>, const juce::PluginDescription&, const InnerSetup&);
    void allocateScratch();
    void syncLatency();
    void slotsChanged();
    juce::String slotName (int slot) const;
    juce::String slotText (int slot, float value, int maxLength) const;
    void assignSlot (int slot, int innerIndex);
    void forEachSlotOf (int innerIndex, const std::function<void (SlotParameter&)>&);

    juce::AudioPluginFormatManager formatManager;
    std::unique_ptr<juce::AudioPluginInstance> inner;
    juce::PluginDescription innerDescription;
    juce::CriticalSection innerLock;            // audio thread vs. swapping the plugin
    InnerSetup innerSetup;                      // under innerLock
    std::atomic<bool> innerPending { false };   // waiting for prepareInnerNow: audio passes through until then

    ShiftedPlayHead shiftedPlayHead;
    juce::AudioBuffer<float> scratch;
    int scratchChannels = 0, scratchSamples = 0;

    juce::AudioParameterInt* offset = nullptr;
    std::array<SlotParameter*, numSlots> slots {};
    std::array<std::atomic<int>, numSlots> slotTargets;
    mutable juce::SpinLock slotNameLock;
    juce::StringArray slotNames;                // cached for calls that do not come on the message thread

    std::atomic<bool> learning { false };
    int learnNext = 0;

    std::atomic<double> currentRate { 44100.0 };
    int currentBlock = 512;
    bool prepared = false;

    std::atomic<bool> readoutHasPosition { false }, readoutPlaying { false };
    std::atomic<double> readoutHostPpq { 0.0 }, readoutInnerPpq { 0.0 };

    // a saved plugin that is not on this Mac: kept as it was so saving does not lose it
    std::unique_ptr<juce::XmlElement> missingInnerXml;
    juce::String missingMessage;

    // A new, empty PDC Sync looks for a wrap request (WrapRequest.h) during its first 3 seconds, unless Live has
    // restored a saved state into it. -1 once it is done looking.
    std::atomic<bool> stateWasSet { false };
    int wrapTicks = 0;

    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PdcSyncProcessor)
};
}
