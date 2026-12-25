#include "PluginEditor.h"

namespace pdcsync
{
namespace
{
const juce::Colour black { 0xff000000 }, panel { 0xff111111 }, bone { 0xfff5f5dc }, purple { 0xffb612e5 },
                   lime { 0xffa3ff12 }, dim { 0xff8a8a7a }, red { 0xffff5a5a };
constexpr int headerHeight = 66, minWidth = 760, emptyHeight = 140;

juce::Font mono (float size, bool bold = false)
{
    return juce::Font (juce::FontOptions ("JetBrains Mono", size, bold ? juce::Font::bold : juce::Font::plain)
                           .withFallbacks ({ "Menlo", "Monaco" }));
}
}

PdcSyncEditor::PdcSyncEditor (PdcSyncProcessor& p)
    : AudioProcessorEditor (p), proc (p)
{
    look.setColour (juce::TextButton::buttonColourId, panel);
    look.setColour (juce::TextButton::buttonOnColourId, purple);
    look.setColour (juce::TextButton::textColourOffId, bone);
    look.setColour (juce::TextButton::textColourOnId, black);
    look.setColour (juce::ComboBox::outlineColourId, purple.withAlpha (0.6f));
    look.setColour (juce::Slider::trackColourId, purple);
    look.setColour (juce::Slider::backgroundColourId, panel.brighter (0.15f));
    look.setColour (juce::Slider::thumbColourId, lime);
    look.setColour (juce::Slider::textBoxTextColourId, lime);
    look.setColour (juce::Slider::textBoxBackgroundColourId, black);
    look.setColour (juce::Slider::textBoxOutlineColourId, purple.withAlpha (0.6f));
    look.setColour (juce::PopupMenu::backgroundColourId, panel);
    look.setColour (juce::PopupMenu::textColourId, bone);
    look.setColour (juce::PopupMenu::highlightedBackgroundColourId, purple);
    look.setColour (juce::PopupMenu::headerTextColourId, lime);
    look.setDefaultSansSerifTypefaceName ("Menlo");
    setLookAndFeel (&look);

    pluginButton.onClick = [this] { showPluginMenu(); };
    slotButton.onClick = [this] { showSlotMenu(); };
    pluginButton.setTooltip ("Pick the plugin PDC Sync hosts");
    slotButton.setTooltip ("16 parameters Live can automate, forwarded to the hosted plugin");
    addAndMakeVisible (pluginButton);
    addAndMakeVisible (slotButton);

    offsetLabel.setText ("OFFSET", juce::dontSendNotification);
    offsetLabel.setFont (mono (12.0f, true));
    offsetLabel.setColour (juce::Label::textColourId, dim);
    addAndMakeVisible (offsetLabel);

    offsetSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    offsetSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 170, 22);
    offsetAttachment = std::make_unique<juce::SliderParameterAttachment> (proc.offsetParameter(), offsetSlider);
    offsetSlider.setSkewFactorFromMidPoint (2400.0);    // the useful range (lookahead devices) gets most of the travel
    offsetSlider.setTooltip ("How far back the hosted plugin's song position is moved. "
                             "Set it to the latency of the devices before PDC Sync. Type a value, or e.g. \"5 ms\".");
    addAndMakeVisible (offsetSlider);

    proc.onInnerAboutToChange = [this] { dropInner(); };
    proc.onInnerChanged = [this] { attachInner(); };
    proc.onSlotsChanged = [this] { refreshLabels(); };

    setResizable (false, false);
    attachInner();
    startTimerHz (15);
}

PdcSyncEditor::~PdcSyncEditor()
{
    proc.onInnerAboutToChange = nullptr;
    proc.onInnerChanged = nullptr;
    proc.onSlotsChanged = nullptr;
    dropInner();
    setLookAndFeel (nullptr);
}

// -- the hosted plugin's editor -----------------------------------------------------------------------------
void PdcSyncEditor::attachInner()
{
    dropInner();
    if (auto* inner = proc.getInner())
    {
        juce::AudioProcessorEditor* ed = inner->hasEditor() ? inner->createEditorAndMakeActive() : nullptr;
        if (ed == nullptr)
            ed = new juce::GenericAudioProcessorEditor (*inner);
        innerEditor.reset (ed);
        addAndMakeVisible (*innerEditor);
        innerEditor->addComponentListener (this);
    }
    refreshLabels();
    fitToInner();
}

void PdcSyncEditor::dropInner()
{
    if (innerEditor != nullptr)
    {
        innerEditor->removeComponentListener (this);
        removeChildComponent (innerEditor.get());
        innerEditor.reset();
    }
}

void PdcSyncEditor::fitToInner()
{
    const int w = innerEditor != nullptr ? juce::jmax (minWidth, innerEditor->getWidth()) : minWidth;
    const int h = headerHeight + (innerEditor != nullptr ? juce::jmax (1, innerEditor->getHeight()) : emptyHeight);
    if (w != getWidth() || h != getHeight())
        setSize (w, h);
    else
        resized();
}

void PdcSyncEditor::componentMovedOrResized (juce::Component& c, bool, bool wasResized)
{
    if (wasResized && &c == innerEditor.get())
        fitToInner();
}

