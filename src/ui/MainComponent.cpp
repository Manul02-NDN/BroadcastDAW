#include "ui/MainComponent.h"

#include <cstdio>

#include "project/ProjectSession.h"
#include "ui/BroadcastPanelComponent.h"
#include "ui/CrossLinkPanelComponent.h"
#include "ui/IoPatchbayComponent.h"
#include "ui/MidiControlPanelComponent.h"
#include "ui/MixerConsoleComponent.h"
#include "ui/MultitrackPanelComponent.h"
#include "ui/PluginBrowserComponent.h"

namespace daw::ui {

MainComponent::MainComponent() {
    setLookAndFeel(&lookAndFeel_);

    // Start hardware CoreAudio (48 kHz / 128 samples broadcast default; auto-falls back to AoIP-Only)
    engine_.initializeHardware(48000.0, 128);

    titleLabel_.setText("BROADCAST DAW", juce::dontSendNotification);
    titleLabel_.setFont(juce::Font(juce::FontOptions(15.5f, juce::Font::bold)));
    titleLabel_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
    addAndMakeVisible(titleLabel_);

    auto setupTabBtn = [this](juce::TextButton& btn, int idx) {
        btn.setClickingTogglesState(false);
        btn.onClick = [this, idx]() { switchTab(idx); };
        addAndMakeVisible(btn);
    };
    setupTabBtn(mixerTabBtn_, 0);
    setupTabBtn(ioTabBtn_, 1);
    setupTabBtn(crossLinkTabBtn_, 2);
    setupTabBtn(pluginsTabBtn_, 3);
    setupTabBtn(recorderTabBtn_, 4);
    setupTabBtn(midiTabBtn_, 5);
    setupTabBtn(broadcastTabBtn_, 6);

    saveProjectBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::stripHeader);
    saveProjectBtn_.onClick = [this]() { saveProjectAsync(); };
    addAndMakeVisible(saveProjectBtn_);

    loadProjectBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::stripHeader);
    loadProjectBtn_.onClick = [this]() { loadProjectAsync(); };
    addAndMakeVisible(loadProjectBtn_);

    engineTelemetryLabel_.setFont(juce::Font(juce::FontOptions(11.5f)));
    engineTelemetryLabel_.setJustificationType(juce::Justification::centredRight);
    engineTelemetryLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
    addAndMakeVisible(engineTelemetryLabel_);

    crossLinkBadgeLabel_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
    crossLinkBadgeLabel_.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(crossLinkBadgeLabel_);

    quickRecBtn_.onClick = [this]() {
        if (engine_.recorder().isRecording()) {
            engine_.recorder().stopRecording();
        } else {
            daw::recorder::RecordingSessionConfig cfg;
            cfg.baseDirectory = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                                    .getChildFile("BroadcastDAW_Recordings")
                                    .getFullPathName()
                                    .toStdString();
            cfg.sessionName = "QuickBroadcast";
            const auto snap = engine_.telemetry().snapshot();
            cfg.sampleRate = static_cast<uint32_t>(snap.sampleRate > 0.0 ? snap.sampleRate : 48000.0);
            engine_.recorder().startRecording(cfg);
        }
    };
    engine_.midi().onTransportRecordToggle = [this]() {
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<MainComponent>(this)]() {
            if (safe && safe->quickRecBtn_.onClick) safe->quickRecBtn_.onClick();
        });
    };
    addAndMakeVisible(quickRecBtn_);

    quickMarkerBtn_.setEnabled(false);
    quickMarkerBtn_.onClick = [this]() { engine_.recorder().dropMarker(""); };
    addAndMakeVisible(quickMarkerBtn_);

    lowLatencyBtn_.setClickingTogglesState(true);
    lowLatencyBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::amber);
    lowLatencyBtn_.onClick = [this]() {
        engine_.mixer().setLowLatencyMode(lowLatencyBtn_.getToggleState());
    };
    addAndMakeVisible(lowLatencyBtn_);

    clearSoloBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::stripHeader);
    clearSoloBtn_.onClick = [this]() { engine_.mixer().clearAllSolos(); };
    addAndMakeVisible(clearSoloBtn_);

    clearClipBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::stripHeader);
    clearClipBtn_.onClick = [this]() {
        engine_.mixer().clearAllClips();
        engine_.telemetry().resetCounters();
    };
    addAndMakeVisible(clearClipBtn_);

    mixerView_ = std::make_unique<MixerConsoleComponent>(engine_, pluginWindowManager_);
    ioView_ = std::make_unique<IoPatchbayComponent>(engine_);
    crossLinkView_ = std::make_unique<CrossLinkPanelComponent>(engine_);
    pluginsView_ = std::make_unique<PluginBrowserComponent>(engine_, pluginWindowManager_);
    recorderView_ = std::make_unique<MultitrackPanelComponent>(engine_);
    midiView_ = std::make_unique<MidiControlPanelComponent>(engine_);
    broadcastView_ = std::make_unique<BroadcastPanelComponent>(engine_, sceneManager_);

    addChildComponent(*mixerView_);
    addChildComponent(*ioView_);
    addChildComponent(*crossLinkView_);
    addChildComponent(*pluginsView_);
    addChildComponent(*recorderView_);
    addChildComponent(*midiView_);
    addChildComponent(*broadcastView_);

    engine_.crossLink().setControlSyncCallback(
        [safe = juce::Component::SafePointer<MainComponent>(this)](const CL_ControlSyncState& st) {
            juce::MessageManager::callAsync([safe, st]() {
                if (safe && safe->broadcastView_) {
                    safe->broadcastView_->notifyRemoteControlSync(st);
                }
            });
        });

    switchTab(0);
    setSize(1480, 860);
    startTimerHz(15);
}

