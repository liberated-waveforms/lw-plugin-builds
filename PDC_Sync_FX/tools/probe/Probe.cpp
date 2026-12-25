// Playhead Probe: test-only plugin (built, never installed). Writes the play head it is given into its output:
// channel 0 = ppqPosition at the block start, channel 1 = timeInSamples at the block start (both held for the block).
#include <juce_audio_processors/juce_audio_processors.h>

class Probe final : public juce::AudioProcessor
{
public:
    Probe() : AudioProcessor (BusesProperties().withInput ("In", juce::AudioChannelSet::stereo(), true)
                                               .withOutput ("Out", juce::AudioChannelSet::stereo(), true)) {}
    const juce::String getName() const override { return "Playhead Probe"; }
    void prepareToPlay (double, int) override { setLatencySamples (256); }
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override
    {
        float ppq = -1.0e6f, smp = -1.0e9f;
        if (auto* ph = getPlayHead())
            if (auto pos = ph->getPosition())
            {
                if (auto p = pos->getPpqPosition()) ppq = (float) *p;
                if (auto t = pos->getTimeInSamples()) smp = (float) *t;
            }
        juce::FloatVectorOperations::fill (buf.getWritePointer (0), ppq, buf.getNumSamples());
        if (buf.getNumChannels() > 1)
            juce::FloatVectorOperations::fill (buf.getWritePointer (1), smp, buf.getNumSamples());
    }
    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Probe(); }