// -- menus --------------------------------------------------------------------------------------------------
void PdcSyncEditor::showPluginMenu()
{
    choices = findInstalledEffects (proc.formats());

    juce::PopupMenu vst3, au, menu;
    for (size_t i = 0; i < choices.size(); ++i)
    {
        const auto& c = choices[i];
        auto& target = c.format == "VST3" ? vst3 : au;
        target.addItem ((int) i + 1, c.maker.isNotEmpty() ? c.name + "  (" + c.maker + ")" : c.name);
    }
    menu.addSectionHeader ("Host a plugin");
    menu.addSubMenu ("VST3", vst3);
    menu.addSubMenu ("Audio Unit", au);
    menu.addSeparator();
    menu.addItem (-1, "Unload", proc.getInner() != nullptr);

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (pluginButton).withParentComponent (this),
                        [safe = juce::Component::SafePointer<PdcSyncEditor> (this)] (int result)
    {
        if (safe == nullptr || result == 0)
            return;
        auto& self = *safe;
        if (result == -1)
        {
            self.proc.unloadPlugin();
            self.error.clear();
            return;
        }
        const auto c = self.choices[(size_t) result - 1];
        self.pluginButton.setButtonText ("Loading " + c.name + "...");
        self.error = self.proc.loadPlugin (c.format, c.fileOrIdentifier);
        if (safe != nullptr)
            safe->refreshLabels();
    });
}

void PdcSyncEditor::showSlotMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader ("Automatable slots (Live sees these)");
    for (int s = 0; s < PdcSyncProcessor::numSlots; ++s)
        menu.addItem (100 + s, proc.getParameters()[1 + s]->getName (64), false);
    menu.addSeparator();
    menu.addItem (1, "Learn: touch controls in the plugin to fill slots 1-16", proc.getInner() != nullptr, proc.isLearning());
    menu.addItem (2, "Map the plugin's first 16 parameters", proc.getInner() != nullptr);
    menu.addItem (3, "Clear all slots");

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (slotButton).withParentComponent (this),
                        [safe = juce::Component::SafePointer<PdcSyncEditor> (this)] (int result)
    {
        if (safe == nullptr)
            return;
        auto& p = safe->proc;
        if (result == 1)       p.setLearning (! p.isLearning());
        else if (result == 2)  { p.setLearning (false); p.fillSlotsInOrder(); }
        else if (result == 3)  { p.setLearning (false); p.clearSlots(); }
        safe->refreshLabels();
    });
}

// -- drawing ------------------------------------------------------------------------------------------------
void PdcSyncEditor::refreshLabels()
{
    if (auto* inner = proc.getInner())
        pluginButton.setButtonText (inner->getName() + "  v");
    else
        pluginButton.setButtonText ("Load plugin...  v");

    int mapped = 0;
    for (int s = 0; s < PdcSyncProcessor::numSlots; ++s)
        mapped += proc.slotTarget (s) >= 0 ? 1 : 0;
    slotButton.setButtonText ((proc.isLearning() ? "LEARNING " : "SLOTS ") + juce::String (mapped) + "/16");
    slotButton.setColour (juce::TextButton::textColourOffId, proc.isLearning() ? lime : bone);
    repaint();
}

void PdcSyncEditor::timerCallback()
{
    const auto r = proc.getReadout();
    juce::String s;
    if (! r.hasPosition)
        s = "no position from the host";
    else
        s = "host beat " + juce::String (r.hostPpq, 3) + "  >  plugin sees " + juce::String (r.innerPpq, 3)
            + (r.playing ? "" : "  (stopped)");
    if (auto* inner = proc.getInner())
        s << "   |   plugin latency " << inner->getLatencySamples() << " smp";
    if (s != status)
    {
        status = s;
        repaint (0, 0, getWidth(), headerHeight);
    }
}

void PdcSyncEditor::paint (juce::Graphics& g)
{
    g.fillAll (black);
    g.setColour (panel);
    g.fillRect (0, 0, getWidth(), headerHeight);
    g.setColour (purple);
    g.fillRect (0, headerHeight - 2, getWidth(), 2);

    g.setColour (bone);
    g.setFont (mono (17.0f, true));
    g.drawText ("PDC SYNC", 12, 8, 110, 28, juce::Justification::centredLeft);

    auto line = juce::Rectangle<int> (12, 42, getWidth() - 24, 18);
    const auto missing = proc.getMissingPluginMessage();
    g.setFont (mono (11.5f));
    if (error.isNotEmpty() || missing.isNotEmpty())
    {
        g.setColour (red);
        g.drawText (error.isNotEmpty() ? error : missing, line, juce::Justification::centredLeft, true);
    }
    else
    {
        g.setColour (dim);
        g.drawText (status, line, juce::Justification::centredLeft, true);
    }

    if (innerEditor == nullptr)
    {
        g.setColour (dim);
        g.setFont (mono (13.0f));
        g.drawText ("Load a plugin. Its song position is moved back by Offset samples.",
                    getLocalBounds().withTrimmedTop (headerHeight), juce::Justification::centred);
    }
}

void PdcSyncEditor::resized()
{
    auto row = juce::Rectangle<int> (0, 8, getWidth(), 28).reduced (12, 0);
    row.removeFromLeft (110);
    pluginButton.setBounds (row.removeFromLeft (220));
    row.removeFromLeft (12);
    slotButton.setBounds (row.removeFromRight (130));
    row.removeFromRight (12);
    offsetLabel.setBounds (row.removeFromLeft (62));
    offsetSlider.setBounds (row);

    if (innerEditor != nullptr)
        innerEditor->setTopLeftPosition (0, headerHeight);
}
}
