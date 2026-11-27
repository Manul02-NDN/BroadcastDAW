#include "ui/IoPatchbayComponent.h"

#include "ui/BroadcastLookAndFeel.h"

namespace daw::ui {

namespace {

void populateBusCombo(juce::ComboBox& box) {
    box.clear(juce::dontSendNotification);
    box.addItem("Off", 1);  // id = enum + 1
    box.addItem("Master PGM", static_cast<int>(daw::audio::OutputBusSource::MasterPgm) + 1);
    box.addItem("Monitor / Cue", static_cast<int>(daw::audio::OutputBusSource::MonitorCue) + 1);
    box.addItem("Subgroup 1", static_cast<int>(daw::audio::OutputBusSource::Subgroup1) + 1);
    box.addItem("Subgroup 2", static_cast<int>(daw::audio::OutputBusSource::Subgroup2) + 1);
    box.addItem("Subgroup 3", static_cast<int>(daw::audio::OutputBusSource::Subgroup3) + 1);
    box.addItem("Subgroup 4", static_cast<int>(daw::audio::OutputBusSource::Subgroup4) + 1);
    box.addItem("Aux 1", static_cast<int>(daw::audio::OutputBusSource::Aux1) + 1);
    box.addItem("Aux 2", static_cast<int>(daw::audio::OutputBusSource::Aux2) + 1);
    box.addItem("Aux 3", static_cast<int>(daw::audio::OutputBusSource::Aux3) + 1);
    box.addItem("Aux 4", static_cast<int>(daw::audio::OutputBusSource::Aux4) + 1);
    box.addItem("Mix-Minus 1 (N-1)", static_cast<int>(daw::audio::OutputBusSource::MixMinus1) + 1);
    box.addItem("Mix-Minus 2 (N-1)", static_cast<int>(daw::audio::OutputBusSource::MixMinus2) + 1);
    for (int i = 0; i < daw::audio::kDefaultMixerInputs; ++i) {
        box.addItem("Direct Ch " + juce::String(i + 1),
                    static_cast<int>(daw::audio::makeDirectInputSource(i)) + 1);
    }
}

}  // namespace

// ============================================================================
// InputPatchRow
// ============================================================================
class IoPatchbayComponent::InputPatchRow final : public juce::Component {
public:
    InputPatchRow(daw::audio::AudioEngine& engine, int mixerCh)
        : engine_(engine), mixerCh_(mixerCh) {
        chLabel_.setText("Ch " + juce::String(mixerCh_ + 1) + " (" + engine_.mixer().inputName(mixerCh_) + ")",
                         juce::dontSendNotification);
        chLabel_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
        addAndMakeVisible(chLabel_);

        srcTypeBox_.addItem("Off", 1);
        srcTypeBox_.addItem("Hardware In", 2);
        srcTypeBox_.addItem("CrossLink RX", 3);
        srcTypeBox_.addItem("Test Tone", 4);
        srcTypeBox_.onChange = [this]() { pushToPatchbay(); };
        addAndMakeVisible(srcTypeBox_);

        stereoToggle_.setButtonText("ST");
        stereoToggle_.onClick = [this]() { pushToPatchbay(); };
        addAndMakeVisible(stereoToggle_);

        for (int i = 0; i < 64; ++i) {
            leftChBox_.addItem(juce::String(i + 1), i + 1);
            rightChBox_.addItem(juce::String(i + 1), i + 1);
        }
        leftChBox_.onChange = [this]() { pushToPatchbay(); };
        rightChBox_.onChange = [this]() { pushToPatchbay(); };
        addAndMakeVisible(leftChBox_);
        addAndMakeVisible(rightChBox_);

        syncFromPatchbay();
    }

