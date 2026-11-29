#pragma once

#include <array>
#include <memory>
#include <string>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "audio/io/AudioEngine.h"
#include "project/SceneManager.h"

namespace daw::ui {

// Phase 5 Unified Broadcast Panel:
//  - Top-Left:  ITU-R BS.1770-4 / EBU R128 Loudness (M/S/I/LRA), 4x True Peak (dBTP), Phase Correlation
//  - Bot-Left:  Mix-Minus (N-1) Exclusion Matrices (MM1 / MM2) + Studio Talkback / Auto-Dim
//  - Top-Right: CrossLink Personal Monitor Bus Server (Smartphone IEM clients) + ControlSync
//  - Bot-Right: Broadcast Scenes (Capture / Update / Recall / Delete) + Recall Safe Matrix
class BroadcastPanelComponent final : public juce::Component,
                                      private juce::Timer,
                                      private juce::ListBoxModel {
public:
    BroadcastPanelComponent(daw::audio::AudioEngine& engine,
                            daw::project::SceneManager& sceneManager);
    ~BroadcastPanelComponent() override;

    void refreshFromEngine();
    void notifyRemoteControlSync(const CL_ControlSyncState& st);

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override;

    // juce::ListBoxModel (Scenes list)
    int getNumRows() override;
    void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override;
    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override;

    void syncMixMinusButtons();
    void syncRecallSafeButtons();
    void syncTalkbackControls();

    daw::audio::AudioEngine& engine_;
    daw::project::SceneManager& sceneManager_;

    // ---- Card 1: Broadcast Loudness (EBU R128 / BS.1770-4) ----
    juce::Label loudnessHeader_{{}, "BROADCAST LOUDNESS (ITU-R BS.1770-4 / EBU R128)"};
    juce::ComboBox targetLufsBox_;
    juce::TextButton resetLoudnessBtn_{"Reset Meters"};
    float targetLufs_ = -14.0f;
    daw::dsp::LoudnessSnapshot lastLoudness_{};

    // ---- Card 2: Mix-Minus (N-1) & Studio Talkback ----
    juce::Label mixMinusHeader_{{}, "MIX-MINUS (N-1, 128 CH) & STUDIO TALKBACK"};
    juce::ComboBox mmBankBox_;
    int mmBankOffset_ = 0;
    juce::Label mm1Label_{{}, "MM1 (N-1):"};
    juce::Label mm2Label_{{}, "MM2 (N-1):"};
    juce::TextButton mm1MuteBtn_{"MUTE"};
    juce::TextButton mm2MuteBtn_{"MUTE"};
    juce::Slider mm1Fader_;
    juce::Slider mm2Fader_;
    std::array<juce::TextButton, 16> mm1ExclBtns_;
    std::array<juce::TextButton, 16> mm2ExclBtns_;

    juce::TextButton talkbackBtn_{"TALKBACK"};
    juce::Label tbSrcLabel_{{}, "Mic:"};
    juce::ComboBox tbSrcBox_;
    juce::Slider tbGainSlider_;
    juce::ToggleButton tbAutoDimBtn_{"Auto-Dim -20dB"};
    juce::ToggleButton tbDestCueBtn_{"Cue"};
    juce::ToggleButton tbDestMm1Btn_{"MM1"};
    juce::ToggleButton tbDestMm2Btn_{"MM2"};
    juce::ToggleButton tbDestAux3Btn_{"Aux3"};
    juce::ToggleButton tbDestAux4Btn_{"Aux4"};

    // ---- Card 3: CrossLink Personal Monitor Server & ControlSync ----
    juce::Label monitorHeader_{{}, "CROSSLINK PERSONAL MONITOR BUS (SMARTPHONE IEM) & CONTROLSYNC"};
    juce::Label monPortLabel_{{}, "Port:"};
    juce::TextEditor monPortEdit_;
    juce::Label monChLabel_{{}, "Ch:"};
    juce::ComboBox monChBox_;
    juce::ToggleButton monWifiRedBtn_{"Wi-Fi 1+1"};
    juce::ToggleButton monFlowBtn_{"Multi-Flow"};
    juce::TextButton monStartStopBtn_{"Start Monitor Server"};
    juce::TextButton sendControlSyncBtn_{"Send ControlSync"};
    juce::Label monStatusLabel_{{}, "Monitor Server: STOPPED (UDP 5020)"};
    juce::Label controlSyncStatusLabel_{{}, "ControlSync: idle"};
    std::array<juce::TextButton, 8> clientMuteBtns_;
    std::vector<daw::clink::MonitorClientSnapshot> cachedClients_;

    // ---- Card 4: Broadcast Scenes & Recall Safe ----
    juce::Label scenesHeader_{{}, "BROADCAST SCENES & RECALL SAFE"};
    juce::TextEditor sceneNameEdit_;
    juce::TextButton captureSceneBtn_{"Capture"};
    juce::TextButton overwriteSceneBtn_{"Update"};
    juce::TextButton recallSceneBtn_{"Recall"};
    juce::TextButton deleteSceneBtn_{"Delete"};
    juce::ListBox sceneListBox_;

    juce::ToggleButton safeMasterBtn_{"Master Safe"};
    juce::ToggleButton safePluginsBtn_{"Plugins Safe"};
    juce::ToggleButton safeRoutingBtn_{"Routing Safe"};
    juce::ComboBox safeBankBox_;
    int safeBankOffset_ = 0;
    juce::Label safeChLabel_{{}, "Ch Safe:"};
    std::array<juce::TextButton, 16> safeChBtns_;

    // Cached card rects for painting custom gauges/tables
    juce::Rectangle<int> loudnessCardRect_;
    juce::Rectangle<int> loudnessGaugeArea_;
    juce::Rectangle<int> mixMinusCardRect_;
    juce::Rectangle<int> monitorCardRect_;
    juce::Rectangle<int> monitorClientListArea_;
    juce::Rectangle<int> scenesCardRect_;
};

}  // namespace daw::ui
