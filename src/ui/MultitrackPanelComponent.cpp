#include "ui/MultitrackPanelComponent.h"

#include <cstdio>

#include "ui/BroadcastLookAndFeel.h"

namespace daw::ui {

namespace {

juce::String formatTimecode(double seconds) {
    if (seconds < 0.0) seconds = 0.0;
    const int totalTenths = static_cast<int>(seconds * 10.0);
    const int tenths = totalTenths % 10;
    const int totalSec = totalTenths / 10;
    const int secs = totalSec % 60;
    const int mins = (totalSec / 60) % 60;
    const int hrs = totalSec / 3600;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%d", hrs, mins, secs, tenths);
    return buf;
}

}  // namespace

class MultitrackPanelComponent::TrackConfigRow final : public juce::Component {
public:
    TrackConfigRow(daw::audio::AudioEngine& engine, int trackIndex, bool isInputChannel)
        : engine_(engine), trackIdx_(trackIndex), isInput_(isInputChannel) {
        armBtn_.setButtonText("REC");
        armBtn_.setClickingTogglesState(true);
        armBtn_.setColour(juce::TextButton::buttonOnColourId, BroadcastPalette::red);
        armBtn_.setColour(juce::TextButton::textColourOnId, BroadcastPalette::textPrimary);
        armBtn_.onClick = [this]() {
            engine_.recorder().setTrackArmed(trackIdx_, armBtn_.getToggleState());
        };
        addAndMakeVisible(armBtn_);

        nameLabel_.setText(engine_.recorder().trackName(trackIdx_), juce::dontSendNotification);
        nameLabel_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        addAndMakeVisible(nameLabel_);

        tapBox_.addItem("Pre-FX (Raw)", 1);
        tapBox_.addItem("Post-FX / Pre-Fader", 2);
        tapBox_.addItem("Post-Fader", 3);
        tapBox_.setEnabled(isInput_);
        tapBox_.onChange = [this]() {
            if (isInput_) {
                engine_.recorder().setTrackTapPoint(
                    trackIdx_, static_cast<daw::recorder::RecordTapPoint>(std::max(0, tapBox_.getSelectedId() - 1)));
            }
        };
        addAndMakeVisible(tapBox_);

        stereoToggle_.setButtonText("Stereo");
        stereoToggle_.setEnabled(isInput_);
        stereoToggle_.onClick = [this]() {
            if (isInput_) {
                engine_.recorder().setTrackStereo(trackIdx_, stereoToggle_.getToggleState());
            }
        };
        addAndMakeVisible(stereoToggle_);

        vsToggle_.setButtonText("VS Playback");
        vsToggle_.setVisible(isInput_);
        vsToggle_.onClick = [this]() {
            if (isInput_) {
                engine_.recorder().setInputVirtualSoundcheckEnabled(trackIdx_, vsToggle_.getToggleState());
            }
        };
        addAndMakeVisible(vsToggle_);

        syncFromEngine();
    }

    void syncFromEngine() {
        const auto& rec = engine_.recorder();
        nameLabel_.setText(rec.trackName(trackIdx_), juce::dontSendNotification);
        armBtn_.setToggleState(rec.isTrackArmed(trackIdx_), juce::dontSendNotification);
        tapBox_.setSelectedId(static_cast<int>(rec.trackTapPoint(trackIdx_)) + 1, juce::dontSendNotification);
        stereoToggle_.setToggleState(rec.isTrackStereo(trackIdx_), juce::dontSendNotification);
        if (isInput_) {
            vsToggle_.setToggleState(rec.isInputVirtualSoundcheckEnabled(trackIdx_), juce::dontSendNotification);
        }
        const bool lockDuringRec = rec.isRecording();
        armBtn_.setEnabled(!lockDuringRec);
        stereoToggle_.setEnabled(isInput_ && !lockDuringRec);
    }

    void resized() override {
        auto r = getLocalBounds().reduced(4, 2);
        armBtn_.setBounds(r.removeFromLeft(54));
        r.removeFromLeft(8);
        nameLabel_.setBounds(r.removeFromLeft(160));
        r.removeFromLeft(8);
        tapBox_.setBounds(r.removeFromLeft(165));
        r.removeFromLeft(10);
        stereoToggle_.setBounds(r.removeFromLeft(78));
        r.removeFromLeft(10);
        if (isInput_) {
            vsToggle_.setBounds(r.removeFromLeft(115));
        }
    }

private:
    daw::audio::AudioEngine& engine_;
    int trackIdx_ = 0;
    bool isInput_ = false;

