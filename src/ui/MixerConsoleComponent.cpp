#include "ui/MixerConsoleComponent.h"

#include <cstdio>

#include "ui/BroadcastLookAndFeel.h"
#include "ui/InsertRackStripComponent.h"

namespace daw::ui {

namespace {

juce::String formatDb(float db) {
    if (db <= -89.0f) return "-inf";
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%+.1f", db);
    return buf;
}

juce::String shortInputSourceLabel(const daw::audio::InputPatchEntry& e) {
    switch (e.sourceType) {
        case daw::audio::InputSourceType::None:
            return "OFF";
        case daw::audio::InputSourceType::Hardware:
            return e.stereo
                       ? ("HW " + juce::String(e.leftChannel + 1) + "-" + juce::String(e.rightChannel + 1))
                       : ("HW " + juce::String(e.leftChannel + 1));
        case daw::audio::InputSourceType::CrossLinkRx:
            return e.stereo
                       ? ("CL " + juce::String(e.leftChannel + 1) + "-" + juce::String(e.rightChannel + 1))
                       : ("CL " + juce::String(e.leftChannel + 1));
        case daw::audio::InputSourceType::TestGenerator:
            return "TONE";
    }
    return "OFF";
}

}  // namespace

// ============================================================================
// Input Channel Strip (with embedded 8-slot Insert Rack)
// ============================================================================
class MixerConsoleComponent::InputStripComponent final : public juce::Component {
public:
    InputStripComponent(daw::audio::AudioEngine& engine,
                        daw::plugins::PluginWindowManager& winMgr,
                        int index)
        : engine_(engine),
          chIndex_(index),
          insertRackUi_(engine, winMgr, engine.mixer().inputRack(index),
                        "in_" + std::to_string(index), engine.mixer().inputName(index)) {
        auto& params = engine_.mixer().inputParams(chIndex_);

        nameLabel_.setText(engine_.mixer().inputName(chIndex_), juce::dontSendNotification);
        nameLabel_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
        nameLabel_.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(nameLabel_);

        sourceBtn_.onClick = [this]() { showSourceMenu(); };
        addAndMakeVisible(sourceBtn_);

        addAndMakeVisible(insertRackUi_);

        trimKnob_.setSliderStyle(juce::Slider::RotaryVerticalDrag);
        trimKnob_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        trimKnob_.setRange(-24.0, 24.0, 0.1);
        trimKnob_.setDoubleClickReturnValue(true, 0.0);
        trimKnob_.setValue(params.trimDb.load(std::memory_order_relaxed), juce::dontSendNotification);
        trimKnob_.setTooltip("Input Trim (dB)");
        trimKnob_.onValueChange = [this]() {
            engine_.mixer().inputParams(chIndex_).trimDb.store(
                static_cast<float>(trimKnob_.getValue()), std::memory_order_relaxed);
        };
        addAndMakeVisible(trimKnob_);

        phaseBtn_.setButtonText(juce::String::fromUTF8("\xc3\x98"));
        phaseBtn_.setClickingTogglesState(true);
        phaseBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::cyan);
        phaseBtn_.onClick = [this]() {
            engine_.mixer().inputParams(chIndex_).phaseInvert.store(
                phaseBtn_.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(phaseBtn_);

        hpfBtn_.setButtonText("HPF");
        hpfBtn_.setClickingTogglesState(true);
        hpfBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::cyan);
        hpfBtn_.onClick = [this]() {
            engine_.mixer().inputParams(chIndex_).hpfEnabled.store(
                hpfBtn_.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(hpfBtn_);

        masterRouteBtn_.setButtonText("M");
        masterRouteBtn_.setClickingTogglesState(true);
        masterRouteBtn_.setToggleState(true, juce::dontSendNotification);
        masterRouteBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::green);
        masterRouteBtn_.onClick = [this]() {
            engine_.mixer().inputParams(chIndex_).routeToMaster.store(
                masterRouteBtn_.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(masterRouteBtn_);

        for (int g = 0; g < daw::audio::kNumSubgroups; ++g) {
            auto& btn = grpBtns_[static_cast<size_t>(g)];
            btn.setButtonText(juce::String(g + 1));
            btn.setClickingTogglesState(true);
            btn.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::cyan);
            btn.onClick = [this]() { updateSubgroupMask(); };
            addAndMakeVisible(btn);
        }

        panKnob_.setSliderStyle(juce::Slider::RotaryVerticalDrag);
        panKnob_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        panKnob_.setRange(-1.0, 1.0, 0.01);
        panKnob_.setDoubleClickReturnValue(true, 0.0);
        panKnob_.setValue(0.0, juce::dontSendNotification);
        panKnob_.setTooltip("Pan / Balance");
        panKnob_.onValueChange = [this]() {
            engine_.mixer().inputParams(chIndex_).pan.store(
                static_cast<float>(panKnob_.getValue()), std::memory_order_relaxed);
        };
        addAndMakeVisible(panKnob_);

        muteBtn_.setButtonText("MUTE");
        muteBtn_.setClickingTogglesState(true);
        muteBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::red);
        muteBtn_.setColour(juce::TextButton::textColourOnId, BroadcastPalette::textPrimary);
        muteBtn_.onClick = [this]() {
            engine_.mixer().inputParams(chIndex_).mute.store(
                muteBtn_.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(muteBtn_);

        soloBtn_.setButtonText("SOLO");
        soloBtn_.setClickingTogglesState(true);
        soloBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::amber);
        soloBtn_.onClick = [this]() {
            engine_.mixer().inputParams(chIndex_).solo.store(
                soloBtn_.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(soloBtn_);

        recArmBtn_.setButtonText("R");
        recArmBtn_.setClickingTogglesState(true);
        recArmBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::red);
        recArmBtn_.setColour(juce::TextButton::textColourOnId, BroadcastPalette::textPrimary);
        recArmBtn_.setTooltip("Arm Track for Multitrack Recording");
        recArmBtn_.onClick = [this]() {
            engine_.recorder().setTrackArmed(daw::recorder::kRecTrackInputBase + chIndex_,
                                             recArmBtn_.getToggleState());
        };
        addAndMakeVisible(recArmBtn_);

        fader_.setSliderStyle(juce::Slider::LinearVertical);
        fader_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        fader_.setRange(-90.0, 12.0, 0.1);
        fader_.setSkewFactorFromMidPoint(-12.0);
        fader_.setDoubleClickReturnValue(true, 0.0);
        fader_.setValue(0.0, juce::dontSendNotification);
        fader_.onValueChange = [this]() {
            const float db = static_cast<float>(fader_.getValue());
            engine_.mixer().inputParams(chIndex_).faderDb.store(
                db <= -89.5f ? -96.0f : db, std::memory_order_relaxed);
            dbLabel_.setText(formatDb(db), juce::dontSendNotification);
        };
        addAndMakeVisible(fader_);

        meter_.setOnClipClicked([this]() { engine_.mixer().inputMeter(chIndex_).clearClip(); });
        addAndMakeVisible(meter_);

        dbLabel_.setText("+0.0", juce::dontSendNotification);
        dbLabel_.setFont(juce::Font(juce::FontOptions(10.5f)));
        dbLabel_.setJustificationType(juce::Justification::centred);
        dbLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
        addAndMakeVisible(dbLabel_);

        refreshSourceBadge();
    }

    void tickMeterAndStates(bool tickInserts) {
        meter_.updateFromSnapshot(engine_.mixer().inputMeter(chIndex_).consume());
        const auto& p = engine_.mixer().inputParams(chIndex_);
        const bool solo = p.solo.load(std::memory_order_relaxed);
        if (soloBtn_.getToggleState() != solo) {
            soloBtn_.setToggleState(solo, juce::dontSendNotification);
        }
        const bool mute = p.mute.load(std::memory_order_relaxed);
        if (muteBtn_.getToggleState() != mute) {
            muteBtn_.setToggleState(mute, juce::dontSendNotification);
        }
        if (!fader_.isMouseButtonDown()) {
            const float targetDb = std::clamp(p.faderDb.load(std::memory_order_relaxed), -90.0f, 12.0f);
            if (std::fabs(static_cast<float>(fader_.getValue()) - targetDb) > 0.15f) {
                fader_.setValue(targetDb, juce::dontSendNotification);
                dbLabel_.setText(formatDb(targetDb), juce::dontSendNotification);
            }
        }
        if (!panKnob_.isMouseButtonDown()) {
            const float targetPan = p.pan.load(std::memory_order_relaxed);
            if (std::fabs(static_cast<float>(panKnob_.getValue()) - targetPan) > 0.015f) {
                panKnob_.setValue(targetPan, juce::dontSendNotification);
            }
        }
        const bool armed = engine_.recorder().isTrackArmed(daw::recorder::kRecTrackInputBase + chIndex_);
        if (recArmBtn_.getToggleState() != armed) {
            recArmBtn_.setToggleState(armed, juce::dontSendNotification);
        }
        const bool phase = p.phaseInvert.load(std::memory_order_relaxed);
        if (phaseBtn_.getToggleState() != phase) {
            phaseBtn_.setToggleState(phase, juce::dontSendNotification);
        }
        if (tickInserts) {
            insertRackUi_.tickStatus();
            refreshSourceBadge();
            const juce::String curName(engine_.mixer().inputName(chIndex_));
            if (nameLabel_.getText() != curName) {
                nameLabel_.setText(curName, juce::dontSendNotification);
            }
            const int delaySmp = p.alignDelaySamples.load(std::memory_order_relaxed);
            if (delaySmp > 0) {
                const double ms = (static_cast<double>(delaySmp) / std::max(1.0, engine_.mixer().sampleRate())) * 1000.0;
                sourceBtn_.setTooltip("Auto-Synced Delay: +" + juce::String(ms, 2) + " ms (" + juce::String(delaySmp) + " smp)");
            } else {
                sourceBtn_.setTooltip("Click to select Input Source (HW 1-128 / CrossLink RX 1-64)");
            }
        }
    }

    void paint(juce::Graphics& g) override {
        auto b = getLocalBounds().toFloat().reduced(2.0f);
        g.setColour(BroadcastPalette::stripBg);
        g.fillRoundedRectangle(b, 5.0f);

        const auto patch = engine_.patchbay().getMixerInputPatch(chIndex_);
        const juce::Colour topAccent =
            patch.sourceType == daw::audio::InputSourceType::CrossLinkRx
                ? BroadcastPalette::cyan
                : (patch.sourceType == daw::audio::InputSourceType::TestGenerator
                       ? BroadcastPalette::amber
                       : BroadcastPalette::border.brighter(0.25f));
        g.setColour(topAccent);
        g.fillRoundedRectangle(b.removeFromTop(4.0f), 2.0f);

        g.setColour(BroadcastPalette::border);
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(2.0f), 5.0f, 1.0f);
    }

    void resized() override {
        auto r = getLocalBounds().reduced(6, 7);
        nameLabel_.setBounds(r.removeFromTop(17));
        r.removeFromTop(2);
        sourceBtn_.setBounds(r.removeFromTop(19));
        r.removeFromTop(5);

        // Trim + Phase/HPF
        auto trimRow = r.removeFromTop(34);
        trimKnob_.setBounds(trimRow.removeFromLeft(34));
        trimRow.removeFromLeft(3);
        auto utilCol = trimRow;
        phaseBtn_.setBounds(utilCol.removeFromTop(16));
        utilCol.removeFromTop(2);
        hpfBtn_.setBounds(utilCol);
        r.removeFromTop(5);

        // 8-slot Insert Rack (4 visible + 1-4/5-8 bank switch)
        insertRackUi_.setBounds(r.removeFromTop(88));
        r.removeFromTop(5);

        // Route row: M + G1..G4
        auto routeRow = r.removeFromTop(17);
        const int btnW = routeRow.getWidth() / 5;
        masterRouteBtn_.setBounds(routeRow.removeFromLeft(btnW).reduced(1, 0));
        for (int g = 0; g < daw::audio::kNumSubgroups; ++g) {
            grpBtns_[static_cast<size_t>(g)].setBounds(routeRow.removeFromLeft(btnW).reduced(1, 0));
        }
        r.removeFromTop(4);

        // Pan knob
        auto panRow = r.removeFromTop(30);
        panKnob_.setBounds(panRow.withSizeKeepingCentre(30, 30));
        r.removeFromTop(4);

        // Mute / Solo / Rec Arm
        auto msRow = r.removeFromTop(21);
        recArmBtn_.setBounds(msRow.removeFromRight(20).reduced(1, 0));
        muteBtn_.setBounds(msRow.removeFromLeft(msRow.getWidth() / 2).reduced(1, 0));
        soloBtn_.setBounds(msRow.reduced(1, 0));
        r.removeFromTop(5);

        // Bottom dB readout
        dbLabel_.setBounds(r.removeFromBottom(15));
        r.removeFromBottom(2);

        // Fader + Meter side by side
        meter_.setBounds(r.removeFromRight(18));
        r.removeFromRight(3);
        fader_.setBounds(r);
    }

private:
    void updateSubgroupMask() {
        uint8_t mask = 0;
        for (int g = 0; g < daw::audio::kNumSubgroups; ++g) {
            if (grpBtns_[static_cast<size_t>(g)].getToggleState()) {
                mask |= static_cast<uint8_t>(1u << g);
            }
        }
        engine_.mixer().inputParams(chIndex_).subgroupMask.store(mask, std::memory_order_relaxed);
    }

    void refreshSourceBadge() {
        const auto p = engine_.patchbay().getMixerInputPatch(chIndex_);
        const auto txt = shortInputSourceLabel(p);
        if (sourceBtn_.getButtonText() != txt) {
            sourceBtn_.setButtonText(txt);
            const bool isCl = (p.sourceType == daw::audio::InputSourceType::CrossLinkRx);
            sourceBtn_.setColour(juce::TextButton::buttonColourId,
                                 isCl ? BroadcastPalette::cyan.withAlpha(0.22f)
                                      : BroadcastPalette::stripHeader);
            repaint();
        }
    }

    void showSourceMenu() {
        juce::PopupMenu menu;
        menu.addItem(1, "Off");
        menu.addItem(2, "Test Signal Generator");

        // 128 Hardware Inputs (banked by 32)
        juce::PopupMenu hwRoot;
        for (int b = 0; b < 4; ++b) {
            juce::PopupMenu bankMenu;
            const int start = b * 32;
            for (int i = start; i < start + 32; ++i) {
                const auto alias = engine_.patchbay().hardwareInputAlias(i);
                bankMenu.addItem(1000 + i, "HW " + juce::String(i + 1) + " (" + juce::String(alias) + ") [Mono]");
            }
            bankMenu.addSeparator();
            for (int i = start; i < start + 32; i += 2) {
                bankMenu.addItem(2000 + i, "HW " + juce::String(i + 1) + "-" + juce::String(i + 2) + " [Stereo]");
            }
            hwRoot.addSubMenu("HW In " + juce::String(start + 1) + "-" + juce::String(start + 32), bankMenu);
        }
        menu.addSubMenu("Hardware Input (1-128)", hwRoot);

        // 64 CrossLink RX Inputs (banked by 32)
        juce::PopupMenu clRoot;
        for (int b = 0; b < 2; ++b) {
            juce::PopupMenu bankMenu;
            const int start = b * 32;
            for (int i = start; i < start + 32; ++i) {
                bankMenu.addItem(3000 + i, "CrossLink RX " + juce::String(i + 1) + " [Mono]");
            }
            bankMenu.addSeparator();
            for (int i = start; i < start + 32; i += 2) {
                bankMenu.addItem(4000 + i, "CrossLink RX " + juce::String(i + 1) + "-" + juce::String(i + 2) + " [Stereo]");
            }
            clRoot.addSubMenu("CL RX " + juce::String(start + 1) + "-" + juce::String(start + 32), bankMenu);
        }
        menu.addSubMenu("CrossLink AoIP RX (1-64)", clRoot);

        juce::Component::SafePointer<InputStripComponent> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&sourceBtn_),
                           [safe](int res) {
                               if (!safe || res == 0) return;
                               daw::audio::InputPatchEntry e{};
                               if (res == 1) {
                                   e.sourceType = daw::audio::InputSourceType::None;
                               } else if (res == 2) {
                                   e.sourceType = daw::audio::InputSourceType::TestGenerator;
                               } else if (res >= 1000 && res < 2000) {
                                   e.sourceType = daw::audio::InputSourceType::Hardware;
                                   e.leftChannel = static_cast<int16_t>(res - 1000);
                                   e.stereo = false;
                               } else if (res >= 2000 && res < 3000) {
                                   e.sourceType = daw::audio::InputSourceType::Hardware;
                                   e.leftChannel = static_cast<int16_t>(res - 2000);
                                   e.rightChannel = static_cast<int16_t>(res - 2000 + 1);
                                   e.stereo = true;
                               } else if (res >= 3000 && res < 4000) {
                                   e.sourceType = daw::audio::InputSourceType::CrossLinkRx;
                                   e.leftChannel = static_cast<int16_t>(res - 3000);
                                   e.stereo = false;
                               } else if (res >= 4000 && res < 5000) {
                                   e.sourceType = daw::audio::InputSourceType::CrossLinkRx;
                                   e.leftChannel = static_cast<int16_t>(res - 4000);
                                   e.rightChannel = static_cast<int16_t>(res - 4000 + 1);
                                   e.stereo = true;
                               }
                               safe->engine_.patchbay().setMixerInputPatch(safe->chIndex_, e);
                               safe->refreshSourceBadge();
                           });
    }

