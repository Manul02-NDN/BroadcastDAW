#pragma once

#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "audio/io/AudioEngine.h"

namespace daw::ui {

class MultitrackPanelComponent final : public juce::Component, private juce::Timer {
public:
    explicit MultitrackPanelComponent(daw::audio::AudioEngine& engine);
    ~MultitrackPanelComponent() override;

    void refreshTrackRows();
    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class TrackConfigRow;

    void timerCallback() override;
    void toggleRecording();
    void browseRecordingFolderAsync();
    void openVirtualSoundcheckSessionAsync();
    void rebuildTrackRows();

    daw::audio::AudioEngine& engine_;

    // Recording controls card
    juce::Label recCardTitle_{{}, "MULTITRACK BROADCAST RECORDER (WAV / BWF / RF64)"};
    juce::Label sessionNameLabel_{{}, "Session Name:"};
    juce::TextEditor sessionNameEdit_;
    juce::Label folderLabel_{{}, "Output Folder:"};
    juce::TextEditor folderEdit_;
    juce::TextButton browseFolderBtn_{"Browse..."};

    juce::Label formatLabel_{{}, "Bit Depth:"};
    juce::ComboBox bitDepthBox_;
    juce::Label flushLabel_{{}, "Crash-Safe Flush:"};
    juce::ComboBox flushBox_;

    juce::TextButton armAllInputsBtn_{"Arm All Inputs"};
    juce::TextButton armMasterBtn_{"Arm Master PGM"};
    juce::TextButton disarmAllBtn_{"Disarm All"};
    juce::TextButton recStartStopBtn_{"START RECORDING"};

    juce::TextEditor markerLabelEdit_;
    juce::TextButton dropMarkerBtn_{"+ Drop Cue Marker"};
    juce::Label recTelemetryLabel_;
    juce::Label diskTelemetryLabel_;

    // Virtual Soundcheck card
    juce::Label vsCardTitle_{{}, "VIRTUAL SOUNDCHECK (MULTITRACK PLAYBACK THROUGH LIVE MIXER)"};
    juce::ToggleButton vsEnableToggle_{"VIRTUAL SOUNDCHECK ACTIVE"};
    juce::TextButton loadLastBtn_{"Load Last Recording"};
    juce::TextButton openSessionBtn_{"Open Session Folder..."};
    juce::TextButton vsPlayBtn_{"PLAY"};
    juce::TextButton vsStopBtn_{"STOP"};
    juce::ToggleButton vsLoopToggle_{"Loop"};
    juce::TextButton prevMarkerBtn_{"< Prev Mkr"};
    juce::TextButton nextMarkerBtn_{"Next Mkr >"};
    juce::Slider vsTimelineSlider_;
    juce::Label vsStatusLabel_;
    juce::Label vsTimeLabel_;

    // Per-track arm / tap / VS matrix
    juce::Label tracksHeader_{{}, "TRACK RECORD ARM, TAP POINT (PRE-FX / POST-FX / POST-FADER) & VIRTUAL SOUNDCHECK"};
    juce::Viewport tracksViewport_;
    juce::Component tracksContainer_;
    std::vector<std::unique_ptr<TrackConfigRow>> trackRows_;

    std::unique_ptr<juce::FileChooser> activeChooser_;
    bool draggingTimeline_ = false;
};

}  // namespace daw::ui