    juce::TextButton armBtn_;
    juce::Label nameLabel_;
    juce::ComboBox tapBox_;
    juce::ToggleButton stereoToggle_;
    juce::ToggleButton vsToggle_;
};

MultitrackPanelComponent::MultitrackPanelComponent(daw::audio::AudioEngine& engine) : engine_(engine) {
    recCardTitle_.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
    recCardTitle_.setColour(juce::Label::textColourId, BroadcastPalette::red.brighter(0.15f));
    addAndMakeVisible(recCardTitle_);

    addAndMakeVisible(sessionNameLabel_);
    sessionNameEdit_.setText("LiveBroadcast", false);
    addAndMakeVisible(sessionNameEdit_);

    addAndMakeVisible(folderLabel_);
    const auto defaultDir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                                .getChildFile("BroadcastDAW_Recordings");
    folderEdit_.setText(defaultDir.getFullPathName(), false);
    addAndMakeVisible(folderEdit_);

    browseFolderBtn_.onClick = [this]() { browseRecordingFolderAsync(); };
    addAndMakeVisible(browseFolderBtn_);

    addAndMakeVisible(formatLabel_);
    bitDepthBox_.addItem("32-bit IEEE Float (Non-Clipping)", 32);
    bitDepthBox_.addItem("24-bit PCM (Standard BWF)", 24);
    bitDepthBox_.setSelectedId(32, juce::dontSendNotification);
    addAndMakeVisible(bitDepthBox_);

    addAndMakeVisible(flushLabel_);
    flushBox_.addItem("Every 2 sec", 2000);
    flushBox_.addItem("Every 5 sec (Default)", 5000);
    flushBox_.addItem("Every 10 sec", 10000);
    flushBox_.setSelectedId(5000, juce::dontSendNotification);
    addAndMakeVisible(flushBox_);

    armAllInputsBtn_.onClick = [this]() {
        engine_.recorder().armAllInputs(engine_.mixer().activeInputCount(), true);
        refreshTrackRows();
    };
    armMasterBtn_.onClick = [this]() {
        engine_.recorder().setTrackArmed(daw::recorder::kRecTrackMasterIndex, true);
        refreshTrackRows();
    };
    disarmAllBtn_.onClick = [this]() {
        for (int i = 0; i < daw::recorder::kMaxRecordTracks; ++i) engine_.recorder().setTrackArmed(i, false);
        refreshTrackRows();
    };
    addAndMakeVisible(armAllInputsBtn_);
    addAndMakeVisible(armMasterBtn_);
    addAndMakeVisible(disarmAllBtn_);

    recStartStopBtn_.setColour(juce::TextButton::buttonColourId, BroadcastPalette::red);
    recStartStopBtn_.setColour(juce::TextButton::textColourOffId, BroadcastPalette::textPrimary);
    recStartStopBtn_.onClick = [this]() { toggleRecording(); };
    addAndMakeVisible(recStartStopBtn_);

    markerLabelEdit_.setTextToShowWhenEmpty("Cue Marker label (e.g. Song 1 / Interview)...", BroadcastPalette::textMuted);
    addAndMakeVisible(markerLabelEdit_);

    dropMarkerBtn_.onClick = [this]() {
        engine_.recorder().dropMarker(markerLabelEdit_.getText().trim().toStdString());
        markerLabelEdit_.clear();
    };
    addAndMakeVisible(dropMarkerBtn_);

    recTelemetryLabel_.setFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));
    recTelemetryLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textPrimary);
    addAndMakeVisible(recTelemetryLabel_);

    diskTelemetryLabel_.setFont(juce::Font(juce::FontOptions(11.5f)));
    diskTelemetryLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
    addAndMakeVisible(diskTelemetryLabel_);

    // ---- Virtual Soundcheck Card ----
    vsCardTitle_.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
    vsCardTitle_.setColour(juce::Label::textColourId, BroadcastPalette::cyan);
    addAndMakeVisible(vsCardTitle_);

    vsEnableToggle_.onClick = [this]() {
        engine_.recorder().setVirtualSoundcheckEnabled(vsEnableToggle_.getToggleState());
    };
    addAndMakeVisible(vsEnableToggle_);

    loadLastBtn_.onClick = [this]() {
        const auto lastDir = engine_.recorder().lastRecordedSessionDir();
        if (lastDir.empty()) {
            vsStatusLabel_.setText("No session recorded yet in this run — use Open Session Folder.",
                                   juce::dontSendNotification);
            return;
        }
        std::string err;
        if (engine_.recorder().loadVirtualSoundcheckSession(lastDir, &err)) {
            vsStatusLabel_.setText("Loaded session: " + juce::File(lastDir).getFileName(),
                                   juce::dontSendNotification);
        } else {
            vsStatusLabel_.setText("Load failed: " + juce::String(err), juce::dontSendNotification);
        }
    };
    addAndMakeVisible(loadLastBtn_);

    openSessionBtn_.onClick = [this]() { openVirtualSoundcheckSessionAsync(); };
    addAndMakeVisible(openSessionBtn_);

    vsPlayBtn_.onClick = [this]() {
        if (engine_.recorder().virtualSoundcheckStatus().playing) {
            engine_.recorder().pauseVirtualSoundcheck();
        } else {
            engine_.recorder().setVirtualSoundcheckEnabled(true);
            vsEnableToggle_.setToggleState(true, juce::dontSendNotification);
            engine_.recorder().playVirtualSoundcheck();
        }
    };
    addAndMakeVisible(vsPlayBtn_);

    vsStopBtn_.onClick = [this]() { engine_.recorder().stopVirtualSoundcheck(); };
    addAndMakeVisible(vsStopBtn_);

    vsLoopToggle_.setToggleState(true, juce::dontSendNotification);
    vsLoopToggle_.onClick = [this]() {
        engine_.recorder().setVirtualSoundcheckLooping(vsLoopToggle_.getToggleState());
    };
    addAndMakeVisible(vsLoopToggle_);

    prevMarkerBtn_.onClick = [this]() { engine_.recorder().jumpToPreviousMarker(); };
    nextMarkerBtn_.onClick = [this]() { engine_.recorder().jumpToNextMarker(); };
    addAndMakeVisible(prevMarkerBtn_);
    addAndMakeVisible(nextMarkerBtn_);

    vsTimelineSlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    vsTimelineSlider_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    vsTimelineSlider_.setRange(0.0, 1.0, 0.0001);
    vsTimelineSlider_.onDragStart = [this]() { draggingTimeline_ = true; };
    vsTimelineSlider_.onDragEnd = [this]() {
        draggingTimeline_ = false;
        const auto st = engine_.recorder().virtualSoundcheckStatus();
        if (st.totalFrames > 0) {
            const uint64_t target = static_cast<uint64_t>(vsTimelineSlider_.getValue() *
                                                          static_cast<double>(st.totalFrames));
            engine_.recorder().seekVirtualSoundcheck(target);
        }
    };
    addAndMakeVisible(vsTimelineSlider_);

    vsTimeLabel_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    vsTimeLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(vsTimeLabel_);

    vsStatusLabel_.setFont(juce::Font(juce::FontOptions(11.5f)));
    vsStatusLabel_.setColour(juce::Label::textColourId, BroadcastPalette::textMuted);
    addAndMakeVisible(vsStatusLabel_);

    // ---- Track Matrix ----
    tracksHeader_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    tracksHeader_.setColour(juce::Label::textColourId, BroadcastPalette::textPrimary);
    addAndMakeVisible(tracksHeader_);

    tracksViewport_.setViewedComponent(&tracksContainer_, false);
    addAndMakeVisible(tracksViewport_);

    rebuildTrackRows();
    startTimerHz(12);
}