MainComponent::~MainComponent() {
    stopTimer();
    engine_.crossLink().setControlSyncCallback(nullptr);
    pluginWindowManager_.closeAllWindows();
    mixerView_.reset();
    ioView_.reset();
    crossLinkView_.reset();
    pluginsView_.reset();
    recorderView_.reset();
    midiView_.reset();
    broadcastView_.reset();
    engine_.shutdown();
    setLookAndFeel(nullptr);
}

void MainComponent::saveProjectAsync() {
    projectChooser_ = std::make_unique<juce::FileChooser>(
        "Save BroadcastDAW Project",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("session.bdaw.json"),
        "*.bdaw.json;*.json");
    juce::Component::SafePointer<MainComponent> safe(this);
    projectChooser_->launchAsync(
        juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [safe](const juce::FileChooser& fc) {
            if (!safe) return;
            auto f = fc.getResult();
            if (f == juce::File()) return;
            std::string err;
            daw::project::ProjectSession::saveToFile(
                f.getFullPathName().toStdString(), safe->engine_, safe->sceneManager_, &err);
        });
}

void MainComponent::loadProjectAsync() {
    projectChooser_ = std::make_unique<juce::FileChooser>(
        "Load BroadcastDAW Project",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.bdaw.json;*.json");
    juce::Component::SafePointer<MainComponent> safe(this);
    projectChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe](const juce::FileChooser& fc) {
            if (!safe) return;
            auto f = fc.getResult();
            if (!f.existsAsFile()) return;
            safe->pluginWindowManager_.closeAllWindows();
            std::string err;
            if (daw::project::ProjectSession::loadFromFile(
                    f.getFullPathName().toStdString(), safe->engine_, safe->sceneManager_, &err)) {
                safe->ioView_->refreshFromEngine();
                safe->recorderView_->refreshTrackRows();
                safe->midiView_->refreshDevicesAndMappings();
                safe->broadcastView_->refreshFromEngine();
            }
        });
}

