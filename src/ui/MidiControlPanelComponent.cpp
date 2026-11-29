#include "ui/MidiControlPanelComponent.h"

#include <cstdio>

#include "ui/BroadcastLookAndFeel.h"

namespace daw::ui {

namespace {

juce::String kindLabel(daw::midi::MidiMessageKind k) {
    switch (k) {
        case daw::midi::MidiMessageKind::ControlChange7Bit:  return "CC 7-bit";
        case daw::midi::MidiMessageKind::ControlChange14Bit: return "CC 14-bit";
        case daw::midi::MidiMessageKind::PitchBend14Bit:     return "PitchBend 14b";
        case daw::midi::MidiMessageKind::NoteToggle:         return "Note Toggle";
        case daw::midi::MidiMessageKind::NoteMomentary:      return "Note Moment";
        case daw::midi::MidiMessageKind::RelativeTwosComp:   return "Rel Encoder";
    }
    return "CC";
}

}  // namespace

class MidiControlPanelComponent::MappingsTableModel final : public juce::TableListBoxModel {
public:
    explicit MappingsTableModel(const std::vector<daw::midi::MidiMappingEntry>& rows) : rows_(rows) {}
    int getNumRows() override { return static_cast<int>(rows_.size()); }

    void paintRowBackground(juce::Graphics& g, int row, int /*w*/, int /*h*/, bool sel) override {
        g.fillAll(sel ? BroadcastPalette::cyan.withAlpha(0.24f)
                      : ((row % 2 == 0) ? BroadcastPalette::panelBg : BroadcastPalette::stripBg));
    }

    void paintCell(juce::Graphics& g, int row, int col, int w, int h, bool /*sel*/) override {
        if (row < 0 || row >= static_cast<int>(rows_.size())) return;
        const auto& m = rows_[static_cast<size_t>(row)];
        juce::String txt;
        switch (col) {
            case 1: txt = m.midiChannel == 0 ? "Omni" : ("Ch " + juce::String(m.midiChannel)); break;
            case 2: txt = kindLabel(m.kind); break;
            case 3: txt = m.kind == daw::midi::MidiMessageKind::PitchBend14Bit
                              ? "PB"
                              : juce::String(m.controllerOrNote); break;
            case 4: txt = juce::String(m.displayName); break;
            case 5: txt = m.feedbackEnabled ? "Bi-Dir" : "RX Only"; break;
            default: break;
        }
        g.setColour(col == 4 ? BroadcastPalette::cyan : BroadcastPalette::textPrimary);
        g.setFont(juce::Font(juce::FontOptions(12.0f, col == 4 ? juce::Font::bold : juce::Font::plain)));
        g.drawText(txt, 6, 0, w - 10, h, juce::Justification::centredLeft, true);
    }

private:
    const std::vector<daw::midi::MidiMappingEntry>& rows_;
};

class MidiControlPanelComponent::ActivityTableModel final : public juce::TableListBoxModel {
public:
    explicit ActivityTableModel(const std::vector<daw::midi::MidiActivityLogEntry>& rows) : rows_(rows) {}
    int getNumRows() override { return static_cast<int>(rows_.size()); }

    void paintRowBackground(juce::Graphics& g, int row, int /*w*/, int /*h*/, bool /*sel*/) override {
        g.fillAll((row % 2 == 0) ? BroadcastPalette::panelBg : BroadcastPalette::stripBg);
    }