MultitrackPanelComponent::~MultitrackPanelComponent() {
    stopTimer();
}

void MultitrackPanelComponent::rebuildTrackRows() {
    trackRows_.clear();
    const int nInputs = engine_.mixer().activeInputCount();
    for (int i = 0; i < nInputs; ++i) {
        auto row = std::make_unique<TrackConfigRow>(engine_, daw::recorder::kRecTrackInputBase + i, true);
        tracksContainer_.addAndMakeVisible(*row);
        trackRows_.push_back(std::move(row));
    }
    for (int g = 0; g < daw::audio::kNumSubgroups; ++g) {
        auto row = std::make_unique<TrackConfigRow>(engine_, daw::recorder::kRecTrackSubgroupBase + g, false);
        tracksContainer_.addAndMakeVisible(*row);
        trackRows_.push_back(std::move(row));
    }
    for (int a = 0; a < daw::audio::kNumAuxBuses; ++a) {
        auto row = std::make_unique<TrackConfigRow>(engine_, daw::recorder::kRecTrackAuxBase + a, false);
        tracksContainer_.addAndMakeVisible(*row);
        trackRows_.push_back(std::move(row));
    }
    {
        auto row = std::make_unique<TrackConfigRow>(engine_, daw::recorder::kRecTrackMasterIndex, false);
        tracksContainer_.addAndMakeVisible(*row);
        trackRows_.push_back(std::move(row));
    }
}