    daw::audio::AudioEngine& engine_;
    int chIndex_ = 0;

    juce::Label nameLabel_;
    juce::TextButton sourceBtn_;
    InsertRackStripComponent insertRackUi_;
    juce::Slider trimKnob_;
    juce::TextButton phaseBtn_;
    juce::TextButton hpfBtn_;
    juce::TextButton masterRouteBtn_;
    std::array<juce::TextButton, daw::audio::kNumSubgroups> grpBtns_;
    juce::Slider panKnob_;
    juce::TextButton muteBtn_;
    juce::TextButton soloBtn_;
    juce::TextButton recArmBtn_;
    juce::Slider fader_;
    StereoMeterComponent meter_;
    juce::Label dbLabel_;
};

// ============================================================================
// Subgroup / Aux Bus Strip (with embedded 8-slot Insert Rack)
// ============================================================================
class MixerConsoleComponent::BusStripComponent final : public juce::Component {
public:
    BusStripComponent(daw::audio::AudioEngine& engine,
                      daw::plugins::PluginWindowManager& winMgr,
                      bool isSubgroup,
                      int busIndex)
        : engine_(engine),
          isSubgroup_(isSubgroup),
          busIndex_(busIndex),
          insertRackUi_(engine, winMgr,
                        isSubgroup ? engine.mixer().subgroupRack(busIndex)
                                   : engine.mixer().auxRack(busIndex),
                        (isSubgroup ? "sg_" : "aux_") + std::to_string(busIndex),
                        isSubgroup ? engine.mixer().subgroupName(busIndex)
                                   : engine.mixer().auxName(busIndex)) {
        const std::string title = isSubgroup_ ? engine_.mixer().subgroupName(busIndex_)
                                              : engine_.mixer().auxName(busIndex_);
        nameLabel_.setText(title, juce::dontSendNotification);
        nameLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        nameLabel_.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(nameLabel_);

        typeLabel_.setText(isSubgroup_ ? "SUBGROUP" : "AUX BUS", juce::dontSendNotification);
        typeLabel_.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));
        typeLabel_.setJustificationType(juce::Justification::centred);
        typeLabel_.setColour(juce::Label::textColourId,
                             isSubgroup_ ? BroadcastPalette::cyan : BroadcastPalette::amber);
        addAndMakeVisible(typeLabel_);

