#pragma once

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

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class InputStripComponent;
    class BusStripComponent;
    class MasterMonitorPanel;

    void timerCallback() override;

    daw::audio::AudioEngine& engine_;
    daw::plugins::PluginWindowManager& windowManager_;

    juce::Viewport stripsViewport_;
    juce::Component stripsContainer_;
    std::vector<std::unique_ptr<InputStripComponent>> inputStrips_;
    std::vector<std::unique_ptr<BusStripComponent>> subgroupStrips_;
    std::vector<std::unique_ptr<BusStripComponent>> auxStrips_;
    std::unique_ptr<MasterMonitorPanel> masterPanel_;
};

}  // namespace daw::ui
