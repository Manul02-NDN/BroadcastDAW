#pragma once

#include <atomic>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "audio/io/AudioEngine.h"

namespace daw::ui {

class CrossLinkPanelComponent final : public juce::Component,
                                      private juce::Timer,
                                      private juce::TableListBoxModel {
public:
    explicit CrossLinkPanelComponent(daw::audio::AudioEngine& engine);
    ~CrossLinkPanelComponent() override;

    void refreshInterfaces();
    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override;
    daw::clink::CrossLinkLinkConfig buildConfigFromUi() const;
    void triggerLanScanAsync();

    // TableListBoxModel for discovered CrossLink audio nodes
    int getNumRows() override;
    void paintRowBackground(juce::Graphics& g, int rowNumber, int width, int height, bool rowIsSelected) override;
    void paintCell(juce::Graphics& g, int rowNumber, int columnId, int width, int height, bool rowIsSelected) override;
    void cellDoubleClicked(int rowNumber, int columnId, const juce::MouseEvent&) override;

    daw::audio::AudioEngine& engine_;

    // Telemetry header
    juce::Label sdkInfoLabel_;
    juce::Label clockStatusLabel_;
    juce::Label statsDetailLabel_;

    // Link config inputs
    juce::Label nodeNameLabel_{{}, "Node Name:"};
    juce::TextEditor nodeNameEdit_;

    juce::Label rxPortLabel_{{}, "RX Listen Port:"};
    juce::TextEditor rxPortEdit_;

    juce::Label destIpLabel_{{}, "TX Dest IP:"};
    juce::TextEditor destIpEdit_;

    juce::Label destPortLabel_{{}, "TX Dest Port:"};
    juce::TextEditor destPortEdit_;

    juce::Label chCountLabel_{{}, "AoIP Channels:"};
    juce::ComboBox chCountBox_;

    juce::Label srLabel_{{}, "AoIP Sample Rate:"};
    juce::ComboBox srBox_;

    juce::Label codecLabel_{{}, "Codec / Profile:"};
    juce::ComboBox codecBox_;

    juce::Label latencyLabel_{{}, "Target Latency (ms):"};
    juce::Slider latencySlider_;

    juce::ToggleButton adaptiveJitterToggle_{"Adaptive Jitter (Wi-Fi)  [Unchecked = Fixed Ethernet]"};
    juce::ToggleButton wifiRedundancyToggle_{"Wi-Fi 1+1 Staggered Redundancy (+1.5 ms)"};
    juce::ToggleButton discoveryAnnounceToggle_{"Announce Node on LAN Discovery (UDP 5021)"};

    juce::Label priNicLabel_{{}, "Primary NIC:"};
    juce::ComboBox priNicBox_;
    juce::Label secNicLabel_{{}, "Secondary NIC (Failover):"};
    juce::ComboBox secNicBox_;
    juce::TextButton refreshNicsBtn_{"Refresh NICs"};

    juce::TextButton rxToggleBtn_{"Start CrossLink RX"};
    juce::TextButton txToggleBtn_{"Start CrossLink TX"};
    juce::TextButton loopbackBtn_{"Local Loopback Test (RX + TX)"};
    juce::Label actionStatusLabel_;

    // Discovery panel
    juce::Label discoveryHeader_{{}, "CROSSLINK LAN AUDIO NODE DISCOVERY (UDP 5021)"};
    juce::TextButton scanBtn_{"Scan LAN"};
    juce::TextButton applyNodeBtn_{"Use Selected as TX Target"};
    juce::TableListBox discoveryTable_;

    std::vector<daw::clink::CrossLinkNetInterface> interfaces_;
    std::vector<daw::clink::CrossLinkDiscoveredNode> discoveredNodes_;
    std::atomic<bool> scanInFlight_{false};
};

}  // namespace daw::ui