void MultitrackPanelComponent::refreshTrackRows() {
    const size_t expectedRows = static_cast<size_t>(engine_.mixer().activeInputCount() +
                                                    daw::audio::kNumSubgroups + daw::audio::kNumAuxBuses + 1);
    if (trackRows_.size() != expectedRows) {
        rebuildTrackRows();
        resized();
    }
    for (auto& r : trackRows_) r->syncFromEngine();
}

void MultitrackPanelComponent::toggleRecording() {
    if (engine_.recorder().isRecording()) {
        engine_.recorder().stopRecording();
        refreshTrackRows();
        return;
    }

    daw::recorder::RecordingSessionConfig cfg;
    cfg.baseDirectory = folderEdit_.getText().trim().toStdString();
    cfg.sessionName = sessionNameEdit_.getText().trim().toStdString();
    const auto snap = engine_.telemetry().snapshot();
    cfg.sampleRate = static_cast<uint32_t>(snap.sampleRate > 0.0 ? snap.sampleRate : 48000.0);
    cfg.bitDepth = (bitDepthBox_.getSelectedId() == 24)
                       ? daw::recorder::RecordBitDepth::Pcm24
                       : daw::recorder::RecordBitDepth::Float32;
    cfg.headerFlushIntervalMs = static_cast<uint32_t>(std::max(1000, flushBox_.getSelectedId()));

    // Sync Mono/Stereo status for input channels from Patchbay if desired
    std::string err;
    if (!engine_.recorder().startRecording(cfg, &err)) {
        diskTelemetryLabel_.setText("Recording Error: " + juce::String(err), juce::dontSendNotification);
    }
    refreshTrackRows();
}

void MultitrackPanelComponent::browseRecordingFolderAsync() {
    activeChooser_ = std::make_unique<juce::FileChooser>(
        "Select Multitrack Recording Base Directory",
        juce::File(folderEdit_.getText()));
    juce::Component::SafePointer<MultitrackPanelComponent> safe(this);
    activeChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                [safe](const juce::FileChooser& fc) {
                                    if (!safe) return;
                                    const auto dir = fc.getResult();
                                    if (dir.isDirectory()) {
                                        safe->folderEdit_.setText(dir.getFullPathName(), false);
                                    }
                                });
}

void MultitrackPanelComponent::openVirtualSoundcheckSessionAsync() {
    activeChooser_ = std::make_unique<juce::FileChooser>(
        "Select Recorded Multitrack Session Folder",
        juce::File(folderEdit_.getText()));
    juce::Component::SafePointer<MultitrackPanelComponent> safe(this);
    activeChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                [safe](const juce::FileChooser& fc) {
                                    if (!safe) return;
                                    const auto dir = fc.getResult();
                                    if (!dir.isDirectory()) return;
                                    std::string err;
                                    if (safe->engine_.recorder().loadVirtualSoundcheckSession(
                                            dir.getFullPathName().toStdString(), &err)) {
                                        safe->vsStatusLabel_.setText("Loaded: " + dir.getFileName(),
                                                                     juce::dontSendNotification);
                                    } else {
                                        safe->vsStatusLabel_.setText("Error: " + juce::String(err),
                                                                     juce::dontSendNotification);
                                    }
                                });
}

