#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "PluginList.h"
#include "WrapRequest.h"

namespace pdcsync
{
namespace
{
bool isMessageThread()
{
    return juce::MessageManager::existsAndIsCurrentThread();
}

juce::String slotId (int slot)
{
    return "slot" + juce::String (slot + 1).paddedLeft ('0', 2);
}
}

// == SlotParameter =========================================================================================
SlotParameter::SlotParameter (PdcSyncProcessor& p, int s)
    : AudioProcessorParameterWithID (juce::ParameterID { slotId (s), 1 }, "Slot " + juce::String (s + 1)),
      owner (p), slot (s)
{
}

void SlotParameter::setValue (float v)
{
    value.store (juce::jlimit (0.0f, 1.0f, v));
    dirty.store (true);
}

juce::String SlotParameter::getName (int maximumLength) const
{
    return owner.slotName (slot).substring (0, maximumLength);
}

juce::String SlotParameter::getText (float v, int maximumLength) const
{
    return owner.slotText (slot, v, maximumLength);
}

float SlotParameter::getValueForText (const juce::String& text) const
{
    const int target = owner.slotTarget (slot);
    if (isMessageThread() && owner.inner != nullptr && juce::isPositiveAndBelow (target, owner.inner->getParameters().size()))
        return owner.inner->getParameters()[target]->getValueForText (text);
    return juce::jlimit (0.0f, 1.0f, text.getFloatValue());
}

// == PdcSyncProcessor ======================================================================================
PdcSyncProcessor::PdcSyncProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withInput ("Sidechain", juce::AudioChannelSet::stereo(), false)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    juce::addDefaultFormatsToManager (formatManager);

    // Offset comes first and keeps the id "offset": a Live control surface script can write to it later.
    offset = new juce::AudioParameterInt (juce::ParameterID { "offset", 1 }, "Offset", 0, maxOffsetSamples, 0,
        juce::AudioParameterIntAttributes()
            .withLabel ("smp")
            .withStringFromValueFunction ([this] (int v, int) { return describeOffset (v); })
            .withValueFromStringFunction ([this] (const juce::String& text)
            {
                const auto t = text.trim().toLowerCase();
                const double number = t.getDoubleValue();
                if (t.endsWith ("ms"))
                    return juce::roundToInt (number * getCurrentSampleRate() / 1000.0);
                return juce::roundToInt (number);
            }));
    addParameter (offset);

    for (int s = 0; s < numSlots; ++s)
    {
        slotTargets[(size_t) s].store (-1);
        slotNames.add ({});
        slots[(size_t) s] = new SlotParameter (*this, s);
        addParameter (slots[(size_t) s]);
    }

    startTimer (250);
}

PdcSyncProcessor::~PdcSyncProcessor()
{
    alive->store (false);
    stopTimer();
    if (inner != nullptr)
    {
        inner->removeListener (this);
        inner->releaseResources();
    }
    inner.reset();
}

juce::String PdcSyncProcessor::describeOffset (int samples) const
{
    const double ms = samples * 1000.0 / getCurrentSampleRate();
    return juce::String (samples) + " smp (" + juce::String (ms, ms < 100.0 ? 2 : 1) + " ms)";
}

// -- audio -------------------------------------------------------------------------------------------------
bool PdcSyncProcessor::isBusesLayoutSupported (const BusesLayout& layout) const
{
    const auto in = layout.getMainInputChannelSet(), out = layout.getMainOutputChannelSet();
    if (in != out || (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()))
        return false;
    if (layout.inputBuses.size() > 1)
    {
        const auto side = layout.getChannelSet (true, 1);
        if (! side.isDisabled() && side != juce::AudioChannelSet::mono() && side != juce::AudioChannelSet::stereo())
            return false;
    }
    return true;
}