void MainComponent::switchTab(int index) {
    activeTab_ = index;
    mixerView_->setVisible(index == 0);
    ioView_->setVisible(index == 1);
    crossLinkView_->setVisible(index == 2);
    pluginsView_->setVisible(index == 3);
    recorderView_->setVisible(index == 4);
    midiView_->setVisible(index == 5);
    broadcastView_->setVisible(index == 6);

    auto styleBtn = [index](juce::TextButton& b, int id) {
        const bool on = (index == id);
        b.setColour(juce::TextButton::buttonColourId,
                    on ? BroadcastPalette::cyan : BroadcastPalette::stripHeader);
        b.setColour(juce::TextButton::textColourOffId,
                    on ? BroadcastPalette::bgDark : BroadcastPalette::textPrimary);
    };
    styleBtn(mixerTabBtn_, 0);
    styleBtn(ioTabBtn_, 1);
    styleBtn(crossLinkTabBtn_, 2);
    styleBtn(pluginsTabBtn_, 3);
    styleBtn(recorderTabBtn_, 4);
    styleBtn(midiTabBtn_, 5);
    styleBtn(broadcastTabBtn_, 6);

    if (index == 1) ioView_->refreshFromEngine();
    if (index == 2) crossLinkView_->refreshInterfaces();
    if (index == 3) pluginsView_->refreshCatalog();
    if (index == 4) recorderView_->refreshTrackRows();
    if (index == 5) midiView_->refreshDevicesAndMappings();
    if (index == 6) broadcastView_->refreshFromEngine();
    resized();
}

void MainComponent::paint(juce::Graphics& g) {
    g.fillAll(BroadcastPalette::bgDark);

    auto topBar = getLocalBounds().removeFromTop(48);
    g.setColour(BroadcastPalette::panelBg);
    g.fillRect(topBar);
    g.setColour(BroadcastPalette::border);
    g.drawHorizontalLine(topBar.getBottom() - 1, 0.0f, static_cast<float>(getWidth()));
}

void MainComponent::resized() {
    auto area = getLocalBounds();
    auto top = area.removeFromTop(48).reduced(10, 8);

    titleLabel_.setBounds(top.removeFromLeft(122));
    top.removeFromLeft(4);
    mixerTabBtn_.setBounds(top.removeFromLeft(58));
    top.removeFromLeft(3);
    ioTabBtn_.setBounds(top.removeFromLeft(72));
    top.removeFromLeft(3);
    crossLinkTabBtn_.setBounds(top.removeFromLeft(72));
    top.removeFromLeft(3);
    pluginsTabBtn_.setBounds(top.removeFromLeft(62));
    top.removeFromLeft(3);
    recorderTabBtn_.setBounds(top.removeFromLeft(68));
    top.removeFromLeft(3);
    midiTabBtn_.setBounds(top.removeFromLeft(50));
    top.removeFromLeft(3);
    broadcastTabBtn_.setBounds(top.removeFromLeft(74));

    clearClipBtn_.setBounds(top.removeFromRight(46));
    top.removeFromRight(3);
    clearSoloBtn_.setBounds(top.removeFromRight(48));
    top.removeFromRight(3);
    lowLatencyBtn_.setBounds(top.removeFromRight(62));
    top.removeFromRight(4);
    loadProjectBtn_.setBounds(top.removeFromRight(44));
    top.removeFromRight(3);
    saveProjectBtn_.setBounds(top.removeFromRight(44));
    top.removeFromRight(4);
    quickMarkerBtn_.setBounds(top.removeFromRight(44));
    top.removeFromRight(3);
    quickRecBtn_.setBounds(top.removeFromRight(64));
    top.removeFromRight(4);
    crossLinkBadgeLabel_.setBounds(top.removeFromRight(116));
    top.removeFromRight(4);
    engineTelemetryLabel_.setBounds(top);

    mixerView_->setBounds(area);
    ioView_->setBounds(area);
    crossLinkView_->setBounds(area);
    pluginsView_->setBounds(area);
    recorderView_->setBounds(area);
    midiView_->setBounds(area);
    broadcastView_->setBounds(area);
}