    void paintCell(juce::Graphics& g, int row, int col, int w, int h, bool /*sel*/) override {
        if (row < 0 || row >= static_cast<int>(rows_.size())) return;
        const auto& e = rows_[static_cast<size_t>(row)];
        juce::String txt;
        if (col == 1) txt = e.outgoing ? "OUT" : "IN";
        else if (col == 2) txt = juce::String(e.portName);
        else if (col == 3) txt = juce::String(e.summary);

        juce::Colour c = BroadcastPalette::textPrimary;
        if (col == 1) c = e.outgoing ? BroadcastPalette::amber : BroadcastPalette::green;
        else if (e.origin == daw::midi::MidiSourceOrigin::CrossLinkIp) c = BroadcastPalette::cyan;

        g.setColour(c);
        g.setFont(juce::Font(juce::FontOptions(11.5f)));
        g.drawText(txt, 6, 0, w - 10, h, juce::Justification::centredLeft, true);
    }

private:
    const std::vector<daw::midi::MidiActivityLogEntry>& rows_;
};

MidiControlPanelComponent::MidiControlPanelComponent(daw::audio::AudioEngine& engine) : engine_(engine) {
    devCardTitle_.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
    devCardTitle_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
    addAndMakeVisible(devCardTitle_);

    addAndMakeVisible(hwInLabel_);
    addAndMakeVisible(hwInBox_);
    toggleInBtn_.onClick = [this]() {
        const int idx = hwInBox_.getSelectedId() - 1;
        if (idx >= 0 && idx < static_cast<int>(inDevices_.size())) {
            const auto& d = inDevices_[static_cast<size_t>(idx)];
            engine_.midi().setInputDeviceEnabled(d.identifier, !d.enabled);
            refreshDevicesAndMappings();
        }
    };
    addAndMakeVisible(toggleInBtn_);

    addAndMakeVisible(hwOutLabel_);
    addAndMakeVisible(hwOutBox_);
    toggleOutBtn_.onClick = [this]() {
        const int idx = hwOutBox_.getSelectedId() - 1;
        if (idx >= 0 && idx < static_cast<int>(outDevices_.size())) {
            const auto& d = outDevices_[static_cast<size_t>(idx)];
            engine_.midi().setOutputDeviceEnabled(d.identifier, !d.enabled);
            refreshDevicesAndMappings();
        }
    };
    addAndMakeVisible(toggleOutBtn_);

    refreshDevBtn_.onClick = [this]() { refreshDevicesAndMappings(); };
    addAndMakeVisible(refreshDevBtn_);

    virtualStatusLabel_.setFont(juce::Font(juce::FontOptions(11.5f)));
    virtualStatusLabel_.setColour(juce::Label::textColourId, BroadcastPalette::green);
    addAndMakeVisible(virtualStatusLabel_);

    clBridgeToggle_.setToggleState(engine_.midi().isCrossLinkMidiBridgeEnabled(), juce::dontSendNotification);
    clBridgeToggle_.onClick = [this]() {
        engine_.midi().setCrossLinkMidiBridgeEnabled(clBridgeToggle_.getToggleState());
    };
    addAndMakeVisible(clBridgeToggle_);

    clForwardToggle_.setToggleState(engine_.midi().isForwardLocalMidiToCrossLink(), juce::dontSendNotification);
    clForwardToggle_.onClick = [this]() {
        engine_.midi().setForwardLocalMidiToCrossLink(clForwardToggle_.getToggleState());
    };
    addAndMakeVisible(clForwardToggle_);

    clMidiOnlyToggle_.setToggleState(engine_.crossLink().isMidiOnlyMode(), juce::dontSendNotification);
    clMidiOnlyToggle_.onClick = [this]() {
        engine_.crossLink().setMidiOnlyMode(clMidiOnlyToggle_.getToggleState());
    };
    addAndMakeVisible(clMidiOnlyToggle_);

    addAndMakeVisible(protoLabel_);
    protoBox_.addItem("Custom MIDI Learn Only", 1);
    protoBox_.addItem("Mackie Control Universal (MCU)", 2);
    protoBox_.addItem("HUI Control Surface", 3);
    protoBox_.setSelectedId(static_cast<int>(engine_.midi().protocol()) + 1, juce::dontSendNotification);
    protoBox_.onChange = [this]() {
        engine_.midi().setProtocol(
            static_cast<daw::midi::ControlSurfaceProtocol>(std::max(0, protoBox_.getSelectedId() - 1)));
    };
    addAndMakeVisible(protoBox_);

    bankLeftBtn_.onClick = [this]() { engine_.midi().setBankOffset(engine_.midi().bankOffset() - 8); };
    bankRightBtn_.onClick = [this]() { engine_.midi().setBankOffset(engine_.midi().bankOffset() + 8); };
    addAndMakeVisible(bankLeftBtn_);
    addAndMakeVisible(bankRightBtn_);

    bankLabel_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    bankLabel_.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(bankLabel_);

    feedbackToggle_.setToggleState(engine_.midi().isFeedbackEnabled(), juce::dontSendNotification);
    feedbackToggle_.onClick = [this]() {
        engine_.midi().setFeedbackEnabled(feedbackToggle_.getToggleState());
    };
    addAndMakeVisible(feedbackToggle_);

    clockTelemetryLabel_.setFont(juce::Font(juce::FontOptions(11.5f)));
    clockTelemetryLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
    addAndMakeVisible(clockTelemetryLabel_);

    // ---- Right Card: Universal MIDI Learn ----
    learnCardTitle_.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
    learnCardTitle_.setColour(juce::Label::textColourId, BroadcastPalette::amber);
    addAndMakeVisible(learnCardTitle_);

    addAndMakeVisible(targetTypeLabel_);
    targetTypeBox_.addItem("Input Fader", static_cast<int>(daw::midi::MidiTargetType::InputFader) + 1);
    targetTypeBox_.addItem("Input Trim", static_cast<int>(daw::midi::MidiTargetType::InputTrim) + 1);
    targetTypeBox_.addItem("Input Pan", static_cast<int>(daw::midi::MidiTargetType::InputPan) + 1);
    targetTypeBox_.addItem("Input Mute", static_cast<int>(daw::midi::MidiTargetType::InputMute) + 1);
    targetTypeBox_.addItem("Input Solo (PFL/AFL)", static_cast<int>(daw::midi::MidiTargetType::InputSolo) + 1);
    targetTypeBox_.addItem("Input Rec Arm", static_cast<int>(daw::midi::MidiTargetType::InputRecArm) + 1);
    targetTypeBox_.addItem("Input HPF", static_cast<int>(daw::midi::MidiTargetType::InputHpf) + 1);
    targetTypeBox_.addItem("Subgroup Fader", static_cast<int>(daw::midi::MidiTargetType::SubgroupFader) + 1);
    targetTypeBox_.addItem("Aux Fader", static_cast<int>(daw::midi::MidiTargetType::AuxFader) + 1);
    targetTypeBox_.addItem("Master PGM Fader", static_cast<int>(daw::midi::MidiTargetType::MasterFader) + 1);
    targetTypeBox_.addItem("Master PGM Mute", static_cast<int>(daw::midi::MidiTargetType::MasterMute) + 1);
    targetTypeBox_.addItem("Master PGM Dim", static_cast<int>(daw::midi::MidiTargetType::MasterDim) + 1);
    targetTypeBox_.addItem("Monitor / Cue Level", static_cast<int>(daw::midi::MidiTargetType::MonitorLevel) + 1);
    targetTypeBox_.addItem("Monitor / Cue Mute", static_cast<int>(daw::midi::MidiTargetType::MonitorMute) + 1);
    targetTypeBox_.addItem("Transport: Record Toggle", static_cast<int>(daw::midi::MidiTargetType::TransportRecordToggle) + 1);
    targetTypeBox_.addItem("Transport: Drop Marker", static_cast<int>(daw::midi::MidiTargetType::TransportDropMarker) + 1);
    targetTypeBox_.addItem("Transport: VS Play/Pause", static_cast<int>(daw::midi::MidiTargetType::TransportVsPlayToggle) + 1);
    targetTypeBox_.addItem("Broadcast: Clear All Solos", static_cast<int>(daw::midi::MidiTargetType::ClearAllSolos) + 1);
    targetTypeBox_.setSelectedId(1, juce::dontSendNotification);
    addAndMakeVisible(targetTypeBox_);

    addAndMakeVisible(targetChLabel_);
    for (int i = 0; i < 16; ++i) {
        targetChBox_.addItem("Ch " + juce::String(i + 1) + " (" + engine_.mixer().inputName(i) + ")", i + 1);
    }
    targetChBox_.setSelectedId(1, juce::dontSendNotification);
    addAndMakeVisible(targetChBox_);

    learnBtn_.onClick = [this]() {
        if (engine_.midi().isMidiLearning()) {
            engine_.midi().cancelMidiLearn();
        } else {
            engine_.midi().armMidiLearn(buildSelectedLearnTarget());
            wasLearning_ = true;
        }
    };
    addAndMakeVisible(learnBtn_);

    learnStatusLabel_.setFont(juce::Font(juce::FontOptions(12.0f)));
    learnStatusLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
    addAndMakeVisible(learnStatusLabel_);

    saveMapBtn_.onClick = [this]() { saveMappingsAsync(); };
    loadMapBtn_.onClick = [this]() { loadMappingsAsync(); };
    deleteMapBtn_.onClick = [this]() {
        const int row = mapTable_.getSelectedRow();
        if (row >= 0) {
            engine_.midi().removeMapping(static_cast<size_t>(row));
            refreshDevicesAndMappings();
        }
    };
    clearMapBtn_.onClick = [this]() {
        engine_.midi().clearMappings();
        refreshDevicesAndMappings();
    };
    addAndMakeVisible(saveMapBtn_);
    addAndMakeVisible(loadMapBtn_);
    addAndMakeVisible(deleteMapBtn_);
    addAndMakeVisible(clearMapBtn_);

    // ---- Tables ----
    mapTableHeader_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    mapTableHeader_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
    addAndMakeVisible(mapTableHeader_);

    mapModel_ = std::make_unique<MappingsTableModel>(cachedMappings_);
    mapTable_.setModel(mapModel_.get());
    mapTable_.setColour(juce::ListBox::backgroundColourId, BroadcastPalette::bgDark);
    mapTable_.setColour(juce::ListBox::outlineColourId, BroadcastPalette::border);
    mapTable_.setOutlineThickness(1);
    mapTable_.getHeader().addColumn("MIDI Ch", 1, 70);
    mapTable_.getHeader().addColumn("Message", 2, 110);
    mapTable_.getHeader().addColumn("CC / Note", 3, 80);
    mapTable_.getHeader().addColumn("Mapped Target", 4, 230);
    mapTable_.getHeader().addColumn("Feedback", 5, 85);
    addAndMakeVisible(mapTable_);

    logTableHeader_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    logTableHeader_.setColour(juce::Label::textColourId, BroadcastPalette::green);
    addAndMakeVisible(logTableHeader_);

    logModel_ = std::make_unique<ActivityTableModel>(cachedLogs_);
    logTable_.setModel(logModel_.get());
    logTable_.setColour(juce::ListBox::backgroundColourId, BroadcastPalette::bgDark);
    logTable_.setColour(juce::ListBox::outlineColourId, BroadcastPalette::border);
    logTable_.setOutlineThickness(1);
    logTable_.getHeader().addColumn("Dir", 1, 44);
    logTable_.getHeader().addColumn("Source / Port", 2, 145);
    logTable_.getHeader().addColumn("Event", 3, 210);
    addAndMakeVisible(logTable_);

    refreshDevicesAndMappings();
    startTimerHz(12);
}

MidiControlPanelComponent::~MidiControlPanelComponent() {
    stopTimer();
    mapTable_.setModel(nullptr);
    logTable_.setModel(nullptr);
}

daw::midi::MidiTarget MidiControlPanelComponent::buildSelectedLearnTarget() const {
    daw::midi::MidiTarget t{};
    t.type = static_cast<daw::midi::MidiTargetType>(std::max(0, targetTypeBox_.getSelectedId() - 1));
    t.channelIndex = std::max(0, targetChBox_.getSelectedId() - 1);
    return t;
}

void MidiControlPanelComponent::refreshDevicesAndMappings() {
    inDevices_ = engine_.midi().availableInputDevices();
    outDevices_ = engine_.midi().availableOutputDevices();

    hwInBox_.clear(juce::dontSendNotification);
    if (inDevices_.empty()) {
        hwInBox_.addItem("(No hardware MIDI inputs detected)", 1);
    } else {
        int id = 1;
        for (const auto& d : inDevices_) {
            hwInBox_.addItem(juce::String(d.name) + (d.enabled ? "  [ON]" : ""), id++);
        }
    }
    hwInBox_.setSelectedId(1, juce::dontSendNotification);

    hwOutBox_.clear(juce::dontSendNotification);
    if (outDevices_.empty()) {
        hwOutBox_.addItem("(No hardware MIDI outputs detected)", 1);
    } else {
        int id = 1;
        for (const auto& d : outDevices_) {
            hwOutBox_.addItem(juce::String(d.name) + (d.enabled ? "  [ON]" : ""), id++);
        }
    }
    hwOutBox_.setSelectedId(1, juce::dontSendNotification);

    virtualStatusLabel_.setText(
        "Virtual CoreMIDI: " +
            juce::String(engine_.midi().isVirtualInputActive() ? "BroadcastDAW Virtual In [ACTIVE]" : "In [OFF]") +
            "  |  " +
            juce::String(engine_.midi().isVirtualOutputActive() ? "BroadcastDAW Virtual Out [ACTIVE]" : "Out [OFF]"),
        juce::dontSendNotification);

    const int prevChSel = std::max(1, targetChBox_.getSelectedId());
    targetChBox_.clear(juce::dontSendNotification);
    const int activeCh = engine_.mixer().activeInputCount();
    for (int i = 0; i < activeCh; ++i) {
        targetChBox_.addItem("Ch " + juce::String(i + 1) + " (" + juce::String(engine_.mixer().inputName(i)) + ")", i + 1);
    }
    targetChBox_.setSelectedId(std::min(prevChSel, activeCh), juce::dontSendNotification);

    cachedMappings_ = engine_.midi().mappings();
    mapTable_.updateContent();
    mapTable_.repaint();
}

void MidiControlPanelComponent::saveMappingsAsync() {
    activeChooser_ = std::make_unique<juce::FileChooser>(
        "Save BroadcastDAW MIDI Mapping Profile",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("broadcast_midi_map.json"),
        "*.json");
    juce::Component::SafePointer<MidiControlPanelComponent> safe(this);
    activeChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                                [safe](const juce::FileChooser& fc) {
                                    if (!safe) return;
                                    const auto f = fc.getResult();
                                    if (f == juce::File()) return;
                                    const bool ok = safe->engine_.midi().saveMappingsToFile(f.getFullPathName().toStdString());
                                    safe->learnStatusLabel_.setText(ok ? "Saved MIDI map: " + f.getFileName()
                                                                       : "Failed to save MIDI map.",
                                                                    juce::dontSendNotification);
                                });
}