void PdcSyncProcessor::prepareToPlay (double sampleRate, int maximumBlock)
{
    currentRate.store (sampleRate);
    currentBlock = juce::jmax (1, maximumBlock);
    prepared = true;
    bool later = false;
    {
        const juce::ScopedLock sl (innerLock);
        if (inner != nullptr)
        {
            const bool unchanged = innerSetup.ready
                                && juce::approximatelyEqual (innerSetup.rate, sampleRate)
                                && innerSetup.block == currentBlock
                                && innerSetup.layout == getBusesLayout();
            if (unchanged)
                inner->setNonRealtime (isNonRealtime());    // a flag only; VST3 gets kOffline with each block
            else if (isMessageThread())
                innerSetup = setUpInner (*inner);
            else
                later = ! innerPending.exchange (true);
        }
        allocateScratch();
    }
    if (later)
        juce::MessageManager::callAsync ([this, flag = alive] { if (flag->load()) prepareInnerNow(); });
    syncLatency();
}

void PdcSyncProcessor::prepareInnerNow()
{
    {
        const juce::ScopedLock sl (innerLock);
        if (inner != nullptr && prepared && innerPending.load())
            innerSetup = setUpInner (*inner);
        innerPending.store (false);
    }
    syncLatency();
}

void PdcSyncProcessor::releaseResources()
{
    const juce::ScopedLock sl (innerLock);
    if (inner != nullptr)
        inner->releaseResources();
    innerSetup.ready = false;
    innerPending.store (false);
    prepared = false;
}

PdcSyncProcessor::InnerSetup PdcSyncProcessor::setUpInner (juce::AudioPluginInstance& p)
{
    p.releaseResources();

    // Same layout as ours: main in/out, and our sidechain into the plugin's second input when it has one.
    const auto ours = getBusesLayout();
    auto wanted = p.getBusesLayout();
    for (int b = 0; b < wanted.inputBuses.size(); ++b)
        wanted.inputBuses.getReference (b) = b == 0 ? ours.getMainInputChannelSet()
                                           : (b == 1 && ours.inputBuses.size() > 1) ? ours.getChannelSet (true, 1)
                                                                                     : juce::AudioChannelSet::disabled();
    for (int b = 0; b < wanted.outputBuses.size(); ++b)
        wanted.outputBuses.getReference (b) = b == 0 ? ours.getMainOutputChannelSet() : juce::AudioChannelSet::disabled();

    if (! p.setBusesLayout (wanted))
    {
        auto noSide = wanted;
        for (int b = 1; b < noSide.inputBuses.size(); ++b)
            noSide.inputBuses.getReference (b) = juce::AudioChannelSet::disabled();
        if (! p.setBusesLayout (noSide))
        {
            auto stereo = noSide;      // a plugin that only does stereo: we map channels in processBlock
            if (stereo.inputBuses.size() > 0)
                stereo.inputBuses.getReference (0) = juce::AudioChannelSet::stereo();
            if (stereo.outputBuses.size() > 0)
                stereo.outputBuses.getReference (0) = juce::AudioChannelSet::stereo();
            p.setBusesLayout (stereo);  // refused too: the plugin keeps its own layout, still mapped below
        }
    }

    p.setPlayHead (&shiftedPlayHead);
    p.setNonRealtime (isNonRealtime());
    p.setRateAndBufferSizeDetails (currentRate.load(), currentBlock);
    if (! prepared)
        return {};                                              // our own prepareToPlay does it
    p.prepareToPlay (currentRate.load(), currentBlock);
    return { currentRate.load(), currentBlock, getBusesLayout(), true };
}

void PdcSyncProcessor::allocateScratch()
{
    const int channels = inner != nullptr ? juce::jmax (1, inner->getTotalNumInputChannels(), inner->getTotalNumOutputChannels()) : 1;
    if (channels != scratchChannels || currentBlock > scratchSamples)
    {
        scratchChannels = channels;
        scratchSamples = juce::jmax (currentBlock, scratchSamples);
        scratch.setSize (scratchChannels, scratchSamples, false, true, true);
    }
}

void PdcSyncProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    const double rate = currentRate.load();

    // 1. the position the inner plugin should see
    juce::Optional<juce::AudioPlayHead::PositionInfo> hostPos;
    if (auto* head = getPlayHead())
        hostPos = head->getPosition();
    juce::Optional<juce::AudioPlayHead::PositionInfo> innerPos;
    if (hostPos.hasValue())
    {
        innerPos = shift (*hostPos, (double) offset->get(), rate);
        readoutHostPpq.store (hostPos->getPpqPosition().orFallback (0.0));
        readoutInnerPpq.store (innerPos->getPpqPosition().orFallback (0.0));
        readoutPlaying.store (hostPos->getIsPlaying());
    }
    readoutHasPosition.store (hostPos.hasValue());

    const juce::ScopedTryLock sl (innerLock);
    if (! sl.isLocked() || inner == nullptr || n == 0 || ! innerSetup.ready || innerPending.load())
        return;     // nothing hosted (or it is being swapped or re-prepared): the audio passes through

    shiftedPlayHead.set (innerPos);
    if (inner->getPlayHead() != &shiftedPlayHead)
        inner->setPlayHead (&shiftedPlayHead);
    if (inner->isNonRealtime() != isNonRealtime())
        inner->setNonRealtime (isNonRealtime());

    // 2. host automation of the slots goes on to the inner plugin
    const auto& params = inner->getParameters();
    for (int s = 0; s < numSlots; ++s)
    {
        auto& slot = *slots[(size_t) s];
        if (! slot.dirty.exchange (false))
            continue;
        const int target = slotTargets[(size_t) s].load();
        if (juce::isPositiveAndBelow (target, params.size()))
        {
            const float v = slot.value.load();
            if (std::abs (params[target]->getValue() - v) > 1.0e-6f)
                params[target]->setValue (v);
        }
    }

    // 3. our buses into the inner plugin's buses
    if (n > scratchSamples)
    {
        scratchSamples = n;     // a host that goes over the block size it announced: rare, allocates once
        scratch.setSize (scratchChannels, scratchSamples, false, true, true);
    }
    juce::AudioBuffer<float> io (scratch.getArrayOfWritePointers(), scratchChannels, n);
    io.clear();

    const int innerInBuses = inner->getBusCount (true);
    for (int b = 0; b < innerInBuses && b < 2; ++b)
    {
        const int dstChannels = inner->getChannelCountOfBus (true, b);
        const int srcChannels = b < getBusCount (true) ? getChannelCountOfBus (true, b) : 0;
        if (dstChannels == 0 || srcChannels == 0)
            continue;
        for (int ch = 0; ch < dstChannels; ++ch)
        {
            const int src = getChannelIndexInProcessBlockBuffer (true, b, juce::jmin (ch, srcChannels - 1));
            const int dst = inner->getChannelIndexInProcessBlockBuffer (true, b, ch);
            if (src < buffer.getNumChannels() && dst < scratchChannels)
                io.copyFrom (dst, 0, buffer, src, 0, n);
        }
    }

    inner->processBlock (io, midi);

    const int outChannels = getChannelCountOfBus (false, 0);
    const int innerOut = inner->getBusCount (false) > 0 ? inner->getChannelCountOfBus (false, 0) : 0;
    if (innerOut > 0)
        for (int ch = 0; ch < outChannels; ++ch)
        {
            const int src = inner->getChannelIndexInProcessBlockBuffer (false, 0, juce::jmin (ch, innerOut - 1));
            const int dst = getChannelIndexInProcessBlockBuffer (false, 0, ch);
            if (src < scratchChannels && dst < buffer.getNumChannels())
                buffer.copyFrom (dst, 0, io, src, 0, n);
        }
}

double PdcSyncProcessor::getTailLengthSeconds() const
{
    return inner != nullptr ? inner->getTailLengthSeconds() : 0.0;
}

PdcSyncProcessor::Readout PdcSyncProcessor::getReadout() const
{
    return { readoutHasPosition.load(), readoutPlaying.load(), readoutHostPpq.load(), readoutInnerPpq.load() };
}