    void syncFromPatchbay() {
        const auto p = engine_.patchbay().getMixerInputPatch(mixerCh_);
        srcTypeBox_.setSelectedId(static_cast<int>(p.sourceType) + 1, juce::dontSendNotification);
        stereoToggle_.setToggleState(p.stereo, juce::dontSendNotification);
        leftChBox_.setSelectedId(p.leftChannel + 1, juce::dontSendNotification);
        rightChBox_.setSelectedId((p.rightChannel >= 0 ? p.rightChannel : p.leftChannel + 1) + 1,
                                  juce::dontSendNotification);
        const bool needsCh = (p.sourceType == daw::audio::InputSourceType::Hardware ||
                              p.sourceType == daw::audio::InputSourceType::CrossLinkRx);
        leftChBox_.setEnabled(needsCh);
        stereoToggle_.setEnabled(needsCh);
        rightChBox_.setEnabled(needsCh && p.stereo);
    }

    void resized() override {
        auto r = getLocalBounds().reduced(4, 2);
        chLabel_.setBounds(r.removeFromLeft(124));
        r.removeFromLeft(4);
        srcTypeBox_.setBounds(r.removeFromLeft(116));
        r.removeFromLeft(4);
        stereoToggle_.setBounds(r.removeFromLeft(42));
        r.removeFromLeft(4);
        leftChBox_.setBounds(r.removeFromLeft(56));
        r.removeFromLeft(4);
        rightChBox_.setBounds(r.removeFromLeft(56));
    }

private:
    void pushToPatchbay() {
        daw::audio::InputPatchEntry e{};
        e.sourceType = static_cast<daw::audio::InputSourceType>(std::max(0, srcTypeBox_.getSelectedId() - 1));
        e.stereo = stereoToggle_.getToggleState();
        e.leftChannel = static_cast<int16_t>(std::max(0, leftChBox_.getSelectedId() - 1));
        e.rightChannel = e.stereo ? static_cast<int16_t>(std::max(0, rightChBox_.getSelectedId() - 1)) : -1;
        engine_.patchbay().setMixerInputPatch(mixerCh_, e);
        syncFromPatchbay();
    }

    daw::audio::AudioEngine& engine_;
    int mixerCh_ = 0;

    juce::Label chLabel_;
    juce::ComboBox srcTypeBox_;
    juce::ToggleButton stereoToggle_;
    juce::ComboBox leftChBox_;
    juce::ComboBox rightChBox_;
};

// ============================================================================
// OutputRouteRow (Hardware Out or CrossLink TX)
// ============================================================================
class IoPatchbayComponent::OutputRouteRow final : public juce::Component {
public:
    OutputRouteRow(daw::audio::AudioEngine& engine, bool isCrossLinkTx, int outCh)
        : engine_(engine), isCrossLinkTx_(isCrossLinkTx), outCh_(outCh) {
        enableToggle_.setButtonText(isCrossLinkTx_ ? ("CL TX " + juce::String(outCh_ + 1))
                                                   : ("HW Out " + juce::String(outCh_ + 1)));
        enableToggle_.onClick = [this]() { pushToPatchbay(); };
        addAndMakeVisible(enableToggle_);

        populateBusCombo(busBox_);
        busBox_.onChange = [this]() { pushToPatchbay(); };
        addAndMakeVisible(busBox_);

        legBox_.addItem("L", 1);
        legBox_.addItem("R", 2);
        legBox_.onChange = [this]() { pushToPatchbay(); };
        addAndMakeVisible(legBox_);

        syncFromPatchbay();
    }

    void syncFromPatchbay() {
        const auto r = isCrossLinkTx_ ? engine_.patchbay().getCrossLinkTxRoute(outCh_)
                                      : engine_.patchbay().getHardwareOutputRoute(outCh_);
        const bool portOn = isCrossLinkTx_ ? r.enabled
                                           : (r.enabled && engine_.patchbay().isHardwareOutputEnabled(outCh_));
        enableToggle_.setToggleState(portOn, juce::dontSendNotification);
        busBox_.setSelectedId(static_cast<int>(r.bus) + 1, juce::dontSendNotification);
        legBox_.setSelectedId(r.leg == 0 ? 1 : 2, juce::dontSendNotification);
    }