void MidiControlPanelComponent::loadMappingsAsync() {
    activeChooser_ = std::make_unique<juce::FileChooser>(
        "Load BroadcastDAW MIDI Mapping Profile",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.json");
    juce::Component::SafePointer<MidiControlPanelComponent> safe(this);
    activeChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                [safe](const juce::FileChooser& fc) {
                                    if (!safe) return;
                                    const auto f = fc.getResult();
                                    if (!f.existsAsFile()) return;
                                    const bool ok = safe->engine_.midi().loadMappingsFromFile(f.getFullPathName().toStdString());
                                    safe->refreshDevicesAndMappings();
                                    safe->learnStatusLabel_.setText(ok ? "Loaded MIDI map: " + f.getFileName()
                                                                       : "Invalid MIDI map JSON.",
                                                                    juce::dontSendNotification);
                                });
}

void MidiControlPanelComponent::timerCallback() {
    if (!isShowing()) return;

    const bool learning = engine_.midi().isMidiLearning();
    learnBtn_.setButtonText(learning ? "WAITING FOR MIDI... (CANCEL)" : "ARM MIDI LEARN");
    learnBtn_.setColour(juce::TextButton::buttonColourId,
                        learning ? BroadcastPalette::amber : BroadcastPalette::cyan);
    learnBtn_.setColour(juce::TextButton::textColourOffId, BroadcastPalette::bgDark);

    if (learning) {
        learnStatusLabel_.setText("Move any knob, fader, or button (Hardware, Virtual, or CrossLink MIDI)...",
                                  juce::dontSendNotification);
        learnStatusLabel_.setColour(juce::Label::textColourId, BroadcastPalette::amber);
    } else if (wasLearning_) {
        wasLearning_ = false;
        refreshDevicesAndMappings();
        learnStatusLabel_.setText("MIDI mapping captured!", juce::dontSendNotification);
        learnStatusLabel_.setColour(juce::Label::textColourId, BroadcastPalette::green);
    }

    const int bank = engine_.midi().bankOffset();
    bankLabel_.setText("Bank: Ch " + juce::String(bank + 1) + "-" + juce::String(bank + 8),
                       juce::dontSendNotification);

    const auto cl = engine_.crossLink().stats();
    const double bpm = engine_.midi().detectedClockBpm();
    char tbuf[220];
    std::snprintf(tbuf, sizeof(tbuf),
                  "MIDI Clock: %s  |  Total RX/TX: %llu/%llu  |  CrossLink MIDI2 RX/TX: %llu/%llu  |  Dejitter: %.1f ms  |  Active Notes: %u",
                  engine_.midi().isMidiClockActive() ? (std::to_string(static_cast<int>(bpm + 0.5)) + " BPM").c_str()
                                                     : "Idle",
                  static_cast<unsigned long long>(engine_.midi().totalRxEvents()),
                  static_cast<unsigned long long>(engine_.midi().totalTxEvents()),
                  static_cast<unsigned long long>(cl.midiRxEvents),
                  static_cast<unsigned long long>(cl.midiTxEvents),
                  cl.midiDejitter.playout_delay_ms,
                  cl.activeMidiNotes);
    clockTelemetryLabel_.setText(tbuf, juce::dontSendNotification);

    cachedLogs_ = engine_.midi().recentActivity();
    logTable_.updateContent();
    logTable_.repaint();
}