// -- the hosted plugin -------------------------------------------------------------------------------------
juce::String PdcSyncProcessor::loadPlugin (const juce::String& formatName, const juce::String& fileOrIdentifier)
{
    for (auto* format : formatManager.getFormats())
    {
        if (format->getName() != formatName)
            continue;
        juce::OwnedArray<juce::PluginDescription> found;
        format->findAllTypesForFile (found, fileOrIdentifier);
        if (found.isEmpty())
            return "no plugin found in " + fileOrIdentifier;
        return loadPlugin (*found.getFirst(), nullptr);
    }
    return "unknown plugin format " + formatName;
}

juce::String PdcSyncProcessor::loadPlugin (const juce::PluginDescription& desc, const juce::MemoryBlock* state)
{
    jassert (isMessageThread());
    juce::String error;
    auto instance = formatManager.createPluginInstance (desc, currentRate.load(), currentBlock, error);
    if (instance == nullptr)
        return error.isNotEmpty() ? error : "could not load " + desc.name;

    const auto setup = setUpInner (*instance);
    if (state != nullptr && state->getSize() > 0)
        instance->setStateInformation (state->getData(), (int) state->getSize());

    installInner (std::move (instance), desc, setup);
    if (state == nullptr)
        fillSlotsInOrder();
    return {};
}

void PdcSyncProcessor::installInner (std::unique_ptr<juce::AudioPluginInstance> next, const juce::PluginDescription& desc,
                                     const InnerSetup& setup)
{
    if (onInnerAboutToChange)
        onInnerAboutToChange();     // the editor drops the old plugin's editor first

    std::unique_ptr<juce::AudioPluginInstance> old;
    {
        const juce::ScopedLock sl (innerLock);
        old = std::move (inner);
        inner = std::move (next);
        innerDescription = desc;
        innerSetup = setup;
        innerPending.store (false);
        allocateScratch();
    }
    if (old != nullptr)
    {
        old->removeListener (this);
        old->releaseResources();
        old.reset();
    }
    if (inner != nullptr)
        inner->addListener (this);

    for (auto& t : slotTargets)
        t.store (-1);
    missingInnerXml.reset();
    missingMessage.clear();
    syncLatency();
    slotsChanged();

    if (onInnerChanged)
        onInnerChanged();
}

void PdcSyncProcessor::unloadPlugin()
{
    installInner (nullptr, {}, {});
}

void PdcSyncProcessor::syncLatency()
{
    const int latency = inner != nullptr ? inner->getLatencySamples() : 0;
    if (latency != getLatencySamples())
        setLatencySamples (latency);
}

void PdcSyncProcessor::timerCallback()
{
    syncLatency();      // also covers plugins that change latency without telling their host

    if (wrapTicks >= 0 && ++wrapTicks >= 2)     // from 0.5 s to 3 s after it was made
    {
        if (inner != nullptr || missingInnerXml != nullptr || stateWasSet.load() || wrapTicks > 12 || takeWrapRequest())
            wrapTicks = -1;
    }
}

bool PdcSyncProcessor::takeWrapRequest()
{
    const auto dir = wrap::folder();
    const auto request = wrap::claim (dir, 20000);
    if (! request.has_value())
        return false;

    const auto choices = findInstalledEffects (formatManager);
    const auto* choice = wrap::pickPlugin (choices, request->name, request->format);
    if (choice == nullptr)
    {
        wrap::writeResult (dir, request->id, false, "PDC Sync found no VST3 or AU effect named \"" + request->name + "\"");
        return true;
    }
    const auto error = loadPlugin (choice->format, choice->fileOrIdentifier);
    if (error.isNotEmpty() || inner == nullptr)
    {
        wrap::writeResult (dir, request->id, false, choice->name + " did not load in PDC Sync: " + error);
        return true;
    }
    const int set = wrap::applyParams (*inner, request->params);
    wrap::writeResult (dir, request->id, true, choice->name + " (" + (choice->format == "VST3" ? "VST3" : "AU") + "), "
                                                   + juce::String (set) + (set == 1 ? " parameter value" : " parameter values") + " carried over");
    return true;
}