        addAndMakeVisible(insertRackUi_);

        muteBtn_.setButtonText("MUTE");
        muteBtn_.setClickingTogglesState(true);
        muteBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::red);
        muteBtn_.setColour(juce::TextButton::textColourOnId, BroadcastPalette::textPrimary);
        muteBtn_.onClick = [this]() {
            busParams().mute.store(muteBtn_.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(muteBtn_);

        soloBtn_.setButtonText("SOLO");
        soloBtn_.setClickingTogglesState(true);
        soloBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::amber);
        soloBtn_.onClick = [this]() {
            busParams().solo.store(soloBtn_.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(soloBtn_);

        recArmBtn_.setButtonText("R");
        recArmBtn_.setClickingTogglesState(true);
        recArmBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::red);
        recArmBtn_.setColour(juce::TextButton::textColourOnId, BroadcastPalette::textPrimary);
        recArmBtn_.setTooltip("Arm Bus Stem for Multitrack Recording");
        recArmBtn_.onClick = [this]() {
            const int trackIdx = (isSubgroup_ ? daw::recorder::kRecTrackSubgroupBase
                                              : daw::recorder::kRecTrackAuxBase) + busIndex_;
            engine_.recorder().setTrackArmed(trackIdx, recArmBtn_.getToggleState());
        };
        addAndMakeVisible(recArmBtn_);

        fader_.setSliderStyle(juce::Slider::LinearVertical);
        fader_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        fader_.setRange(-90.0, 12.0, 0.1);
        fader_.setSkewFactorFromMidPoint(-12.0);
        fader_.setDoubleClickReturnValue(true, 0.0);
        fader_.setValue(0.0, juce::dontSendNotification);
        fader_.setColour(juce::Slider::trackColourId,
                         isSubgroup_ ? BroadcastPalette::cyan : BroadcastPalette::amber);
        fader_.onValueChange = [this]() {
            const float db = static_cast<float>(fader_.getValue());
            busParams().faderDb.store(db <= -89.5f ? -96.0f : db, std::memory_order_relaxed);
            dbLabel_.setText(formatDb(db), juce::dontSendNotification);
        };
        addAndMakeVisible(fader_);

        meter_.setOnClipClicked([this]() { busMeter().clearClip(); });
        addAndMakeVisible(meter_);

        dbLabel_.setText("+0.0", juce::dontSendNotification);
        dbLabel_.setFont(juce::Font(juce::FontOptions(10.5f)));
        dbLabel_.setJustificationType(juce::Justification::centred);
        dbLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
        addAndMakeVisible(dbLabel_);
    }

    void tickMeterAndStates(bool tickInserts) {
        meter_.updateFromSnapshot(busMeter().consume());
        const bool solo = busParams().solo.load(std::memory_order_relaxed);
        if (soloBtn_.getToggleState() != solo) {
            soloBtn_.setToggleState(solo, juce::dontSendNotification);
        }
        const int trackIdx = (isSubgroup_ ? daw::recorder::kRecTrackSubgroupBase
                                          : daw::recorder::kRecTrackAuxBase) + busIndex_;
        const bool armed = engine_.recorder().isTrackArmed(trackIdx);
        if (recArmBtn_.getToggleState() != armed) {
            recArmBtn_.setToggleState(armed, juce::dontSendNotification);
        }
        if (tickInserts) insertRackUi_.tickStatus();
    }

    void paint(juce::Graphics& g) override {
        auto b = getLocalBounds().toFloat().reduced(2.0f);
        g.setColour(BroadcastPalette::panelBg.brighter(0.05f));
        g.fillRoundedRectangle(b, 5.0f);
        g.setColour(isSubgroup_ ? BroadcastPalette::cyan.withAlpha(0.75f)
                                : BroadcastPalette::amber.withAlpha(0.75f));
        g.fillRoundedRectangle(b.removeFromTop(4.0f), 2.0f);
        g.setColour(BroadcastPalette::border);
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(2.0f), 5.0f, 1.0f);
    }

    void resized() override {
        auto r = getLocalBounds().reduced(6, 7);
        nameLabel_.setBounds(r.removeFromTop(17));
        typeLabel_.setBounds(r.removeFromTop(14));
        r.removeFromTop(6);

        insertRackUi_.setBounds(r.removeFromTop(88));
        r.removeFromTop(8);

        auto msRow = r.removeFromTop(21);
        recArmBtn_.setBounds(msRow.removeFromRight(20).reduced(1, 0));
        muteBtn_.setBounds(msRow.removeFromLeft(msRow.getWidth() / 2).reduced(1, 0));
        soloBtn_.setBounds(msRow.reduced(1, 0));
        r.removeFromTop(6);

        dbLabel_.setBounds(r.removeFromBottom(15));
        r.removeFromBottom(2);

        meter_.setBounds(r.removeFromRight(18));
        r.removeFromRight(3);
        fader_.setBounds(r);
    }

