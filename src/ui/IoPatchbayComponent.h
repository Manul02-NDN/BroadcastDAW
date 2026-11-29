#pragma once

#include <memory>
#include <string>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "audio/io/AudioEngine.h"

namespace daw::ui {

// Professional 128-Channel Broadcast Device & I/O Patchbay Matrix:
//   - Top Strip: Hardware/AoIP Clock, Devices, SR/Buffer, Channel Count (16..128), Auto-Sync I/O, Test Tone, Profiles
//   - Sub-tab 0: Visual Input Crosspoint Matrix (16x16 banked up to 128 HW / 64 CrossLink RX -> 128 Mixer Ch) with live signal LEDs
//   - Sub-tab 1: Visual 1-to-Many Output Matrix (Buses & Direct Outs -> 128 HW Out / 64 CrossLink TX) with port enable & LEDs
//   - Sub-tab 2: Audio Channel Auto-Sync Console (FFT Time/Phase Aligner + Clock Drift ASRC + Device Layout Sync)
//   - Sub-tab 3: Detailed Devices & Ports Inspector (Device table + Port Aliases + Physical Enable + Live dBFS meters)
class IoPatchbayComponent final : public juce::Component, private juce::Timer {
public:
    explicit IoPatchbayComponent(daw::audio::AudioEngine& engine);
    ~IoPatchbayComponent() override;

    void refreshFromEngine();
    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class InputCrosspointGrid;
    class OutputCrosspointGrid;
    class AutoSyncView;
    class DeviceInspectorView;

    void timerCallback() override;
    void switchSubTab(int tab);
    void populateDeviceBoxes();
    void updateDeviceSummaryStrip();
    void saveProfileAsync();
    void loadProfileAsync();

    daw::audio::AudioEngine& engine_;

    // ---- Top Hardware, Clock & Sync Strip ----
    juce::ToggleButton aoipOnlyToggle_{"AoIP-Only Clock"};
    juce::Label inDevLabel_{{}, "In:"};
    juce::ComboBox inDevBox_;
    juce::Label outDevLabel_{{}, "Out:"};
    juce::ComboBox outDevBox_;
    juce::Label srLabel_{{}, "SR:"};
    juce::ComboBox srBox_;
    juce::Label bsLabel_{{}, "Buf:"};
    juce::ComboBox bsBox_;
    juce::Label chCountLabel_{{}, "Channels:"};
    juce::ComboBox chCountBox_;
    juce::TextButton rescanBtn_{"Rescan"};

    juce::ToggleButton autoSyncIoToggle_{"Auto-Sync I/O"};
    juce::TextButton syncNowBtn_{"Sync Devices Now"};
    juce::Label sigGenLabel_{{}, "Tone:"};
    juce::ComboBox sigTypeBox_;
    juce::ComboBox sigLevelBox_;
    juce::ToggleButton sigMasterToggle_{"-> PGM"};
    juce::TextButton saveProfileBtn_{"Save I/O"};
    juce::TextButton loadProfileBtn_{"Load I/O"};
    juce::TextButton resetPatchBtn_{"Reset"};
    juce::Label deviceTelemetryLabel_;

    // ---- Sub-Tab Selector Bar ----
    juce::TextButton tabInputMatrixBtn_{"Input Crosspoint Matrix (128 Ch)"};
    juce::TextButton tabOutputMatrixBtn_{"Output 1-to-Many Matrix"};
    juce::TextButton tabAutoSyncBtn_{"Audio Channel Auto-Sync"};
    juce::TextButton tabInspectorBtn_{"Devices & Ports Inspector"};
    int activeSubTab_ = 0;

    // ---- Input Matrix Toolbar & Grid ----
    juce::Component inputMatrixPane_;
    juce::Label inSrcTypeLbl_{{}, "Source:"};
    juce::ComboBox inSrcTypeBox_;
    juce::Label inSrcBankLbl_{{}, "Src Bank:"};
    juce::ComboBox inSrcBankBox_;
    juce::Label inDstBankLbl_{{}, "Mixer Bank:"};
    juce::ComboBox inDstBankBox_;
    juce::ToggleButton inStereoModeToggle_{"Stereo Pair Click (L+R)"};
    juce::TextButton inDiagPatchBtn_{"1:1 Diagonal Patch"};
    juce::TextButton inAutoPatchAllBtn_{"Auto-Patch All Active"};
    juce::TextButton inClearBankBtn_{"Clear Bank"};
    std::unique_ptr<InputCrosspointGrid> inputGrid_;

    // ---- Output Matrix Toolbar & Grid ----
    juce::Component outputMatrixPane_;
    juce::Label outDestTypeLbl_{{}, "Output:"};
    juce::ComboBox outDestTypeBox_;
    juce::Label outDestBankLbl_{{}, "Out Bank:"};
    juce::ComboBox outDestBankBox_;
    juce::Label outBusGroupLbl_{{}, "Bus / Direct:"};
    juce::ComboBox outBusGroupBox_;
    juce::TextButton outQuickPgmBtn_{"Route PGM L/R -> 1-2"};
    juce::TextButton outDiagDirectBtn_{"1:1 Direct Outs"};
    juce::TextButton outClearBankBtn_{"Clear Out Bank"};
    std::unique_ptr<OutputCrosspointGrid> outputGrid_;

    // ---- Auto-Sync & Device Inspector Views ----
    std::unique_ptr<AutoSyncView> autoSyncView_;
    std::unique_ptr<DeviceInspectorView> inspectorView_;

    std::unique_ptr<juce::FileChooser> activeChooser_;
};

}  // namespace daw::ui