// -- listening to the inner plugin -------------------------------------------------------------------------
void PdcSyncProcessor::forEachSlotOf (int innerIndex, const std::function<void (SlotParameter&)>& fn)
{
    for (int s = 0; s < numSlots; ++s)
        if (slotTargets[(size_t) s].load() == innerIndex)
            fn (*slots[(size_t) s]);
}

void PdcSyncProcessor::audioProcessorParameterChanged (juce::AudioProcessor*, int index, float value)
{
    forEachSlotOf (index, [value] (SlotParameter& slot)
    {
        if (std::abs (slot.getValue() - value) > 1.0e-6f)
        {
            slot.setValueNotifyingHost (value);     // Live sees (and can record) changes made in the plugin's UI
            slot.dirty.store (false);               // the inner plugin already has this value
        }
    });
}

void PdcSyncProcessor::audioProcessorChanged (juce::AudioProcessor*, const juce::AudioProcessorListener::ChangeDetails& details)
{
    juce::MessageManager::callAsync ([this, details, flag = alive]
    {
        if (! flag->load())
            return;
        if (details.latencyChanged)
            syncLatency();
        if (details.parameterInfoChanged)
            slotsChanged();
    });
}

void PdcSyncProcessor::audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index)
{
    if (learning.load())
    {
        auto learn = [this, index]
        {
            for (auto& t : slotTargets)
                if (t.load() == index)
                    return;
            assignSlot (learnNext, index);
            learnNext = (learnNext + 1) % numSlots;
        };
        if (isMessageThread())
            learn();
        else
            juce::MessageManager::callAsync ([learn, flag = alive] { if (flag->load()) learn(); });
    }
    forEachSlotOf (index, [] (SlotParameter& slot) { slot.beginChangeGesture(); });
}

void PdcSyncProcessor::audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int index)
{
    forEachSlotOf (index, [] (SlotParameter& slot) { slot.endChangeGesture(); });
}

// -- slots -------------------------------------------------------------------------------------------------
void PdcSyncProcessor::setLearning (bool shouldLearn)
{
    if (shouldLearn && ! learning.load())
    {
        for (auto& t : slotTargets)
            t.store (-1);
        learnNext = 0;
        slotsChanged();
    }
    learning.store (shouldLearn);
}

void PdcSyncProcessor::clearSlots()
{
    for (auto& t : slotTargets)
        t.store (-1);
    learnNext = 0;
    slotsChanged();
}

void PdcSyncProcessor::fillSlotsInOrder()
{
    for (auto& t : slotTargets)
        t.store (-1);
    if (inner != nullptr)
    {
        int s = 0;
        const auto& params = inner->getParameters();
        for (int i = 0; i < params.size() && s < numSlots; ++i)
            if (params[i]->isAutomatable())
                slotTargets[(size_t) s++].store (i);
    }
    learnNext = 0;
    slotsChanged();
}

void PdcSyncProcessor::assignSlot (int slot, int innerIndex)
{
    slotTargets[(size_t) slot].store (innerIndex);
    slotsChanged();
}

void PdcSyncProcessor::slotsChanged()
{
    jassert (isMessageThread());
    juce::StringArray names;
    for (int s = 0; s < numSlots; ++s)
    {
        const int target = slotTargets[(size_t) s].load();
        juce::String name;
        if (inner != nullptr && juce::isPositiveAndBelow (target, inner->getParameters().size()))
        {
            auto* p = inner->getParameters()[target];
            name = "S" + juce::String (s + 1) + " " + p->getName (64);
            slots[(size_t) s]->setValueQuietly (p->getValue());
        }
        else
        {
            name = "Slot " + juce::String (s + 1) + " (free)";
        }
        names.add (name);
    }
    {
        const juce::SpinLock::ScopedLockType sl (slotNameLock);
        slotNames = names;
    }
    updateHostDisplay (juce::AudioProcessorListener::ChangeDetails().withParameterInfoChanged (true));
    if (onSlotsChanged)
        onSlotsChanged();
}