    void resized() override {
        auto r = getLocalBounds().reduced(4, 2);
        enableToggle_.setBounds(r.removeFromLeft(92));
        r.removeFromLeft(4);
        legBox_.setBounds(r.removeFromRight(48));
        r.removeFromRight(4);
        busBox_.setBounds(r);
    }

private:
    void pushToPatchbay() {
        daw::audio::OutputRouteEntry e{};
        e.enabled = enableToggle_.getToggleState();
        e.bus = static_cast<daw::audio::OutputBusSource>(std::max(0, busBox_.getSelectedId() - 1));
        e.leg = (legBox_.getSelectedId() == 2) ? 1 : 0;
        if (isCrossLinkTx_) {
            engine_.patchbay().setCrossLinkTxRoute(outCh_, e);
        } else {
            engine_.patchbay().setHardwareOutputEnabled(outCh_, e.enabled);
            engine_.patchbay().setHardwareOutputRoute(outCh_, e);
        }
    }

    daw::audio::AudioEngine& engine_;
    bool isCrossLinkTx_ = false;
    int outCh_ = 0;

    juce::ToggleButton enableToggle_;
    juce::ComboBox busBox_;
    juce::ComboBox legBox_;
};

// ============================================================================
// IoPatchbayComponent
// ============================================================================
IoPatchbayComponent::IoPatchbayComponent(daw::audio::AudioEngine& engine) : engine_(engine) {
    aoipOnlyToggle_.onClick = [this]() {
        const bool aoip = aoipOnlyToggle_.getToggleState();
        engine_.setAoipOnlyMode(aoip, 48000.0, 128);
        refreshFromEngine();
    };
    addAndMakeVisible(aoipOnlyToggle_);

    addAndMakeVisible(inDevLabel_);
    inDevBox_.onChange = [this]() {
        if (inDevBox_.getSelectedId() > 0 && !engine_.isAoipOnlyMode()) {
            std::string err;
            if (!engine_.setInputDevice(inDevBox_.getText().toStdString(), &err)) {
                statusLabel_.setText("Device Error: " + err, juce::dontSendNotification);
            } else {
                statusLabel_.setText("Input device updated.", juce::dontSendNotification);
            }
        }
    };
    addAndMakeVisible(inDevBox_);

    addAndMakeVisible(outDevLabel_);
    outDevBox_.onChange = [this]() {
        if (outDevBox_.getSelectedId() > 0 && !engine_.isAoipOnlyMode()) {
            std::string err;
            if (!engine_.setOutputDevice(outDevBox_.getText().toStdString(), &err)) {
                statusLabel_.setText("Device Error: " + err, juce::dontSendNotification);
            } else {
                statusLabel_.setText("Output device updated.", juce::dontSendNotification);
            }
        }
    };
    addAndMakeVisible(outDevBox_);

    addAndMakeVisible(srLabel_);
    srBox_.onChange = [this]() {
        if (srBox_.getSelectedId() > 0) {
            const double sr = srBox_.getText().getDoubleValue();
            std::string err;
            if (!engine_.setSampleRate(sr, &err)) {
                statusLabel_.setText("Sample rate error: " + err, juce::dontSendNotification);
            } else {
                statusLabel_.setText("Sample rate set to " + juce::String(sr, 0) + " Hz",
                                     juce::dontSendNotification);
            }
        }
    };
    addAndMakeVisible(srBox_);

    addAndMakeVisible(bsLabel_);
    bsBox_.onChange = [this]() {
        if (bsBox_.getSelectedId() > 0) {
            const int bs = bsBox_.getText().getIntValue();
            std::string err;
            if (!engine_.setBufferSize(bs, &err)) {
                statusLabel_.setText("Buffer size error: " + err, juce::dontSendNotification);
            } else {
                statusLabel_.setText("Buffer size set to " + juce::String(bs) + " samples",
                                     juce::dontSendNotification);
            }
        }
    };
    addAndMakeVisible(bsBox_);

    // Signal Generator
    addAndMakeVisible(sigGenLabel_);
    sigTypeBox_.addItem("Off", 1);
    sigTypeBox_.addItem("1 kHz Sine (Ref)", 2);
    sigTypeBox_.addItem("440 Hz Sine", 3);
    sigTypeBox_.addItem("Pink Noise", 4);
    sigTypeBox_.addItem("White Noise", 5);
    sigTypeBox_.setSelectedId(1, juce::dontSendNotification);
    sigTypeBox_.onChange = [this]() {
        engine_.signalGenerator().setType(
            static_cast<daw::audio::TestSignalType>(std::max(0, sigTypeBox_.getSelectedId() - 1)));
    };
    addAndMakeVisible(sigTypeBox_);

    sigLevelBox_.addItem("-20 dBFS (SMPTE)", 1);
    sigLevelBox_.addItem("-18 dBFS (EBU)", 2);
    sigLevelBox_.addItem("-12 dBFS", 3);
    sigLevelBox_.addItem("-6 dBFS", 4);
    sigLevelBox_.setSelectedId(1, juce::dontSendNotification);
    sigLevelBox_.onChange = [this]() {
        static constexpr float levels[] = {-20.0f, -18.0f, -12.0f, -6.0f};
        const int idx = std::clamp(sigLevelBox_.getSelectedId() - 1, 0, 3);
        engine_.signalGenerator().setLevelDb(levels[idx]);
    };
    addAndMakeVisible(sigLevelBox_);

    sigMasterToggle_.onClick = [this]() {
        engine_.signalGenerator().setRouteToMaster(sigMasterToggle_.getToggleState());
    };
    addAndMakeVisible(sigMasterToggle_);

    saveProfileBtn_.onClick = [this]() { saveProfileAsync(); };
    loadProfileBtn_.onClick = [this]() { loadProfileAsync(); };
    resetPatchBtn_.onClick = [this]() {
        engine_.patchbay().resetToDefaults();
        for (auto& r : inputRows_) r->syncFromPatchbay();
        for (auto& r : hwOutRows_) r->syncFromPatchbay();
        for (auto& r : clTxRows_) r->syncFromPatchbay();
        statusLabel_.setText("I/O Patchbay reset to broadcast defaults.", juce::dontSendNotification);
    };
    addAndMakeVisible(saveProfileBtn_);
    addAndMakeVisible(loadProfileBtn_);
    addAndMakeVisible(resetPatchBtn_);

    statusLabel_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
    statusLabel_.setFont(juce::Font(juce::FontOptions(12.0f)));
    addAndMakeVisible(statusLabel_);

    auto styleHeader = [](juce::Label& l, juce::Colour c) {
        l.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        l.setColour(juce::Label::textColourId, c);
    };
    styleHeader(inputPatchHeader_, BroadcastPalette::textPrimary);
    styleHeader(hwOutHeader_, BroadcastPalette::green);
    styleHeader(clTxHeader_, BroadcastPalette::cyan);
    addAndMakeVisible(inputPatchHeader_);
    addAndMakeVisible(hwOutHeader_);
    addAndMakeVisible(clTxHeader_);

    inputPatchViewport_.setViewedComponent(&inputPatchContainer_, false);
    hwOutViewport_.setViewedComponent(&hwOutContainer_, false);
    clTxViewport_.setViewedComponent(&clTxContainer_, false);
    addAndMakeVisible(inputPatchViewport_);
    addAndMakeVisible(hwOutViewport_);
    addAndMakeVisible(clTxViewport_);

    rebuildPatchRows();
    refreshFromEngine();
}

IoPatchbayComponent::~IoPatchbayComponent() = default;

void IoPatchbayComponent::rebuildPatchRows() {
    inputRows_.clear();
    hwOutRows_.clear();
    clTxRows_.clear();

    const int nIn = engine_.mixer().activeInputCount();
    for (int i = 0; i < nIn; ++i) {
        auto row = std::make_unique<InputPatchRow>(engine_, i);
        inputPatchContainer_.addAndMakeVisible(*row);
        inputRows_.push_back(std::move(row));
    }

    constexpr int kVisibleOutRows = 16;
    for (int i = 0; i < kVisibleOutRows; ++i) {
        auto hwRow = std::make_unique<OutputRouteRow>(engine_, false, i);
        hwOutContainer_.addAndMakeVisible(*hwRow);
        hwOutRows_.push_back(std::move(hwRow));

        auto clRow = std::make_unique<OutputRouteRow>(engine_, true, i);
        clTxContainer_.addAndMakeVisible(*clRow);
        clTxRows_.push_back(std::move(clRow));
    }
}

void IoPatchbayComponent::populateDeviceBoxes() {
    const bool aoip = engine_.isAoipOnlyMode();
    aoipOnlyToggle_.setToggleState(aoip, juce::dontSendNotification);

    inDevBox_.clear(juce::dontSendNotification);
    outDevBox_.clear(juce::dontSendNotification);
    inDevBox_.setEnabled(!aoip);
    outDevBox_.setEnabled(!aoip);

    if (!aoip) {
        const auto curIn = engine_.getCurrentInputDeviceName();
        int id = 1;
        for (const auto& name : engine_.getAvailableInputDeviceNames()) {
            inDevBox_.addItem(name, id);
            if (name == curIn) inDevBox_.setSelectedId(id, juce::dontSendNotification);
            ++id;
        }
        const auto curOut = engine_.getCurrentOutputDeviceName();
        id = 1;
        for (const auto& name : engine_.getAvailableOutputDeviceNames()) {
            outDevBox_.addItem(name, id);
            if (name == curOut) outDevBox_.setSelectedId(id, juce::dontSendNotification);
            ++id;
        }
    } else {
        inDevBox_.addItem("CrossLink AoIP Virtual Clock", 1);
        inDevBox_.setSelectedId(1, juce::dontSendNotification);
        outDevBox_.addItem("CrossLink AoIP Virtual Clock", 1);
        outDevBox_.setSelectedId(1, juce::dontSendNotification);
    }

    const auto snap = engine_.telemetry().snapshot();
    srBox_.clear(juce::dontSendNotification);
    int id = 1;
    for (double sr : engine_.getAvailableSampleRates()) {
        srBox_.addItem(juce::String(sr, 0), id);
        if (std::abs(sr - snap.sampleRate) < 1.0) srBox_.setSelectedId(id, juce::dontSendNotification);
        ++id;
    }

    bsBox_.clear(juce::dontSendNotification);
    id = 1;
    for (int bs : engine_.getAvailableBufferSizes()) {
        bsBox_.addItem(juce::String(bs), id);
        if (bs == snap.bufferSize) bsBox_.setSelectedId(id, juce::dontSendNotification);
        ++id;
    }
}

void IoPatchbayComponent::refreshFromEngine() {
    populateDeviceBoxes();
    for (auto& r : inputRows_) r->syncFromPatchbay();
    for (auto& r : hwOutRows_) r->syncFromPatchbay();
    for (auto& r : clTxRows_) r->syncFromPatchbay();
}

void IoPatchbayComponent::saveProfileAsync() {
    activeChooser_ = std::make_unique<juce::FileChooser>(
        "Save BroadcastDAW I/O Profile",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("broadcast_io_profile.json"),
        "*.json");
    juce::Component::SafePointer<IoPatchbayComponent> safe(this);
    activeChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                                [safe](const juce::FileChooser& fc) {
                                    if (!safe) return;
                                    const auto f = fc.getResult();
                                    if (f == juce::File()) return;
                                    const bool ok = safe->engine_.patchbay().saveProfileToFile(f.getFullPathName().toStdString());
                                    safe->statusLabel_.setText(ok ? "Saved profile: " + f.getFileName()
                                                                  : "Failed to save profile.",
                                                               juce::dontSendNotification);
                                });
}

