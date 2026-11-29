#pragma once

#include <array>
#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "audio/io/AudioEngine.h"
#include "plugins/PluginWindowManager.h"
#include "ui/StereoMeterComponent.h"

namespace daw::ui {

class MixerConsoleComponent final : public juce::Component, private juce::Timer {
public:
    MixerConsoleComponent(daw::audio::AudioEngine& engine,
                          daw::plugins::PluginWindowManager& windowManager);
    ~MixerConsoleComponent() override;

    void rebuildInputStripsIfNeeded();
    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class InputStripComponent;
    class BusStripComponent;
    class MasterMonitorPanel;

    void timerCallback() override;
    void selectBank(int bankIndex);  // -1 = All active channels, 0..7 = 16-ch bank
    void layoutStrips();

    daw::audio::AudioEngine& engine_;
    daw::plugins::PluginWindowManager& windowManager_;

    // Top 128-Channel Console Bank & Layer Bar
    juce::Label chCountLbl_{{}, "Console Ch:"};
    juce::ComboBox chCountBox_;
    juce::TextButton bankAllBtn_{"ALL"};
    std::array<juce::TextButton, 8> bankBtns_;
    juce::ToggleButton patchedOnlyToggle_{"Patched Only"};
    int selectedBank_ = -1;  // -1 = ALL
    int builtInputCount_ = 0;

    juce::Viewport stripsViewport_;
    juce::Component stripsContainer_;
    std::vector<std::unique_ptr<InputStripComponent>> inputStrips_;
    std::vector<std::unique_ptr<BusStripComponent>> subgroupStrips_;
    std::vector<std::unique_ptr<BusStripComponent>> auxStrips_;
    std::unique_ptr<MasterMonitorPanel> masterPanel_;
};

}  // namespace daw::ui