void MultitrackPanelComponent::timerCallback() {
    if (!isShowing()) return;

    const auto rt = engine_.recorder().recorderTelemetry();
    recStartStopBtn_.setButtonText(rt.recording ? "STOP RECORDING" : "START RECORDING");
    recStartStopBtn_.setColour(juce::TextButton::buttonColourId,
                               rt.recording ? BroadcastPalette::amber : BroadcastPalette::red);
    recStartStopBtn_.setColour(juce::TextButton::textColourOffId,
                               rt.recording ? BroadcastPalette::bgDark : BroadcastPalette::textPrimary);
    dropMarkerBtn_.setEnabled(rt.recording);

    const auto mkrs = engine_.recorder().markers();
    recTelemetryLabel_.setText(
        (rt.recording ? "REC  " : "IDLE  ") + formatTimecode(rt.elapsedSeconds) +
            "   |   Armed: " + juce::String(rt.armedTrackCount) + " trk" +
            "   |   Markers: " + juce::String(mkrs.size()),
        juce::dontSendNotification);
    recTelemetryLabel_.setColour(juce::Label::textColourId,
                                 rt.recording ? BroadcastPalette::red.brighter(0.2f)
                                              : BroadcastPalette::textPrimary);

    char diskBuf[220];
    std::snprintf(diskBuf, sizeof(diskBuf),
                  "Disk Ring Peak: %.1f%%  |  Overruns: %llu  |  Header Syncs: %llu  |  Free: %.1f GB (~%.0f min)",
                  rt.maxRingUsagePercent,
                  static_cast<unsigned long long>(rt.ringOverruns),
                  static_cast<unsigned long long>(rt.headerFlushes),
                  rt.freeDiskSpaceGb,
                  rt.estimatedRemainingMinutes);
    diskTelemetryLabel_.setText(diskBuf, juce::dontSendNotification);

    const auto vs = engine_.recorder().virtualSoundcheckStatus();
    vsEnableToggle_.setToggleState(vs.enabled, juce::dontSendNotification);
    vsPlayBtn_.setButtonText(vs.playing ? "PAUSE" : "PLAY");
    vsPlayBtn_.setColour(juce::TextButton::buttonColourId,
                         vs.playing ? BroadcastPalette::green : BroadcastPalette::stripHeader);
    vsPlayBtn_.setColour(juce::TextButton::textColourOffId,
                         vs.playing ? BroadcastPalette::bgDark : BroadcastPalette::textPrimary);

    const double sr = vs.sampleRate > 0 ? static_cast<double>(vs.sampleRate) : 48000.0;
    const double posSec = static_cast<double>(vs.positionFrames) / sr;
    const double totSec = static_cast<double>(vs.totalFrames) / sr;
    vsTimeLabel_.setText(formatTimecode(posSec) + " / " + formatTimecode(totSec), juce::dontSendNotification);

    if (!draggingTimeline_ && vs.totalFrames > 0) {
        vsTimelineSlider_.setValue(static_cast<double>(vs.positionFrames) / static_cast<double>(vs.totalFrames),
                                   juce::dontSendNotification);
    }

    if (vs.loadedTracks > 0) {
        vsStatusLabel_.setText("Loaded " + juce::String(vs.loadedTracks) + " track(s) from " +
                                   juce::File(vs.loadedSessionDir).getFileName() +
                                   "  |  Underruns: " + juce::String(static_cast<int64_t>(vs.playbackUnderruns)),
                               juce::dontSendNotification);
    }
}

void MultitrackPanelComponent::paint(juce::Graphics& g) {
    g.fillAll(BroadcastPalette::bgDark);
    auto area = getLocalBounds().reduced(10);
    auto topRow = area.removeFromTop(210);
    auto leftCard = topRow.removeFromLeft(topRow.getWidth() / 2 - 5).toFloat();
    topRow.removeFromLeft(10);
    auto rightCard = topRow.toFloat();

    g.setColour(BroadcastPalette::panelBg);
    g.fillRoundedRectangle(leftCard, 6.0f);
    g.fillRoundedRectangle(rightCard, 6.0f);
    g.setColour(BroadcastPalette::border);
    g.drawRoundedRectangle(leftCard, 6.0f, 1.0f);
    g.drawRoundedRectangle(rightCard, 6.0f, 1.0f);
}