void IoPatchbayComponent::loadProfileAsync() {
    activeChooser_ = std::make_unique<juce::FileChooser>(
        "Load BroadcastDAW I/O Profile",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.json");
    juce::Component::SafePointer<IoPatchbayComponent> safe(this);
    activeChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                [safe](const juce::FileChooser& fc) {
                                    if (!safe) return;
                                    const auto f = fc.getResult();
                                    if (!f.existsAsFile()) return;
                                    const bool ok = safe->engine_.patchbay().loadProfileFromFile(f.getFullPathName().toStdString());
                                    safe->refreshFromEngine();
                                    safe->statusLabel_.setText(ok ? "Loaded profile: " + f.getFileName()
                                                                  : "Invalid profile JSON.",
                                                               juce::dontSendNotification);
                                });
}

void IoPatchbayComponent::paint(juce::Graphics& g) {
    g.fillAll(BroadcastPalette::bgDark);
    auto topCard = getLocalBounds().reduced(10).removeFromTop(112).toFloat();
    g.setColour(BroadcastPalette::panelBg);
    g.fillRoundedRectangle(topCard, 6.0f);
    g.setColour(BroadcastPalette::border);
    g.drawRoundedRectangle(topCard, 6.0f, 1.0f);
}

void IoPatchbayComponent::resized() {
    auto area = getLocalBounds().reduced(10);
    auto topCard = area.removeFromTop(112).reduced(10, 8);

    auto row1 = topCard.removeFromTop(26);
    aoipOnlyToggle_.setBounds(row1.removeFromLeft(280));
    row1.removeFromLeft(12);
    inDevLabel_.setBounds(row1.removeFromLeft(88));
    inDevBox_.setBounds(row1.removeFromLeft(210));
    row1.removeFromLeft(12);
    outDevLabel_.setBounds(row1.removeFromLeft(96));
    outDevBox_.setBounds(row1.removeFromLeft(210));
    row1.removeFromLeft(12);
    srLabel_.setBounds(row1.removeFromLeft(84));
    srBox_.setBounds(row1.removeFromLeft(90));
    row1.removeFromLeft(10);
    bsLabel_.setBounds(row1.removeFromLeft(78));
    bsBox_.setBounds(row1.removeFromLeft(76));

    topCard.removeFromTop(8);
    auto row2 = topCard.removeFromTop(26);
    sigGenLabel_.setBounds(row2.removeFromLeft(80));
    sigTypeBox_.setBounds(row2.removeFromLeft(140));
    row2.removeFromLeft(6);
    sigLevelBox_.setBounds(row2.removeFromLeft(140));
    row2.removeFromLeft(8);
    sigMasterToggle_.setBounds(row2.removeFromLeft(130));
    row2.removeFromLeft(16);
    saveProfileBtn_.setBounds(row2.removeFromLeft(118));
    row2.removeFromLeft(6);
    loadProfileBtn_.setBounds(row2.removeFromLeft(118));
    row2.removeFromLeft(6);
    resetPatchBtn_.setBounds(row2.removeFromLeft(110));

    topCard.removeFromTop(6);
    statusLabel_.setBounds(topCard);

    area.removeFromTop(10);

    // 3 columns: Mixer Inputs | Hardware Outputs | CrossLink TX
    auto leftCol = area.removeFromLeft(440);
    area.removeFromLeft(10);
    auto midCol = area.removeFromLeft(area.getWidth() / 2);
    area.removeFromLeft(10);
    auto rightCol = area;

    inputPatchHeader_.setBounds(leftCol.removeFromTop(22));
    inputPatchViewport_.setBounds(leftCol);

    hwOutHeader_.setBounds(midCol.removeFromTop(22));
    hwOutViewport_.setBounds(midCol);

    clTxHeader_.setBounds(rightCol.removeFromTop(22));
    clTxViewport_.setBounds(rightCol);

    constexpr int kRowH = 28;
    int y = 0;
    const int inW = std::max(410, leftCol.getWidth() - 16);
    for (auto& r : inputRows_) {
        r->setBounds(0, y, inW, kRowH);
        y += kRowH;
    }
    inputPatchContainer_.setSize(inW, y + 4);

    y = 0;
    const int hwW = std::max(300, midCol.getWidth() - 16);
    for (auto& r : hwOutRows_) {
        r->setBounds(0, y, hwW, kRowH);
        y += kRowH;
    }
    hwOutContainer_.setSize(hwW, y + 4);

    y = 0;
    const int clW = std::max(300, rightCol.getWidth() - 16);
    for (auto& r : clTxRows_) {
        r->setBounds(0, y, clW, kRowH);
        y += kRowH;
    }
    clTxContainer_.setSize(clW, y + 4);
}

}  // namespace daw::ui
