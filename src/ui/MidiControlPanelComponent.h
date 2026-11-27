#pragma once

#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "audio/io/AudioEngine.h"

namespace daw::ui {

class MidiControlPanelComponent final : public juce::Component, private juce::Timer {
public:
    explicit MidiControlPanelComponent(daw::audio::AudioEngine& engine);
    ~MidiControlPanelComponent() override;

    void refreshDevicesAndMappings();
    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class MappingsTableModel;
    class ActivityTableModel;

    void timerCallback() override;
    void saveMappingsAsync();
    void loadMappingsAsync();
    daw::midi::MidiTarget buildSelectedLearnTarget() const;

    daw::audio::AudioEngine& engine_;

    // Left Card: Devices, CrossLink MIDI 2.0 & Control Surface Protocols
    juce::Label devCardTitle_{{}, "MIDI PORTS, CROSSLINK MIDI 2.0 & CONTROL SURFACES"};
    juce::Label hwInLabel_{{}, "Hardware MIDI In:"};
    juce::ComboBox hwInBox_;
    juce::TextButton toggleInBtn_{"Connect"};
    juce::Label hwOutLabel_{{}, "Hardware MIDI Out:"};
    juce::ComboBox hwOutBox_;
    juce::TextButton toggleOutBtn_{"Connect"};
    juce::TextButton refreshDevBtn_{"Refresh MIDI"};

    juce::Label virtualStatusLabel_;
    juce::ToggleButton clBridgeToggle_{"CrossLink MIDI 2.0 Bridge (RX/TX)"};
    juce::ToggleButton clForwardToggle_{"Forward Local MIDI -> CrossLink TX"};
    juce::ToggleButton clMidiOnlyToggle_{"CrossLink MIDI-Only (<=1.5 ms)"};

    juce::Label protoLabel_{{}, "Surface Protocol:"};
    juce::ComboBox protoBox_;
    juce::TextButton bankLeftBtn_{"< Bank -8"};
    juce::TextButton bankRightBtn_{"Bank +8 >"};
    juce::Label bankLabel_;
    juce::ToggleButton feedbackToggle_{"Bi-Directional Feedback (Motor Faders / LEDs)"};
    juce::Label clockTelemetryLabel_;

    // Right Card: Universal MIDI Learn & Mapping Profiles
    juce::Label learnCardTitle_{{}, "UNIVERSAL MIDI LEARN (MIXER + PLUGINS + TRANSPORT)"};
    juce::Label targetTypeLabel_{{}, "Target:"};
    juce::ComboBox targetTypeBox_;
    juce::Label targetChLabel_{{}, "Channel / Slot:"};
    juce::ComboBox targetChBox_;
    juce::TextButton learnBtn_{"ARM MIDI LEARN"};
    juce::Label learnStatusLabel_;

    juce::TextButton saveMapBtn_{"Save MIDI Map..."};
    juce::TextButton loadMapBtn_{"Load MIDI Map..."};
    juce::TextButton deleteMapBtn_{"Delete Selected"};
    juce::TextButton clearMapBtn_{"Clear All"};

    // Bottom Tables
    juce::Label mapTableHeader_{{}, "ACTIVE MIDI MAPPINGS"};
    juce::TableListBox mapTable_;
    std::unique_ptr<MappingsTableModel> mapModel_;

    juce::Label logTableHeader_{{}, "LIVE MIDI ACTIVITY MONITOR"};
    juce::TableListBox logTable_;
    std::unique_ptr<ActivityTableModel> logModel_;

    std::vector<daw::midi::MidiDeviceEntry> inDevices_;
    std::vector<daw::midi::MidiDeviceEntry> outDevices_;
    std::vector<daw::midi::MidiMappingEntry> cachedMappings_;
    std::vector<daw::midi::MidiActivityLogEntry> cachedLogs_;
    bool wasLearning_ = false;
    std::unique_ptr<juce::FileChooser> activeChooser_;
};

}  // namespace daw::ui