void MainComponent::timerCallback() {
    // Reclaim any plugin instances safely removed from RT Insert Racks & pump MIDI feedback
    engine_.mixer().reclaimRetiredPlugins(false);
    engine_.midi().sendFeedbackTick();

    // Periodic 60-second crash-safe project autosave (900 ticks @ 15 Hz)
    if (++autosaveTickCounter_ >= 900) {
        autosaveTickCounter_ = 0;
        daw::project::ProjectSession::saveToFile(
            daw::project::ProjectSession::autosaveFilePath(), engine_, sceneManager_);
    }

    const auto t = engine_.telemetry().snapshot();
    const auto lufs = engine_.mixer().masterLoudnessMeter().snapshot();
    char buf[300];
    std::snprintf(buf, sizeof(buf),
                  "%s %.0fk/%d | %.1fms | PDC %.1f | I:%.1f LUFS TP:%.1f | CPU %.0f%% XR %llu",
                  t.aoipOnlyMode ? "AoIP" : "CA",
                  t.sampleRate * 0.001,
                  t.bufferSize,
                  t.roundTripLatencyMs,
                  t.pdcLatencyMs,
                  lufs.integratedLufs,
                  lufs.truePeakDbtp,
                  t.cpuLoadPercent,
                  static_cast<unsigned long long>(t.xruns));
    engineTelemetryLabel_.setText(buf, juce::dontSendNotification);

    const bool llOn = engine_.mixer().isLowLatencyMode();
    if (lowLatencyBtn_.getToggleState() != llOn) {
        lowLatencyBtn_.setToggleState(llOn, juce::dontSendNotification);
    }

    const auto recTel = engine_.recorder().recorderTelemetry();
    quickMarkerBtn_.setEnabled(recTel.recording);
    if (recTel.recording) {
        const int sec = static_cast<int>(recTel.elapsedSeconds);
        char rbuf[24];
        std::snprintf(rbuf, sizeof(rbuf), "REC %02d:%02d", sec / 60, sec % 60);
        quickRecBtn_.setButtonText(rbuf);
        quickRecBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::red);
        quickRecBtn_.setColour(juce::TextButton::textColourOffId, BroadcastPalette::textPrimary);
    } else {
        quickRecBtn_.setButtonText("REC");
        quickRecBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::stripHeader);
        quickRecBtn_.setColour(juce::TextButton::textColourOffId, BroadcastPalette::red.brighter(0.2f));
    }

    const bool soloOn = engine_.mixer().isAnySoloActive();
    clearSoloBtn_.setColour(juce::TextButton::buttonColourId,
                            soloOn ? BroadcastPalette::amber : BroadcastPalette::stripHeader);
    clearSoloBtn_.setColour(juce::TextButton::textColourOffId,
                            soloOn ? BroadcastPalette::bgDark : BroadcastPalette::textPrimary);

    const auto cl = engine_.crossLink().stats();
    if (cl.rxRunning || cl.txRunning) {
        juce::String text = "CrossLink ";
        if (cl.rxRunning) text += "RX ";
        if (cl.txRunning) text += "TX ";
        if (cl.rxRunning) text += cl.clockSynced ? "[LOCK]" : "[WAIT]";
        crossLinkBadgeLabel_.setText(text, juce::dontSendNotification);
        crossLinkBadgeLabel_.setColour(juce::Label::textColourId,
                                       (cl.clockSynced || cl.txRunning) ? BroadcastPalette::green
                                                                        : BroadcastPalette::amber);
    } else {
        crossLinkBadgeLabel_.setText("CrossLink: IDLE", juce::dontSendNotification);
        crossLinkBadgeLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
    }
}

}  // namespace daw::ui