juce::String PdcSyncProcessor::slotName (int slot) const
{
    const juce::SpinLock::ScopedLockType sl (slotNameLock);
    const auto name = slotNames[slot];
    return name.isNotEmpty() ? name : "Slot " + juce::String (slot + 1);
}

juce::String PdcSyncProcessor::slotText (int slot, float value, int maxLength) const
{
    const int target = slotTargets[(size_t) slot].load();
    if (isMessageThread() && inner != nullptr && juce::isPositiveAndBelow (target, inner->getParameters().size()))
        return inner->getParameters()[target]->getText (value, maxLength);
    return juce::String (value, 3);
}

// -- state -------------------------------------------------------------------------------------------------
void PdcSyncProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement root ("PDCSYNC");
    root.setAttribute ("version", 1);
    root.setAttribute ("offset", offset->get());

    if (inner != nullptr)
    {
        auto* x = root.createNewChildElement ("INNER");
        x->addChildElement (innerDescription.createXml().release());
        juce::MemoryBlock state;
        inner->getStateInformation (state);
        x->createNewChildElement ("STATE")->addTextElement (state.toBase64Encoding());
    }
    else if (missingInnerXml != nullptr)
    {
        root.addChildElement (new juce::XmlElement (*missingInnerXml));
    }

    auto* s = root.createNewChildElement ("SLOTS");
    for (int i = 0; i < numSlots; ++i)
    {
        auto* e = s->createNewChildElement ("SLOT");
        e->setAttribute ("index", i);
        e->setAttribute ("target", slotTargets[(size_t) i].load());
    }
    copyXmlToBinary (root, dest);
}

void PdcSyncProcessor::setStateInformation (const void* data, int size)
{
    auto root = getXmlFromBinary (data, size);
    if (root == nullptr || ! root->hasTagName ("PDCSYNC"))
        return;
    stateWasSet.store (true);

    *offset = juce::jlimit (0, maxOffsetSamples, root->getIntAttribute ("offset", 0));

    std::shared_ptr<juce::XmlElement> innerXml;
    if (auto* x = root->getChildByName ("INNER"))
        innerXml = std::make_shared<juce::XmlElement> (*x);
    std::array<int, numSlots> targets;
    targets.fill (-1);
    if (auto* s = root->getChildByName ("SLOTS"))
        for (auto* e : s->getChildWithTagNameIterator ("SLOT"))
        {
            const int i = e->getIntAttribute ("index", -1);
            if (juce::isPositiveAndBelow (i, numSlots))
                targets[(size_t) i] = e->getIntAttribute ("target", -1);
        }

    auto restore = [this, innerXml, targets]
    {
        if (innerXml == nullptr)
        {
            unloadPlugin();
            return;
        }
        juce::PluginDescription desc;
        const auto* descXml = innerXml->getChildByName ("PLUGIN");
        if (descXml == nullptr || ! desc.loadFromXml (*descXml))
            return;
        juce::MemoryBlock state;
        if (auto* st = innerXml->getChildByName ("STATE"))
            state.fromBase64Encoding (st->getAllSubText());

        const auto error = loadPlugin (desc, &state);
        if (error.isNotEmpty())
        {
            unloadPlugin();
            missingInnerXml = std::make_unique<juce::XmlElement> (*innerXml);
            missingMessage = desc.name + " (" + desc.pluginFormatName + ") did not load: " + error;
            if (onInnerChanged)
                onInnerChanged();
            return;
        }
        for (int s = 0; s < numSlots; ++s)
            slotTargets[(size_t) s].store (targets[(size_t) s]);
        slotsChanged();
    };

    if (isMessageThread())
        restore();
    else
        juce::MessageManager::callAsync ([restore, flag = alive] { if (flag->load()) restore(); });
}

juce::AudioProcessorEditor* PdcSyncProcessor::createEditor()
{
    return new PdcSyncEditor (*this);
}
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new pdcsync::PdcSyncProcessor();
}