void MultitrackPanelComponent::resized() {
    auto area = getLocalBounds().reduced(10);
    auto topRow = area.removeFromTop(210);
    auto left = topRow.removeFromLeft(topRow.getWidth() / 2 - 5).reduced(12, 10);
    topRow.removeFromLeft(10);
    auto right = topRow.reduced(12, 10);

    // Left: Recording Controls
    recCardTitle_.setBounds(left.removeFromTop(20));
    left.removeFromTop(6);
    auto r1 = left.removeFromTop(24);
    sessionNameLabel_.setBounds(r1.removeFromLeft(95));
    sessionNameEdit_.setBounds(r1.removeFromLeft(175));
    r1.removeFromLeft(10);
    formatLabel_.setBounds(r1.removeFromLeft(66));
    bitDepthBox_.setBounds(r1);

    left.removeFromTop(6);
    auto r2 = left.removeFromTop(24);
    folderLabel_.setBounds(r2.removeFromLeft(95));
    browseFolderBtn_.setBounds(r2.removeFromRight(80));
    r2.removeFromRight(6);
    folderEdit_.setBounds(r2);

    left.removeFromTop(6);
    auto r3 = left.removeFromTop(26);
    recStartStopBtn_.setBounds(r3.removeFromLeft(155));
    r3.removeFromLeft(8);
    armAllInputsBtn_.setBounds(r3.removeFromLeft(105));
    r3.removeFromLeft(4);
    armMasterBtn_.setBounds(r3.removeFromLeft(105));
    r3.removeFromLeft(4);
    disarmAllBtn_.setBounds(r3.removeFromLeft(78));
    r3.removeFromLeft(8);
    flushLabel_.setBounds(r3.removeFromLeft(105));
    flushBox_.setBounds(r3);

    left.removeFromTop(6);
    auto r4 = left.removeFromTop(24);
    dropMarkerBtn_.setBounds(r4.removeFromRight(135));
    r4.removeFromRight(6);
    markerLabelEdit_.setBounds(r4);

    left.removeFromTop(8);
    recTelemetryLabel_.setBounds(left.removeFromTop(20));
    diskTelemetryLabel_.setBounds(left.removeFromTop(18));

    // Right: Virtual Soundcheck
    vsCardTitle_.setBounds(right.removeFromTop(20));
    right.removeFromTop(8);
    auto vr1 = right.removeFromTop(26);
    vsEnableToggle_.setBounds(vr1.removeFromLeft(230));
    vr1.removeFromLeft(8);
    loadLastBtn_.setBounds(vr1.removeFromLeft(145));
    vr1.removeFromLeft(6);
    openSessionBtn_.setBounds(vr1.removeFromLeft(155));

    right.removeFromTop(10);
    auto vr2 = right.removeFromTop(28);
    vsPlayBtn_.setBounds(vr2.removeFromLeft(80));
    vr2.removeFromLeft(6);
    vsStopBtn_.setBounds(vr2.removeFromLeft(70));
    vr2.removeFromLeft(8);
    vsLoopToggle_.setBounds(vr2.removeFromLeft(64));
    vr2.removeFromLeft(12);
    prevMarkerBtn_.setBounds(vr2.removeFromLeft(90));
    vr2.removeFromLeft(6);
    nextMarkerBtn_.setBounds(vr2.removeFromLeft(90));
    vsTimeLabel_.setBounds(vr2);

    right.removeFromTop(10);
    vsTimelineSlider_.setBounds(right.removeFromTop(26));
    right.removeFromTop(8);
    vsStatusLabel_.setBounds(right.removeFromTop(22));

    // Bottom: Per-track arm & tap matrix
    area.removeFromTop(10);
    tracksHeader_.setBounds(area.removeFromTop(22));
    tracksViewport_.setBounds(area);

    constexpr int kRowH = 28;
    const int rowW = std::max(640, area.getWidth() - 18);
    int y = 0;
    for (auto& r : trackRows_) {
        r->setBounds(0, y, rowW, kRowH);
        y += kRowH;
    }
    tracksContainer_.setSize(rowW, y + 6);
}

}  // namespace daw::ui