private:
    daw::audio::BusChannelParams& busParams() {
        return isSubgroup_ ? engine_.mixer().subgroupParams(busIndex_)
                           : engine_.mixer().auxParams(busIndex_);
    }
    daw::core::AtomicStereoMeter& busMeter() {
        return isSubgroup_ ? engine_.mixer().subgroupMeter(busIndex_)
                           : engine_.mixer().auxMeter(busIndex_);
    }

    daw::audio::AudioEngine& engine_;
    bool isSubgroup_ = true;
    int busIndex_ = 0;

    juce::Label nameLabel_;
    juce::Label typeLabel_;
    InsertRackStripComponent insertRackUi_;
    juce::TextButton muteBtn_;
    juce::TextButton soloBtn_;
    juce::TextButton recArmBtn_;
    juce::Slider fader_;
    StereoMeterComponent meter_;
    juce::Label dbLabel_;
};

// ============================================================================
// Docked Master PGM (with Mastering Insert Rack) + Control Room / Monitor Panel
// ============================================================================
class MixerConsoleComponent::MasterMonitorPanel final : public juce::Component {
public:
    MasterMonitorPanel(daw::audio::AudioEngine& engine,
                       daw::plugins::PluginWindowManager& winMgr)
        : engine_(engine),
          masterRackUi_(engine, winMgr, engine.mixer().masterRack(), "master", "Master PGM") {
        masterTitle_.setText("MASTER PGM", juce::dontSendNotification);
        masterTitle_.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
        masterTitle_.setJustificationType(juce::Justification::centred);
        masterTitle_.setColour(juce::Label::textColourId, BroadcastPalette::green);
        addAndMakeVisible(masterTitle_);

        addAndMakeVisible(masterRackUi_);

        masterMuteBtn_.setButtonText("MUTE");
        masterMuteBtn_.setClickingTogglesState(true);
        masterMuteBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::red);
        masterMuteBtn_.setColour(juce::TextButton::textColourOnId, BroadcastPalette::textPrimary);
        masterMuteBtn_.onClick = [this]() {
            engine_.mixer().masterParams().mute.store(masterMuteBtn_.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(masterMuteBtn_);

        masterDimBtn_.setButtonText("DIM");
        masterDimBtn_.setClickingTogglesState(true);
        masterDimBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::amber);
        masterDimBtn_.onClick = [this]() {
            engine_.mixer().masterParams().dim.store(masterDimBtn_.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(masterDimBtn_);

        limiterBtn_.setButtonText("LIMIT -0.5");
        limiterBtn_.setClickingTogglesState(true);
        limiterBtn_.setToggleState(true, juce::dontSendNotification);
        limiterBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::green);
        limiterBtn_.onClick = [this]() {
            engine_.mixer().masterParams().safetyLimiterEnabled.store(
                limiterBtn_.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(limiterBtn_);

        masterFader_.setSliderStyle(juce::Slider::LinearVertical);
        masterFader_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        masterFader_.setRange(-90.0, 12.0, 0.1);
        masterFader_.setSkewFactorFromMidPoint(-12.0);
        masterFader_.setDoubleClickReturnValue(true, 0.0);
        masterFader_.setValue(0.0, juce::dontSendNotification);
        masterFader_.setColour(juce::Slider::trackColourId, BroadcastPalette::green);
        masterFader_.onValueChange = [this]() {
            const float db = static_cast<float>(masterFader_.getValue());
            engine_.mixer().masterParams().faderDb.store(
                db <= -89.5f ? -96.0f : db, std::memory_order_relaxed);
            masterDbLabel_.setText(formatDb(db) + " dB", juce::dontSendNotification);
        };
        addAndMakeVisible(masterFader_);

        masterMeter_.setOnClipClicked([this]() { engine_.mixer().masterMeter().clearClip(); });
        addAndMakeVisible(masterMeter_);

        masterDbLabel_.setText("+0.0 dB", juce::dontSendNotification);
        masterDbLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        masterDbLabel_.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(masterDbLabel_);

        // ---- Control Room / Monitor (Cue) ----
        monTitle_.setText("CONTROL ROOM", juce::dontSendNotification);
        monTitle_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        monTitle_.setJustificationType(juce::Justification::centred);
        monTitle_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
        addAndMakeVisible(monTitle_);

        soloBanner_.setText("NORMAL", juce::dontSendNotification);
        soloBanner_.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
        soloBanner_.setJustificationType(juce::Justification::centred);
        soloBanner_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
        addAndMakeVisible(soloBanner_);

        monSourceBox_.addItem("Master PGM", static_cast<int>(daw::audio::OutputBusSource::MasterPgm));
        monSourceBox_.addItem("Subgroup 1", static_cast<int>(daw::audio::OutputBusSource::Subgroup1));
        monSourceBox_.addItem("Subgroup 2", static_cast<int>(daw::audio::OutputBusSource::Subgroup2));
        monSourceBox_.addItem("Subgroup 3", static_cast<int>(daw::audio::OutputBusSource::Subgroup3));
        monSourceBox_.addItem("Subgroup 4", static_cast<int>(daw::audio::OutputBusSource::Subgroup4));
        monSourceBox_.addItem("Aux 1", static_cast<int>(daw::audio::OutputBusSource::Aux1));
        monSourceBox_.addItem("Aux 2", static_cast<int>(daw::audio::OutputBusSource::Aux2));
        monSourceBox_.setSelectedId(static_cast<int>(daw::audio::OutputBusSource::MasterPgm), juce::dontSendNotification);
        monSourceBox_.onChange = [this]() {
            engine_.mixer().monitorParams().monitorSource.store(
                monSourceBox_.getSelectedId(), std::memory_order_relaxed);
        };
        addAndMakeVisible(monSourceBox_);

        soloModeBtn_.setButtonText("MODE: PFL");
        soloModeBtn_.setClickingTogglesState(true);
        soloModeBtn_.onClick = [this]() {
            const bool afl = soloModeBtn_.getToggleState();
            soloModeBtn_.setButtonText(afl ? "MODE: AFL" : "MODE: PFL");
            engine_.mixer().monitorParams().soloMode.store(
                static_cast<int>(afl ? daw::audio::SoloMode::AFL : daw::audio::SoloMode::PFL),
                std::memory_order_relaxed);
        };
        addAndMakeVisible(soloModeBtn_);

        monMonoBtn_.setButtonText("MONO");
        monMonoBtn_.setClickingTogglesState(true);
        monMonoBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::cyan);
        monMonoBtn_.onClick = [this]() {
            engine_.mixer().monitorParams().monoSum.store(monMonoBtn_.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(monMonoBtn_);

        monDimBtn_.setButtonText("DIM");
        monDimBtn_.setClickingTogglesState(true);
        monDimBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::amber);
        monDimBtn_.onClick = [this]() {
            engine_.mixer().monitorParams().dim.store(monDimBtn_.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(monDimBtn_);

        monMuteBtn_.setButtonText("MUTE");
        monMuteBtn_.setClickingTogglesState(true);
        monMuteBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::red);
        monMuteBtn_.setColour(juce::TextButton::textColourOnId, BroadcastPalette::textPrimary);
        monMuteBtn_.onClick = [this]() {
            engine_.mixer().monitorParams().mute.store(monMuteBtn_.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible(monMuteBtn_);

        monFader_.setSliderStyle(juce::Slider::LinearVertical);
        monFader_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        monFader_.setRange(-90.0, 12.0, 0.1);
        monFader_.setSkewFactorFromMidPoint(-12.0);
        monFader_.setDoubleClickReturnValue(true, 0.0);
        monFader_.setValue(0.0, juce::dontSendNotification);
        monFader_.setColour(juce::Slider::trackColourId, BroadcastPalette::cyan);
        monFader_.onValueChange = [this]() {
            const float db = static_cast<float>(monFader_.getValue());
            engine_.mixer().monitorParams().levelDb.store(
                db <= -89.5f ? -96.0f : db, std::memory_order_relaxed);
            monDbLabel_.setText(formatDb(db) + " dB", juce::dontSendNotification);
        };
        addAndMakeVisible(monFader_);

        monMeter_.setOnClipClicked([this]() { engine_.mixer().monitorMeter().clearClip(); });
        addAndMakeVisible(monMeter_);

        monDbLabel_.setText("+0.0 dB", juce::dontSendNotification);
        monDbLabel_.setFont(juce::Font(juce::FontOptions(11.0f)));
        monDbLabel_.setJustificationType(juce::Justification::centred);
        monDbLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
        addAndMakeVisible(monDbLabel_);
    }

    void tickMeters(bool tickInserts) {
        masterMeter_.updateFromSnapshot(engine_.mixer().masterMeter().consume());
        monMeter_.updateFromSnapshot(engine_.mixer().monitorMeter().consume());
        if (tickInserts) masterRackUi_.tickStatus();

        const bool soloOn = engine_.mixer().isAnySoloActive();
        const bool isAfl = engine_.mixer().monitorParams().soloMode.load(std::memory_order_relaxed) ==
                           static_cast<int>(daw::audio::SoloMode::AFL);
        soloBanner_.setText(soloOn ? (isAfl ? "AFL SOLO ACTIVE" : "PFL SOLO ACTIVE") : "CUE: NORMAL",
                            juce::dontSendNotification);
        soloBanner_.setColour(juce::Label::textColourId,
                              soloOn ? BroadcastPalette::amber : BroadcastPalette::textMuted);
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(BroadcastPalette::panelBg);
        g.setColour(BroadcastPalette::border);
        g.drawVerticalLine(0, 0.0f, static_cast<float>(getHeight()));
        g.drawVerticalLine(getWidth() / 2, 8.0f, static_cast<float>(getHeight() - 8));
    }

    void resized() override {
        auto area = getLocalBounds().reduced(8);
        auto left = area.removeFromLeft(area.getWidth() / 2).reduced(4, 0);
        auto right = area.reduced(4, 0);

        // Master PGM (left)
        masterTitle_.setBounds(left.removeFromTop(20));
        left.removeFromTop(4);
        masterRackUi_.setBounds(left.removeFromTop(92));
        left.removeFromTop(6);
        limiterBtn_.setBounds(left.removeFromTop(21));
        left.removeFromTop(4);
        auto mBtnRow = left.removeFromTop(21);
        masterMuteBtn_.setBounds(mBtnRow.removeFromLeft(mBtnRow.getWidth() / 2).reduced(1, 0));
        masterDimBtn_.setBounds(mBtnRow.reduced(1, 0));
        left.removeFromTop(8);
        masterDbLabel_.setBounds(left.removeFromBottom(16));
        left.removeFromBottom(3);
        masterMeter_.setBounds(left.removeFromRight(26));
        left.removeFromRight(6);
        masterFader_.setBounds(left);

        // Control Room / Monitor (right)
        monTitle_.setBounds(right.removeFromTop(20));
        soloBanner_.setBounds(right.removeFromTop(16));
        right.removeFromTop(4);
        monSourceBox_.setBounds(right.removeFromTop(22));
        right.removeFromTop(4);
        soloModeBtn_.setBounds(right.removeFromTop(22));
        right.removeFromTop(4);
        auto cBtnRow = right.removeFromTop(22);
        const int cw = cBtnRow.getWidth() / 3;
        monMonoBtn_.setBounds(cBtnRow.removeFromLeft(cw).reduced(1, 0));
        monDimBtn_.setBounds(cBtnRow.removeFromLeft(cw).reduced(1, 0));
        monMuteBtn_.setBounds(cBtnRow.reduced(1, 0));
        right.removeFromTop(8);
        monDbLabel_.setBounds(right.removeFromBottom(16));
        right.removeFromBottom(3);
        monMeter_.setBounds(right.removeFromRight(24));
        right.removeFromRight(6);
        monFader_.setBounds(right);
    }

private:
    daw::audio::AudioEngine& engine_;

    juce::Label masterTitle_;
    InsertRackStripComponent masterRackUi_;
    juce::TextButton masterMuteBtn_;
    juce::TextButton masterDimBtn_;
    juce::TextButton limiterBtn_;
    juce::Slider masterFader_;
    StereoMeterComponent masterMeter_;
    juce::Label masterDbLabel_;

    juce::Label monTitle_;
    juce::Label soloBanner_;
    juce::ComboBox monSourceBox_;
    juce::TextButton soloModeBtn_;
    juce::TextButton monMonoBtn_;
    juce::TextButton monDimBtn_;
    juce::TextButton monMuteBtn_;
    juce::Slider monFader_;
    StereoMeterComponent monMeter_;
    juce::Label monDbLabel_;
};

// ============================================================================
// MixerConsoleComponent (Supports up to 128 simultaneous channels with Console Banks)
// ============================================================================
MixerConsoleComponent::MixerConsoleComponent(daw::audio::AudioEngine& engine,
                                             daw::plugins::PluginWindowManager& windowManager)
    : engine_(engine), windowManager_(windowManager) {
    chCountLbl_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
    chCountLbl_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
    addAndMakeVisible(chCountLbl_);

    for (int cnt : {16, 32, 48, 64, 96, 128}) {
        chCountBox_.addItem(juce::String(cnt) + " ch", cnt);
    }
    chCountBox_.setSelectedId(engine_.mixer().activeInputCount(), juce::dontSendNotification);
    chCountBox_.onChange = [this]() {
        const int cnt = std::clamp(chCountBox_.getSelectedId(), 16, daw::audio::kMaxMixerInputs);
        engine_.mixer().setActiveInputCount(cnt);
        rebuildInputStripsIfNeeded();
    };
    addAndMakeVisible(chCountBox_);

    bankAllBtn_.onClick = [this]() { selectBank(-1); };
    addAndMakeVisible(bankAllBtn_);

    for (int b = 0; b < 8; ++b) {
        auto& btn = bankBtns_[static_cast<size_t>(b)];
        btn.setButtonText(juce::String(b * 16 + 1) + "-" + juce::String((b + 1) * 16));
        btn.onClick = [this, b]() { selectBank(b); };
        addAndMakeVisible(btn);
    }

    patchedOnlyToggle_.onClick = [this]() { layoutStrips(); };
    addAndMakeVisible(patchedOnlyToggle_);

    for (int g = 0; g < daw::audio::kNumSubgroups; ++g) {
        auto strip = std::make_unique<BusStripComponent>(engine_, windowManager_, true, g);
        stripsContainer_.addAndMakeVisible(*strip);
        subgroupStrips_.push_back(std::move(strip));
    }

    for (int a = 0; a < daw::audio::kNumAuxBuses; ++a) {
        auto strip = std::make_unique<BusStripComponent>(engine_, windowManager_, false, a);
        stripsContainer_.addAndMakeVisible(*strip);
        auxStrips_.push_back(std::move(strip));
    }

    stripsViewport_.setViewedComponent(&stripsContainer_, false);
    stripsViewport_.setScrollBarsShown(false, true);
    addAndMakeVisible(stripsViewport_);

    masterPanel_ = std::make_unique<MasterMonitorPanel>(engine_, windowManager_);
    addAndMakeVisible(*masterPanel_);

    rebuildInputStripsIfNeeded();
    selectBank(-1);
    startTimerHz(60);
}

MixerConsoleComponent::~MixerConsoleComponent() {
    stopTimer();
}

void MixerConsoleComponent::rebuildInputStripsIfNeeded() {
    const int nInputs = engine_.mixer().activeInputCount();
    if (nInputs == builtInputCount_) return;

    if (chCountBox_.getSelectedId() != nInputs) {
        chCountBox_.setSelectedId(nInputs, juce::dontSendNotification);
    }

    while (static_cast<int>(inputStrips_.size()) < nInputs) {
        const int idx = static_cast<int>(inputStrips_.size());
        auto strip = std::make_unique<InputStripComponent>(engine_, windowManager_, idx);
        stripsContainer_.addAndMakeVisible(*strip);
        inputStrips_.push_back(std::move(strip));
    }
    while (static_cast<int>(inputStrips_.size()) > nInputs) {
        stripsContainer_.removeChildComponent(inputStrips_.back().get());
        inputStrips_.pop_back();
    }

    builtInputCount_ = nInputs;
    for (int b = 0; b < 8; ++b) {
        bankBtns_[static_cast<size_t>(b)].setEnabled(b * 16 < nInputs);
    }
    if (selectedBank_ >= 0 && selectedBank_ * 16 >= nInputs) {
        selectedBank_ = 0;
    }
    selectBank(selectedBank_);
}

void MixerConsoleComponent::selectBank(int bankIndex) {
    selectedBank_ = bankIndex;
    auto styleBank = [bankIndex](juce::TextButton& btn, int id) {
        const bool on = (bankIndex == id);
        btn.setColour(juce::TextButton::buttonColourId, on ? BroadcastPalette::cyan : BroadcastPalette::stripHeader);
        btn.setColour(juce::TextButton::textColourOffId, on ? BroadcastPalette::bgDark : BroadcastPalette::textPrimary);
    };
    styleBank(bankAllBtn_, -1);
    for (int b = 0; b < 8; ++b) {
        styleBank(bankBtns_[static_cast<size_t>(b)], b);
    }
    layoutStrips();
    stripsViewport_.setViewPosition(0, 0);
}

void MixerConsoleComponent::layoutStrips() {
    constexpr int kInputW = 90;
    constexpr int kBusW = 84;
    constexpr int kGap = 10;

    const int h = std::max(510, stripsViewport_.getHeight() - 14);
    const bool patchedOnly = patchedOnlyToggle_.getToggleState();

    int x = 6;
    for (size_t i = 0; i < inputStrips_.size(); ++i) {
        const int ch = static_cast<int>(i);
        bool show = (selectedBank_ < 0) || (ch >= selectedBank_ * 16 && ch < (selectedBank_ + 1) * 16);
        if (show && patchedOnly) {
            show = (engine_.patchbay().getMixerInputPatch(ch).sourceType != daw::audio::InputSourceType::None);
        }
        inputStrips_[i]->setVisible(show);
        if (show) {
            inputStrips_[i]->setBounds(x, 4, kInputW, h - 8);
            x += kInputW;
        }
    }
    x += kGap;
    for (auto& s : subgroupStrips_) {
        s->setBounds(x, 4, kBusW, h - 8);
        x += kBusW;
    }
    x += kGap;
    for (auto& s : auxStrips_) {
        s->setBounds(x, 4, kBusW, h - 8);
        x += kBusW;
    }
    x += 6;
    stripsContainer_.setSize(x, h);
}

void MixerConsoleComponent::paint(juce::Graphics& g) {
    g.fillAll(BroadcastPalette::bgDark);
    auto topBar = getLocalBounds().withTrimmedRight(276).removeFromTop(30);
    g.setColour(BroadcastPalette::panelBg);
    g.fillRect(topBar);
    g.setColour(BroadcastPalette::border);
    g.drawHorizontalLine(topBar.getBottom() - 1, 0.0f, static_cast<float>(topBar.getRight()));
}

void MixerConsoleComponent::resized() {
    auto area = getLocalBounds();
    masterPanel_->setBounds(area.removeFromRight(276));

    auto topBar = area.removeFromTop(30).reduced(8, 4);
    chCountLbl_.setBounds(topBar.removeFromLeft(72));
    chCountBox_.setBounds(topBar.removeFromLeft(76));
    topBar.removeFromLeft(10);
    bankAllBtn_.setBounds(topBar.removeFromLeft(44));
    topBar.removeFromLeft(4);
    for (int b = 0; b < 8; ++b) {
        bankBtns_[static_cast<size_t>(b)].setBounds(topBar.removeFromLeft(54));
        topBar.removeFromLeft(3);
    }
    topBar.removeFromLeft(8);
    patchedOnlyToggle_.setBounds(topBar.removeFromLeft(112));

    stripsViewport_.setBounds(area);
    layoutStrips();
}

void MixerConsoleComponent::timerCallback() {
    if (!isShowing()) return;
    if (engine_.mixer().activeInputCount() != builtInputCount_) {
        rebuildInputStripsIfNeeded();
    }

    static int tickCount = 0;
    const bool tickInserts = ((++tickCount % 6) == 0);  // 10 Hz for insert labels/names, 60 Hz for visible meters
    const auto viewArea = stripsViewport_.getViewArea();

    for (auto& s : inputStrips_) {
        if (s->isVisible() && s->getBounds().intersects(viewArea)) {
            s->tickMeterAndStates(tickInserts);
        }
    }
    for (auto& s : subgroupStrips_) {
        if (s->getBounds().intersects(viewArea)) s->tickMeterAndStates(tickInserts);
    }
    for (auto& s : auxStrips_) {
        if (s->getBounds().intersects(viewArea)) s->tickMeterAndStates(tickInserts);
    }
    masterPanel_->tickMeters(tickInserts);
}

}  // namespace daw::ui