void MidiControlPanelComponent::paint(juce::Graphics& g) {
    g.fillAll(BroadcastPalette::bgDark);
    auto area = getLocalBounds().reduced(10);
    auto topRow = area.removeFromTop(230);
    auto leftCard = topRow.removeFromLeft(topRow.getWidth() * 58 / 100 - 5).toFloat();
    topRow.removeFromLeft(10);
    auto rightCard = topRow.toFloat();

    g.setColour(BroadcastPalette::panelBg);
    g.fillRoundedRectangle(leftCard, 6.0f);
    g.fillRoundedRectangle(rightCard, 6.0f);
    g.setColour(BroadcastPalette::border);
    g.drawRoundedRectangle(leftCard, 6.0f, 1.0f);
    g.drawRoundedRectangle(rightCard, 6.0f, 1.0f);
}

void MidiControlPanelComponent::resized() {
    auto area = getLocalBounds().reduced(10);
    auto topRow = area.removeFromTop(230);
    auto left = topRow.removeFromLeft(topRow.getWidth() * 58 / 100 - 5).reduced(12, 10);
    topRow.removeFromLeft(10);
    auto right = topRow.reduced(12, 10);

    // Left Card
    devCardTitle_.setBounds(left.removeFromTop(20));
    left.removeFromTop(6);

    auto r1 = left.removeFromTop(24);
    hwInLabel_.setBounds(r1.removeFromLeft(118));
    refreshDevBtn_.setBounds(r1.removeFromRight(96));
    r1.removeFromRight(6);
    toggleInBtn_.setBounds(r1.removeFromRight(76));
    r1.removeFromRight(6);
    hwInBox_.setBounds(r1);

    left.removeFromTop(6);
    auto r2 = left.removeFromTop(24);
    hwOutLabel_.setBounds(r2.removeFromLeft(118));
    r2.removeFromRight(102);
    toggleOutBtn_.setBounds(r2.removeFromRight(76));
    r2.removeFromRight(6);
    hwOutBox_.setBounds(r2);

    left.removeFromTop(6);
    virtualStatusLabel_.setBounds(left.removeFromTop(18));

    left.removeFromTop(4);
    auto r3 = left.removeFromTop(24);
    clBridgeToggle_.setBounds(r3.removeFromLeft(235));
    clForwardToggle_.setBounds(r3.removeFromLeft(235));
    clMidiOnlyToggle_.setBounds(r3);

    left.removeFromTop(6);
    auto r4 = left.removeFromTop(24);
    protoLabel_.setBounds(r4.removeFromLeft(112));
    protoBox_.setBounds(r4.removeFromLeft(220));
    r4.removeFromLeft(10);
    bankLeftBtn_.setBounds(r4.removeFromLeft(78));
    r4.removeFromLeft(4);
    bankLabel_.setBounds(r4.removeFromLeft(105));
    r4.removeFromLeft(4);
    bankRightBtn_.setBounds(r4.removeFromLeft(78));

    left.removeFromTop(6);
    feedbackToggle_.setBounds(left.removeFromTop(22));
    left.removeFromTop(4);
    clockTelemetryLabel_.setBounds(left.removeFromTop(20));

    // Right Card
    learnCardTitle_.setBounds(right.removeFromTop(20));
    right.removeFromTop(8);
    auto lr1 = right.removeFromTop(26);
    targetTypeLabel_.setBounds(lr1.removeFromLeft(95));
    targetTypeBox_.setBounds(lr1);

    right.removeFromTop(8);
    auto lr2 = right.removeFromTop(26);
    targetChLabel_.setBounds(lr2.removeFromLeft(95));
    targetChBox_.setBounds(lr2);

    right.removeFromTop(10);
    learnBtn_.setBounds(right.removeFromTop(30));
    right.removeFromTop(6);
    learnStatusLabel_.setBounds(right.removeFromTop(22));

    right.removeFromTop(12);
    auto lr3 = right.removeFromTop(26);
    const int bw = (lr3.getWidth() - 18) / 4;
    saveMapBtn_.setBounds(lr3.removeFromLeft(bw));
    lr3.removeFromLeft(6);
    loadMapBtn_.setBounds(lr3.removeFromLeft(bw));
    lr3.removeFromLeft(6);
    deleteMapBtn_.setBounds(lr3.removeFromLeft(bw));
    lr3.removeFromLeft(6);
    clearMapBtn_.setBounds(lr3);

    // Bottom Split
    area.removeFromTop(10);
    auto logCol = area.removeFromRight(430);
    auto mapCol = area.withTrimmedRight(10);

    mapTableHeader_.setBounds(mapCol.removeFromTop(22));
    mapTable_.setBounds(mapCol);

    logTableHeader_.setBounds(logCol.removeFromTop(22));
    logTable_.setBounds(logCol);
}

}  // namespace daw::ui
